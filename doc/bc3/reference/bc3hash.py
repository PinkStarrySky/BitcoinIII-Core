#!/usr/bin/env python3

import argparse as ap
import hashlib
import bc3mix
import sys

def sha256d(b: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()

def sha3_256t(b: bytes) -> bytes:
    return hashlib.sha3_256(hashlib.sha3_256(hashlib.sha3_256(b).digest()).digest()).digest()


DOMSEP = b"BC3Hash-BlockHash-Algorithm/BitcoinIII-PoW/2026"
RIPEMD160_TAG = DOMSEP + b"/RIPEMD-160"
SHA3_224_TAG  = DOMSEP + b"/SHA3-224"
SHA3_384_TAG  = DOMSEP + b"/SHA3-384"
SHA3_256_TAG  = DOMSEP + b"/SHA3-256"
SHA3_512_TAG  = DOMSEP + b"/SHA3-512"
SHA_512_TAG   = DOMSEP + b"/SHA-512"
BLAKE2s_TAG   = DOMSEP + b"/BLAKE2s"
BLAKE2b_TAG   = DOMSEP + b"/BLAKE2b"
BC3MIX_TAG    = DOMSEP + b"/BC3Mix"
SM3_TAG       = DOMSEP + b"/SM3"

NCHAIN = 512

BC3_GENESIS_BLOCK  = "000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6"
BC3_SHA3FORK_BLOCK = "000000007c535e87764888eaf5d38359e2ba731a9fc075d01448cd90616575ab"

BLAKE2s_PERSON = sha256d(sha3_256t(bytes.fromhex(BC3_GENESIS_BLOCK)[::-1] + bytes.fromhex(BC3_SHA3FORK_BLOCK)[::-1]))[: 8]
BLAKE2b_PERSON = sha3_256t(sha256d(bytes.fromhex(BC3_GENESIS_BLOCK)[::-1] + bytes.fromhex(BC3_SHA3FORK_BLOCK)[::-1]))[:16]

def bc3hash_alt(data: bytes) -> bytes:
    ripemd160 = hashlib.new("ripemd160", RIPEMD160_TAG + data).digest() # requires OpenSSL
    sm3       = hashlib.new(      "sm3",       SM3_TAG + data).digest() # requires OpenSSL
    # sha3_224  = hashlib.sha3_224(SHA3_224_TAG + data).digest()
    # sha3_384  = hashlib.sha3_384(SHA3_384_TAG + data).digest()
    sha3_512  = hashlib.sha3_512(SHA3_512_TAG + data).digest()
    sha_512   = hashlib.sha512(   SHA_512_TAG + data).digest()
    blake2s   = hashlib.blake2s(  BLAKE2s_TAG + data, digest_size=32, person=BLAKE2s_PERSON).digest()
    blake2b   = hashlib.blake2b(  BLAKE2b_TAG + data, digest_size=64, person=BLAKE2b_PERSON).digest()
    bc3_mix   = bc3mix.bc3mix(sha3_512)
    return hashlib.sha3_256(SHA3_256_TAG + sha_512 + sm3 + bc3_mix + ripemd160 + blake2s + blake2b).digest()

def bc3hash(data: bytes) -> bytes:
    ripemd160 = hashlib.new("ripemd160", RIPEMD160_TAG + data).digest() # requires OpenSSL
    sha3_512  = hashlib.sha3_512(SHA3_512_TAG + data).digest()
    sha3_384  = hashlib.sha3_384(SHA3_384_TAG + data).digest()
    bc3_mix   = bc3mix.bc3mix(sha3_512)
    sha_512   = hashlib.sha512(   SHA_512_TAG + data).digest()
    blake2s   = hashlib.blake2s(  BLAKE2s_TAG + data, digest_size=32, person=BLAKE2s_PERSON).digest()
    blake2b   = hashlib.blake2b(  BLAKE2b_TAG + data, digest_size=64, person=BLAKE2b_PERSON).digest()
    return hashlib.sha3_256(SHA3_256_TAG + sha3_384 + bc3_mix + sha_512 + ripemd160 + blake2s + blake2b).digest()

def bc3hash_rev(data: bytes) -> bytes: # byte order used for PoW check in BitcoinIII-Core
    return bc3hash(data)[::-1]

def bc3hash_chain(data: bytes) -> bytes:
    bc3_mix   = bc3mix.bc3mix(hashlib.sha3_512(SHA3_512_TAG + BC3MIX_TAG + data).digest())
    for _ in range(NCHAIN):
        sha3_512  = hashlib.sha3_512(SHA3_512_TAG + data).digest()
        sha3_384  = hashlib.sha3_384(SHA3_384_TAG + data).digest()
        sha_512   = hashlib.sha512(   SHA_512_TAG + data).digest()
        data      = hashlib.blake2b(  BLAKE2b_TAG + sha3_512 + sha3_384 + sha_512, digest_size=64, person=BLAKE2b_PERSON).digest()
    return hashlib.sha3_256(SHA3_256_TAG + bc3_mix + data).digest()

'''def bc3hash_alt(data: bytes) -> bytes:
    ripemd160  = hashlib.new("ripemd160", RIPEMD160_TAG + data).digest()
    sha3_224   = hashlib.sha3_224(SHA3_224_TAG + data).digest()
    sha3_384   = hashlib.sha3_384(SHA3_384_TAG + data).digest()
    sha3_512   = hashlib.sha3_512(SHA3_512_TAG + data).digest()
    bc3_mix    = bc3mix.bc3mix(sha3_512)
    blake2s    = hashlib.blake2s(  BLAKE2s_TAG + data).digest()
    blake2b    = hashlib.blake2b(  BLAKE2b_TAG + data).digest()
    sha3_256_1 = hashlib.sha3_256(SHA3_256_TAG + b"\x00" + sha3_224 + sha3_384 + sha3_512 + b"\x00").digest()
    sha3_256_2 = hashlib.sha3_256(SHA3_256_TAG + b"\x01" + blake2s  + blake2b  + bc3_mix + ripemd160 + b"\x01").digest()
    return hashlib.sha3_256(SHA3_256_TAG + b"\xff" + sha3_256_1 + sha3_256_2 + b"\xff").digest()
'''

def main():
    parser = ap.ArgumentParser()
    parser.add_argument("filename", nargs="*")
    args = parser.parse_args()
    if len(args.filename) == 0:
        b = sys.stdin.buffer.read()
        h = bc3hash(b)
        print(f"{h.hex()}  -")
        sys.exit(0)
    for fname in args.filename:
        with open(fname, "rb") as f:
            b = f.read()
        h = bc3hash(b)
        print(f"{h.hex()}  {fname}")

if __name__ == "__main__":
    main()
