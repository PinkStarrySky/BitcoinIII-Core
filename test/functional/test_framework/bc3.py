# Copyright (c) 2026 The Bitcoin Core developers
# Copyright (c) 2020 The Bitcoin Cash Node developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Offline BC3 header hasher and independent unbounded-integer ASERT oracle."""
import atexit
import os
import subprocess
import threading
import unittest

_process = None
_lock = threading.Lock()


def target_from_bits(bits):
    """Decode a positive compact target without using the daemon."""
    size, word = bits >> 24, bits & 0x7fffff
    return word >> (8 * (3 - size)) if size <= 3 else word << (8 * (size - 3))


def bits_from_target(target):
    size = (target.bit_length() + 7) // 8
    word = target << (8 * (3 - size)) if size <= 3 else target >> (8 * (size - 3))
    if word & 0x800000:
        word >>= 8
        size += 1
    return size << 24 | word


ASERT_SCALE = 1 << 31
ASERT_COEFFICIENTS = (2147483648, 1488522236, 515882495, 119194168, 20654757,
                    2863430, 330624, 32990, 2640, 308)


def asert_target(reference_target, time_diff, height_diff, *, spacing=600,
                 half_life=172800, limit=(1 << 255) - 1):
    """Independent unbounded-integer aserti9-2d oracle, including wide targets.

    The Q31 exponent truncates toward zero; each Horner multiply rounds to
    nearest with ties upward. Direct Python arithmetic deliberately avoids
    the daemon's overflow handling and quotient/remainder implementation.
    Invalid C++ caller parameters raise ValueError rather than aborting.
    """
    int64_min, int64_max = -(1 << 63), (1 << 63) - 1
    if not 0 < reference_target <= limit < (1 << 256):
        raise ValueError('invalid ASERT reference target or limit')
    if not (0 < spacing <= int64_max and 0 < half_life <= int64_max
            and 0 <= height_diff < int64_max and int64_min <= time_diff <= int64_max):
        raise ValueError('invalid ASERT time, height, spacing or half-life')
    scheduled = spacing * (height_diff + 1)
    error = time_diff - scheduled
    if scheduled > int64_max or error < int64_min:
        raise ValueError('ASERT scheduled time or residual does not fit int64')
    exponent = abs(error) * ASERT_SCALE // half_life
    if error < 0:
        exponent = -exponent
    # Avoid enormous Python shifts for legal int64 inputs. These bounds follow
    # from 1 <= reference_target <= limit < 2**256 and 1 <= multiplier/S < 2.
    if exponent >= 256 * ASERT_SCALE:
        return limit
    if exponent <= -256 * ASERT_SCALE:
        return 1
    integral, fraction = divmod(exponent, ASERT_SCALE)
    multiplier = ASERT_COEFFICIENTS[-1]
    for coefficient in reversed(ASERT_COEFFICIENTS[:-1]):
        multiplier = coefficient + (multiplier * fraction + ASERT_SCALE // 2) // ASERT_SCALE
    target = reference_target * multiplier
    shift = integral - 31
    target = target << shift if shift >= 0 else target >> -shift
    return max(1, min(limit, target))


def asert_bits(anchor_bits, parent_time, parent_height, anchor_parent_time, anchor_height,
               *, spacing=600, half_life=172800, limit=(1 << 255) - 1):
    return bits_from_target(asert_target(target_from_bits(anchor_bits), parent_time - anchor_parent_time,
                                        parent_height - anchor_height, spacing=spacing,
                                        half_life=half_life, limit=limit))


def obsolete_asert_bits(anchor_bits, parent_time, parent_height, anchor_parent_time, anchor_height,
                        *, spacing=600, half_life=172800, limit=(1 << 255) - 1):
    """Obsolete aserti3-2d, used only to construct rejected difficulty targets.

    Polynomial constants and fixed-point rounding are specified by BCHN's
    MIT-licensed CalculateASERT. Python integers deliberately do not reproduce
    the production implementation's fixed-width overflow handling.
    """
    elapsed = parent_time - anchor_parent_time
    error = elapsed - spacing * (parent_height - anchor_height + 1)
    exponent = abs(error * 65536) // half_life
    if error < 0:  # C++ integer division truncates toward zero.
        exponent = -exponent
    integral, fraction = divmod(exponent, 65536)
    multiplier = 65536 + ((195766423245049 * fraction + 971821376 * fraction**2
                          + 5127 * fraction**3 + (1 << 47)) >> 48)
    target = target_from_bits(anchor_bits) * multiplier
    shift = integral - 16
    target = target << shift if shift >= 0 else target >> -shift
    return bits_from_target(max(1, min(limit, target)))


class TestASERTOracle(unittest.TestCase):
    def test_published_half_exponent(self):
        args = (0x1c0ffff0, 600 + 86400, 0, 0, 0)
        self.assertEqual(asert_bits(*args), 0x1c16a087)
        self.assertEqual(obsolete_asert_bits(*args), 0x1c16a009)

    def test_fraction_endpoints_and_negative_truncation(self):
        self.assertEqual(sum(ASERT_COEFFICIENTS), 2 * ASERT_SCALE)
        limit = (1 << 256) - 1
        # With reference S and half-life S, the raw target is the Q31 factor.
        self.assertEqual(asert_target(ASERT_SCALE, 1, 0, spacing=1, half_life=ASERT_SCALE), ASERT_SCALE)
        self.assertEqual(asert_target(ASERT_SCALE, ASERT_SCALE, 0, spacing=1,
                                      half_life=ASERT_SCALE), 2 * ASERT_SCALE - 1)
        self.assertEqual(asert_target(ASERT_SCALE, ASERT_SCALE + 1, 0, spacing=1,
                                      half_life=ASERT_SCALE), 2 * ASERT_SCALE)
        # -1/(S+1) truncates to zero at Q31 precision, rather than rounding down.
        self.assertEqual(asert_target(limit, 0, 0, spacing=1, half_life=ASERT_SCALE + 1,
                                      limit=limit), limit)
        self.assertLess(asert_target(limit, 0, 0, spacing=1, half_life=ASERT_SCALE,
                                    limit=limit), limit)

    def test_wide_targets_and_clamps(self):
        for limit in [(1 << 224) - 1, 1 << 224, (1 << 255) - 1, (1 << 256) - 1]:
            with self.subTest(limit=limit):
                self.assertEqual(asert_target(limit, 600, 0, limit=limit), limit)
                self.assertEqual(asert_target(limit, 600 - 172800, 0, limit=limit), limit // 2)
                self.assertEqual(asert_target(limit // 2, 600 + 172800, 0, limit=limit), (limit // 2) * 2)
                self.assertEqual(asert_target(limit, 600 + 172800, 0, limit=limit), limit)
                self.assertEqual(asert_target(limit, -(1 << 63) + 1, 0, spacing=1,
                                              half_life=1, limit=limit), 1)
                self.assertEqual(asert_target(1, (1 << 63) - 1, 0, spacing=1,
                                              half_life=1, limit=limit), limit)

    def test_large_half_life(self):
        # This exercises the C++ fractional-division fallback when used as a
        # differential oracle: the scaled remainder is wider than uint64_t.
        half_life = (1 << 63) - 1
        reference = 1 << 200
        self.assertEqual(asert_target(reference, 1, 0, spacing=1, half_life=half_life), reference)
        self.assertEqual(asert_target(reference, -half_life + 1, 0, spacing=1,
                                      half_life=half_life), reference // 2)
        self.assertEqual(asert_target(ASERT_SCALE, half_life, 0, spacing=1,
                                      half_life=half_life), 2 * ASERT_SCALE - 1)

    def test_invalid_parameters(self):
        valid = dict(reference_target=1, time_diff=600, height_diff=0)
        cases = [dict(reference_target=0), dict(reference_target=2, limit=1), dict(limit=0),
                 dict(limit=1 << 256), dict(spacing=0), dict(spacing=-1), dict(half_life=0),
                 dict(half_life=-1), dict(height_diff=-1), dict(height_diff=(1 << 63) - 1),
                 dict(spacing=(1 << 63) - 1, height_diff=1), dict(time_diff=-(1 << 63)),
                 dict(time_diff=(1 << 63)), dict(half_life=(1 << 63)), dict(spacing=(1 << 63))]
        for case in cases:
            with self.subTest(case=case), self.assertRaises(ValueError):
                asert_target(**(valid | case))


def block_work(bits):
    return (1 << 256) // (target_from_bits(bits) + 1)


def _close():
    global _process
    if _process is not None:
        _process.stdin.close()
        try:
            _process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            _process.kill()
            _process.wait(timeout=5)
        _process = None


atexit.register(_close)


def header_digest(raw):
    global _process
    assert len(raw) == 80
    with _lock:
        if _process is None:
            path = os.environ.get('BC3_HEADER_TOOL')
            if not path:
                raise RuntimeError('BC3 tests require BC3_HEADER_TOOL pointing to the built offline tool')
            _process = subprocess.Popen([path, 'hash', 'compact', '0'],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        _process.stdin.write(raw.hex() + '\n')
        _process.stdin.flush()
        result = _process.stdout.readline().strip()
        if len(result) != 64:
            raise RuntimeError('Offline BC3 header tool failed')
        return bytes.fromhex(result)[::-1]
