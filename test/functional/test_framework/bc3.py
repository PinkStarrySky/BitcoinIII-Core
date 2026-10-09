# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Persistent offline BC3 header hasher for functional tests (no network)."""
import atexit
import os
import subprocess
import threading

_process = None
_lock = threading.Lock()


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
