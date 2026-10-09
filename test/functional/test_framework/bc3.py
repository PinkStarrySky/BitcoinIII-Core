# Copyright (c) 2026 The Bitcoin Core developers
# Copyright (c) 2020 The Bitcoin Cash Node developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Offline BC3 header hasher and independent unbounded-integer ASERT oracle."""
import atexit
import os
import subprocess
import threading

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


def asert_bits(anchor_bits, parent_time, parent_height, anchor_parent_time, anchor_height,
               *, spacing=600, half_life=172800, limit=(1 << 255) - 1):
    """Independent unbounded-integer aserti3-2d oracle, including wide regtest.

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
