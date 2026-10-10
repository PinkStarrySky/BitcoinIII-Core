#!/usr/bin/env python3

import argparse as ap
import hashlib
import secrets
import time
import math
import os

def to_int(data: bytes) -> int:
    # All data converted to integers are interpreted in Big-Endian format.
    # C++ implementations must be aware of this when converting to native integer types (such as uint64_t).
    if len(data) == 0:
        raise ValueError("Error: zero length.")
    return int.from_bytes(data, byteorder="big", signed=False)

def to_bits(x: int, bits: int) -> bytes:
    if bits < x.bit_length():
        raise ValueError("Error: value does not fit in desired bit length.")
    return x.to_bytes((bits // 8) + (bits % 8 > 0), byteorder="big", signed=False)


def randnum(candidate_prime: int) -> int:
    return 2 + secrets.randbelow(candidate_prime - 3)

def miller_rabin(n: int, rounds: int = 256) -> bool:
    some = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59}
    if n in some:
        return True
    if n < 2 or any(n % pfac == 0 for pfac in some):
        return False
    if rounds < 1:
        raise ValueError("Must have at least one round.")
    # if rounds > n - 3:
    #     raise ValueError("Too many rounds for candidate prime.")
    rmin = n - 3
    rounds = min(rounds, rmin)
    ismin = (rounds == rmin)
    nm1 = n - 1
    s   = 0
    d   = nm1
    while d % 2 == 0:
        s  += 1
        d //= 2
    assert nm1 == (2**s)*d
    already_tested = set()
    a = 1
    while rounds:
        if ismin:
            a += 1
        else:
            a = randnum(n)
            while a in already_tested:
                a = randnum(n)
            already_tested.add(a)
        xi = pow(a, d, n)
        if xi == 1 or xi == n - 1:
            rounds -= 1
            continue
        if pow(a, nm1, n) != 1:
            return False
        # si = 0
        while True:
            # xim1 = xi
            # si += 1
            xi = pow(xi, 2, n) # pow(a, (2**si)*d, n)
            if xi == n - 1:
                break
            if xi == 1:
                return False
        rounds -= 1
    return True



MASK32  = 0xffffffff
MASK64  = 0xffffffffffffffff
MASK128 = 0xffffffffffffffffffffffffffffffff
MASK256 = 0xffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff
MASK512 = 2**512 - 1

def u32(x: int) -> int:
    return x & MASK32

def u64(x: int) -> int:
    return x & MASK64

def u128(x: int) -> int:
    return x & MASK128

def u256(x: int) -> int:
    return x & MASK256

def u512(x: int) -> int:
    return x & MASK512

def unsigned(x: int, w: int) -> int:
    assert w in {32, 64, 128, 256, 512}
    if w == 32:
        return u32(x)
    if w == 64:
        return u64(x)
    if w == 128:
        return u128(x)
    if w == 256:
        return u256(x)
    if w == 512:
        return u512(x)


BC3MIX_INPUTLEN  = 512 # bits
BC3MIX_OUTPUTLEN = 256 # bits
BC3MIX_TAG       = b"BC3Mix-Hash-Function/BitcoinIII-PoW/2026"
BC3MIX_ROUNDS    = 64
# BC3MIX_PP_ROUNDS = 64
FROUNDS = 64

ROUNDS64  = 32
ROUNDS128 = 16
ROUNDS256 = 16

END64  = ROUNDS64
END128 = ROUNDS64 + ROUNDS128
END256 = ROUNDS64 + ROUNDS128 + ROUNDS256

assert BC3MIX_ROUNDS == ROUNDS64 + ROUNDS128 + ROUNDS256

assert BC3MIX_INPUTLEN  % 8 == 0
assert BC3MIX_OUTPUTLEN % 8 == 0
assert BC3MIX_ROUNDS    % 8 == 0

TAG_BASE  = BC3MIX_TAG + b"/Base"
TAG_EXP   = BC3MIX_TAG + b"/Exponents"
TAG_CONST = BC3MIX_TAG + b"/Constants"
TAG_GEN   = BC3MIX_TAG + b"/Generators"
TAG_FINAL = BC3MIX_TAG + b"/Final"
# TAG_NSLEN = BC3MIX_TAG + b"/Non-Standard-Length"

N64  = 2**64
N128 = 2**128
N256 = 2**256
N512 = 2**512

def get_primes() -> tuple[int, int, int]:
    candidate64  = N64  - 1
    candidate128 = N128 - 1
    candidate256 = N256 - 1
    candidate512 = N512 - 1
    while not miller_rabin(candidate64):
        candidate64  -= 2
    while not miller_rabin(candidate128):
        candidate128 -= 2
    while not miller_rabin(candidate256):
        candidate256 -= 2
    while not miller_rabin(candidate512):
        candidate512 -= 2
    return candidate64, candidate128, candidate256, candidate512

P64, P128, P256, P512 = get_primes()
PRIMES = [P64, P128, P256, P512]


def get_exponents() -> tuple[int, int, int]:
    h1 = hashlib.sha3_512(TAG_EXP).digest()
    h2 = hashlib.sha512(  TAG_EXP).digest()
    exp64  = to_int(h1[  : 8])
    exp128 = to_int(h1[ 8:24])
    exp256 = to_int(h1[24:56])
    exp512 = to_int(h2)
    while math.gcd(exp64,  P64  - 1) != 1:
        exp64  += 1
    if exp64 >= N64:
        raise ValueError("Error: exp64 got too big, try again.")
    while math.gcd(exp128, P128 - 1) != 1:
        exp128 += 1
    if exp128 >= N128:
        raise ValueError("Error: exp128 got too big, try again.")
    while math.gcd(exp256, P256 - 1) != 1:
        exp256 += 1
    if exp256 >= N256:
        raise ValueError("Error: exp256 got too big, try again.")
    while math.gcd(exp512, P512 - 1) != 1:
        exp512 += 1
    if exp512 >= N512:
        raise ValueError("Error: exp512 got too big, try again.")
    return exp64, exp128, exp256, exp512

E0 = 65537
assert miller_rabin(E0)
E64,E128,E256,E512 = get_exponents() # need not be prime, just coprime to p-1


def generator_consts() -> tuple[int, int, int]:
    h1 = hashlib.blake2b(TAG_GEN, digest_size=56, person=b"generators" ).digest()
    h2 = hashlib.blake2b(TAG_GEN, digest_size=64, person=b"bc3fold-gen").digest()
    return to_int(h1[:8]), to_int(h1[8:24]), to_int(h1[24:]), to_int(h2)

def safe_prime(p: int) -> bool:
    if p < 5:
        return False
    if p == 5 or p == 7:
        return True
    if (p % 12) != 11: # a safe prime must be congruent 11 mod 12, since a Sophie Germain prime must be cong. 5 mod 6
        return False
    if not miller_rabin(p, 1024):
        return False
    q = (p - 1)//2
    # if (q % 6) != 5: # any Sophie Germain prime would be congruent 5 mod 6
    #     return False
    return miller_rabin(q, 1024)

def sophie_germain(q: int) -> bool:
    if q < 2:
        return False
    p = 2*q + 1
    return miller_rabin(q, 1024) and miller_rabin(p, 1024)

def is_generator(g: int, q: int) -> bool: # expects a Sophie Germain prime
    p = 2*q + 1
    if g < 1 or g >= p:
        return False
    if not sophie_germain(q):
        raise ValueError("Error: expected a Sophie Germain prime.")
    return pow(g, 2, p) != 1 and pow(g, q, p) != 1


def generators() -> tuple[int, int, int, int, int, int]:
    q64  = (P64  - 1)//2
    q128 = (P128 - 1)//2
    q256 = (P256 - 1)//2
    q512 = (P512 - 1)//2
    qvals = [q64, q128, q256, q512]
    qvals = [qval + (5 - (qval % 6)) for qval in qvals]
    gens = []
    primes = []
    gconsts = generator_consts()
    for idx, (q, PRIME, gconst) in enumerate(zip(qvals, PRIMES, gconsts)):
        qmax = (PRIME - 1)//2
        while not sophie_germain(q) or q > qmax:
            q -= 6
        p = 2*q + 1
        g = gconst
        while not is_generator(g, q):
            g = (g - 1) % p
        gens.append(g)
        primes.append(p)
    return *gens, *primes

g64, g128, g256, g512, p64, p128, p256, p512 = generators()


def next_prime(n: int) -> int: # always returns the next prime after n, regardless of whether n itself is prime or not
    if n < 2:
        return 2
    n += 2 - (n % 2 == 0)
    while not miller_rabin(n):
        n += 2
    return n

def get_constants() -> list:
    b = hashlib.shake_256(TAG_CONST).digest(8*ROUNDS64 + 16*ROUNDS128 + 32*ROUNDS256)
    vals = []
    for idx in range(ROUNDS64):
        vals.append(to_int(b[idx* 8:idx* 8+ 8]))
    for idx in range(ROUNDS128):
        vals.append(to_int(b[ROUNDS64*8 + idx*16:ROUNDS64*8 + idx*16 + 16]))
    for idx in range(ROUNDS256):
        vals.append(to_int(b[ROUNDS64*8 + ROUNDS128*16 + idx*32:ROUNDS64*8 + ROUNDS128*16 + idx*32 + 32]))
    return vals

BC3MIX_CONSTANTS = get_constants()
BC3MIX_BASE      = hashlib.sha3_512(TAG_BASE).digest()

def final_constants() -> list:
    b = hashlib.shake_256(TAG_FINAL).digest(32*FROUNDS)
    return list(to_int(b[idx*32:idx*32+32]) for idx in range(FROUNDS))

FINAL_CONSTANTS = final_constants()

'''def get_nslen_const(nbits: int) -> int:
    if nbits not in {512, 256, 128, 64, 32, 16, 8, 4, 2, 1}:
        raise ValueError("Invalid bit length.")'''

# ================================================================

def rotl(x: int, n: int, w: int) -> int:
    n %= w
    x = unsigned(x, w)
    if not n:
        return x
    return unsigned(((x << n) | (x >> (w - n))), w)

def rotr(x: int, n: int, w: int) -> int:
    n %= w
    x = unsigned(x, w)
    if not n:
        return x
    return unsigned(((x >> n) | (x << (w - n))), w)


def ch(x: int, y: int, z: int, w: int) -> int:
    return (x & y) ^ (unsigned(~x, w) & z)
def maj(x: int, y: int, z: int) -> int:
    return (x & y) ^ (x & z) ^ (y & z)

# sigma function values for 64-bit integers are taken directly from the SHA-512 standard
S0_vals = {64: (28, 34, 39), 128: (57,  63, 92), 256: (113, 146, 171)}
S1_vals = {64: (14, 18, 41), 128: (35,  44, 51), 256: ( 88,  97, 201)}
s0_vals = {64: ( 1,  8,  7), 128: (42,  83, 20), 256: (131,  57,  56)}
s1_vals = {64: (19, 61,  6), 128: (24, 119, 18), 256: ( 53, 247,  26)}
bb_vals = {64:  51,          128:  54,           256:   81}
gm_vals = {64: (30, 38, 12), 128: (48,  99, 22), 256: ( 58, 183,  32)}

# All transformations just below are full rank, except for `compress`, which has rank w-1 (as intended)
def Sig0(x: int, w: int) -> int:
    return rotr(x, S0_vals[w][0], w) ^ rotr(x, S0_vals[w][1], w) ^ rotr(x, S0_vals[w][2], w)
def Sig1(x: int, w: int) -> int:
    return rotr(x, S1_vals[w][0], w) ^ rotr(x, S1_vals[w][1], w) ^ rotr(x, S1_vals[w][2], w)
def sig0(x: int, w: int) -> int:
    return rotr(x, s0_vals[w][0], w) ^ rotr(x, s0_vals[w][1], w) ^ (x >> s0_vals[w][2])
def sig1(x: int, w: int) -> int:
    return rotr(x, s1_vals[w][0], w) ^ rotr(x, s1_vals[w][1], w) ^ (x >> s1_vals[w][2])
def beta(x: int, w: int) -> int:
    return x ^ Sig0(x, w) ^ Sig1(x, w) ^ sig0(x, w) ^ sig1(x, w) ^ rotl(x, bb_vals[w], w)
def gamma(x: int, y: int, w: int) -> int:
    return x ^ beta(y, w) ^ rotr(y, gm_vals[w][0], w) ^ rotl(sig1(x, w), gm_vals[w][1], w) ^ (y >> gm_vals[w][2])
def compress(x: int, w: int) -> int:
    return x ^ rotl(x, 1, w) # loses exactly 1 bit of information, since 2^w inputs -> 2^(w-1) outputs

assert compress(g256, 256) == compress(u256(~g256), 256)

# ================================================================

'''
secp256k1 Tooling
-----------------

The utility of the BC3Mix hash function does NOT depend upon the classical irreversibility of elliptic curve scalar multiplication.

The purpose of the point additions and scalar multiplications on secp256k1 are to provide additional non-linearity, diffusion and hardware isolation from existing ASICs.

Even once elliptic curve cryptography has been fully broken by sufficiently large error-correcting quantum computers, its usefullness to BC3Mix will not be materially affected.
'''

# secp256k1 constants
P    = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEFFFFFC2F
A, B = 0, 7
Gx   = 55066263022277343669578718895168534326250603453777594175500187360389116729240
Gy   = 32670510020758816978083085130507043184471273380659243275938904335757337482424
G    = (Gx, Gy)
N    = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141

INVALID_TAG   = b"BC3Mix-invalid-secp256k1-point/BitcoinIII-PoW/2026"
INVALID_POINT = (P, to_int(hashlib.sha3_256(INVALID_TAG).digest()))

def is_on_secp256k1(point: tuple[int, int]) -> bool:
    x, y = point
    if not (0 <= x and x < P and 0 <= y and y < P):
        return False
    if pow(y, 2, P) != ((pow(x, 3, P) + 7) % P): # ((y*y) % P) != ((x*x*x + B) % P):
        return False
    return True

def secp256k1_point(x: int, negative: bool = False) -> tuple[int, int]:
    assert (P % 4) == 3 # obviously true for secp256k1
    x %= P
    ysq = (pow(x, 3, P) + 7) % P
    y = pow(ysq, (P + 1)//4, P)
    while not is_on_secp256k1((x, y)):
        x += 1
        x %= P
        ysq = (pow(x, 3, P) + 7) % P
        y = pow(ysq, (P + 1)//4, P)
    return x, (y*(1 - 2*negative)) % P


def secp256k1_add(p: tuple[int, int], q: tuple[int, int]) -> tuple[int, int] | None:
    if p is None:
        return q
    if q is None:
        return p
    if not is_on_secp256k1(p) or not is_on_secp256k1(q):
        # raise ValueError("Both p and q must be on secp256k1.")
        return INVALID_POINT
    if p == q:
        if p[1] == 0:
            return None
        l = ((3*p[0]*p[0] + A)*pow(2*p[1], -1, P)) % P
    else:
        if p[0] == q[0]:
            return None
        l = ((q[1] - p[1])*pow(q[0] - p[0], -1, P)) % P
    x = (l*l - p[0] - q[0]) % P
    return x, (l*(p[0] - x) - p[1]) % P

def secp256k1_mul(k: int, p: tuple[int, int]) -> tuple[int, int] | None:
    # if k == 0 or k >= N:
        # raise ValueError("Error: k must be within [1, N).")
    k %= N # would be bad for actual private key material, but for mixing purposes, determinism is required
    if not is_on_secp256k1(p):
        # raise ValueError("p must be on secp256k1.")
        return INVALID_POINT
    r = None
    while k:
        if k & 1:
            r = p if r is None else secp256k1_add(r, p)
        p = secp256k1_add(p, p)
        k >>= 1
    '''if r is None:
        raise ValueError("Multiplication resulted in point at infinity!")'''
    return r

def safe_secp256k1_mul(k: int, p: tuple[int, int]) -> tuple[int, int]:
    sprod = secp256k1_mul(k, p)
    return INVALID_POINT if sprod is None else sprod


def safe_inverse(n: int, p: int) -> int:
    return pow(n, -1, p) if (n % p) != 0 else 0

POINTS_TAG = BC3MIX_TAG + b"/Alternative-secp256k1-points"

def alt_points() -> tuple[tuple, tuple, tuple, tuple]:
    h = hashlib.shake_256(POINTS_TAG).digest(32*4)
    xcoords = [to_int(h[idx*32:idx*32+32]) for idx in range(4)]
    points = []
    for x in xcoords:
        x, y = secp256k1_point(x)
        points.append((x, y))
    return tuple(points)

H, J, K, L = alt_points()

# ================================================================

'''
BC3Fold
-------

BC3Fold is provided only as a crude compressor to allow arbitrary-length inputs to be passed to BC3Mix.

BC3Fold will never be used in BC3 consensus code.
'''

BC3FOLD_TAG = BC3MIX_TAG + b"/BC3Fold"

def bc3fold_const() -> int:
    return to_int(hashlib.blake2b(BC3FOLD_TAG, digest_size=64, person=b"arbitrary-length").digest())

BC3FOLD_CONST = bc3fold_const()
BC3FOLD_ROUNDS = 64

def bc3fold(data: bytes) -> bytes:
    lbytes = len(data)
    lbits = lbytes*8
    # if lbits == BC3MIX_INPUTLEN:
    #     return data
    if lbits >= 2**512: # lol
        raise ValueError("Error: too much data!")
    assert is_generator(g512, (p512 - 1)//2)
    data += b"\x80" # 0b10000000
    data += ((64 - ((lbytes + 1) % 64)) % 64)*b"\x00"
    data += to_bits(lbits, 512)
    lbytes = len(data)
    lbits = lbytes*8
    c0 = BC3FOLD_CONST
    s1 = u256(BC3FOLD_CONST >> 256)
    s2 = u256(BC3FOLD_CONST)
    for idx in range(lbytes//64):
        # print(f"len(data) == {len(data)}\nidx = {idx}")
        dt = to_int(data[idx*64:idx*64+64])
        c0 = u512(pow(g512, c0, p512) + rotr(c0, 237, 512))
        c1 = u256(c0 >> 256)
        c2 = u256(c0)
        d0 = u512(pow(c0 ^ dt, E512, P512) + rotl(dt, 291, 512))
        d1 = u256(d0 >> 256)
        d2 = u256(d0)
        f1 = d1 ^ s1
        f2 = d2 ^ s2
        for _ in range(BC3FOLD_ROUNDS):
            tt = c1
            c1 = u256(pow(g256, c2, p256) + beta(c1, 256))
            c2 = u256(pow(g256, tt, p256) + beta(c2, 256))
            w1 = u256(pow(f1, E256, P256) + beta(f2, 256))
            w2 = u256(pow(g256, f2, p256) + beta(f1, 256) + c2)
            w3 = u256(f1 + f2 + c1)
            x1, y1 = safe_secp256k1_mul(w1, G)
            x2, y2 = safe_secp256k1_mul(w2, G)
            x3, y3 = safe_secp256k1_mul(w3, G)
            f2 = u256(beta(w2, 256) + gamma(y1, w1, 256) + ch(y2, w1, f2, 256) + w3)
            f1 = u256(f2 + sig0(x2, 256) + Sig1(y2, 256) + w1 + maj(w2, y1, x2) + ch(y3, x1, y2, 256) + x3)
        c0 = (c1 << 256) + c2
        s1 += f1
        s2 += f2
        s1, s2 = u256(s1), u256(s2)
    return to_bits((s1 << 256) + beta(s2, 256), 512)

    # l = pow(gfold, lbits, p64)

# ================================================================


def bc3mix(data: bytes) -> bytes:
    '''bytelen = len(data)
    bitlen  = 8*bytelen
    if bitlen >= 2**256:
        raise ValueError("Error: input length too large.")
    if bitlen != BC3MIX_INPUTLEN:
        accums = [0, 0, 0, 0, 0, 0, 0]
        for idx, bytewidth in enumerate([64, 32, 16, 8, 4, 2, 1]):
            while len(data) >= bytewidth:
                num = to_int(data[:bytewidth])
                data = data[bytewidth:]
                accums[idx] ^= num
        # raise ValueError("Error: input length.") # data = hashlib.sha3_256(data).digest()'''
    folded = 0
    if len(data)*8 != BC3MIX_INPUTLEN:
        data = bc3fold(data) # raise ValueError("Error: input length.")
        folded = 1
    a1 = to_int(data[  : 8])
    a2 = to_int(data[ 8:16])
    a3 = to_int(data[16:24])
    a4 = to_int(data[24:32])
    a5 = to_int(data[32:40])
    a6 = to_int(data[40:48])
    a7 = to_int(data[48:56])
    a8 = to_int(data[56:  ])
    b1 = to_int(BC3MIX_BASE[  : 8])
    b2 = to_int(BC3MIX_BASE[8 :16])
    b3 = to_int(BC3MIX_BASE[16:24])
    b4 = to_int(BC3MIX_BASE[24:32])
    b5 = to_int(BC3MIX_BASE[32:40])
    b6 = to_int(BC3MIX_BASE[40:48])
    b7 = to_int(BC3MIX_BASE[48:56])
    b8 = to_int(BC3MIX_BASE[56:  ])
    c1 = a1 ^ b1
    c2 = a2 ^ b2
    c3 = a3 ^ b3
    c4 = a4 ^ b4
    c5 = a5 ^ b5
    c6 = a6 ^ b6
    c7 = a7 ^ b7
    c8 = a8 ^ b8
    message_schedule = []
    message_schedule.append(a1)
    message_schedule.append(a2)
    message_schedule.append(a3)
    message_schedule.append(a4)
    message_schedule.append(a5)
    message_schedule.append(a6)
    message_schedule.append(a7)
    message_schedule.append(a8)
    for idx in range(8, END64):
        message_schedule.append(
            u64(
                gamma(message_schedule[idx-8], message_schedule[idx-4], 64) +
                gamma(message_schedule[idx-7], message_schedule[idx-3], 64) +
                gamma(message_schedule[idx-6], message_schedule[idx-2], 64) +
                gamma(message_schedule[idx-5], message_schedule[idx-1], 64)
                )
            )
    for idx in range(END64, END128):
        message_schedule.append(
            u128(
                beta(message_schedule[idx-8], 128) +
                beta(message_schedule[idx-7], 128) +
                beta(message_schedule[idx-4], 128) +
                beta(message_schedule[idx-3], 128)
                )
            )
    for idx in range(END128, END256):
        message_schedule.append(
            u256(
                beta(message_schedule[idx-7], 256) +
                beta(message_schedule[idx-6], 256) +
                beta(message_schedule[idx-2], 256) +
                beta(message_schedule[idx-1], 256)
                )
            )
    assert len(message_schedule) == BC3MIX_ROUNDS
    # c1, c2, c3, c4, c5, c6, c7, c8 = 0, 0, 0, 0, 0, 0, 0, 0
    for idx in range(ROUNDS64):
        constant = BC3MIX_CONSTANTS[idx]
        msg      = message_schedule[idx]
        # print(c1, c2, sig0(c2), P)
        d1 = u64(pow(c1 ^ sig0(c2, 64), E64, P64) + rotr(c6, 7, 64) + rotl(c5, 13, 64))
        d2 = u64(pow(c3 ^ sig1(c4, 64), E64, P64) + ch(c5, c6, c7, 64) + maj(c1, c4, c8))
        d3 = u64(c8 + Sig0(c7, 64) + constant)
        d4 = u64(c5 + Sig1(c1, 64) + d1 + msg + pow(g64, d3, p64))
        c8 = u64(c7 + folded)
        c7 = u64(c6 + d1 + sig0(((d1*d3) % P64), 64))
        c6 = u64(c5 + sig1(d2 ^ d3, 64))
        c5 = c4
        c4 = u64(c3 + d4)
        c3 = c2
        c2 = c1 ^ d3
        c1 = u64(gamma(d1, d2, 64) + (d3 ^ d4) + beta(((d2*d4) % P64), 64))
    f1 = (c1 << 64) + c5
    f2 = (c2 << 64) + c6
    f3 = (c3 << 64) + c7
    f4 = (c4 << 64) + c8
    for idx in range(END64, END128):
        constant = BC3MIX_CONSTANTS[idx]
        msg      = message_schedule[idx]
        g1 = u128(pow(f1 ^ beta(f3, 128), E128, P128) + sig0(f2 ^ f4, 128) +  ch(f2, f3, f4, 128))
        g2 = u128(pow(f2 ^ beta(f4, 128), E128, P128) + sig1(f1 ^ f3, 128) + maj(f1, f2, f3))
        g3 = u128(rotl(u128(~f1), 29, 128) + rotr(u128(~f2), 7, 128) + f3 + u128(~f4) + msg + pow(g128, f3, p128))
        g4 = u128(rotl(u128(~f3), 29, 128) + rotr(u128( f4), 7, 128) + f2 + u128(~f1) + constant)
        f4 = u128(f3 + g1)
        f3 = f2
        f2 = u128(f1 + g3 + beta(g4, 128))
        f1 = u128(g2 + Sig0(g1 ^ g3 ^ g4, 128))
    h1 = (f1 << 128) + f3
    h2 = (f2 << 128) + f4
    for idx in range(END128, END256):
        constant = BC3MIX_CONSTANTS[idx]
        msg      = message_schedule[idx]
        j1 = u256(pow(rotl(h1, 11, 256) ^ h2,    E256, P256) +  beta(h1 ^ h2, 256))
        j2 = u256(pow(h1 ^ beta(u256(~h2), 256), E256, P256) + gamma(h1,  h2, 256))
        j3 = u256(gamma(j1, j2, 256) + pow(j1, E256, P256) + constant)
        j4 = u256(gamma(j3, beta(h2, 256), 256) + pow(j2, E256, P256) + msg + ch(j1, j2, j3, 256))
        j5, j6  = safe_secp256k1_mul(h1, H)
        j7, j8  = safe_secp256k1_mul(h2, J)
        j9, j10 = safe_secp256k1_mul(j1, K)
        j11,j12 = safe_secp256k1_mul(j3, L)
        h2 = u256(h1 + gamma(j1, j3, 256) + maj(j2, j3, j4) + j5 + j8 + ch(j1, j6, j7, 256) + beta(j10, 256) + j11)
        h1 = u256(beta(j2, 256) + gamma(j3, j4, 256) + Sig1(((j1*j2) % P256), 256) + maj(j7, j6, j5) + Sig0(j9, 256) + j12)
    u1 = h1
    u2 = u256(h2 + folded)
    for fconst in FINAL_CONSTANTS:
        k1 = u256(pow(g256, u1, p256) + beta(u2, 256))
        k2 = u256(pow(g256, u2, p256) + gamma(u1, u2, 256) + ch(k1, u2, u1, 256))
        k3 = u256(safe_inverse(k2, p256) + beta(u1, 256) + beta(u2 ^ k1 ^ fconst, 256))
        u2 = u256((k1 ^ u1) + maj(k1, k2, u2) + beta(k3, 256))
        u1 = u256(beta(k1, 256) + k2)
    final = u256(u1 + beta(u2, 256))
    # print(f"h1={h1:064x},h2={h2:064x}")
    return to_bits(final, 256) # to_bytes(h1, 256) + to_bytes(h2, 256)
    # return to_bytes(c1, 32) + to_bytes(c2, 32) + to_bytes(c3, 32) + to_bytes(c4, 32) + to_bytes(c5, 32) + to_bytes(c6, 32) + to_bytes(c7, 32) + to_bytes(c8, 32)


def print_constants() -> None:
    sep = '='
    print(f"{sep*64}\nBC3MIX_BASE CONSTANTS:")
    print(f"\n----\n")
    for constant in [to_int(BC3MIX_BASE[idx*8:idx*8+8]) for idx in range(8)]:
        print(f"\t0x{constant:016x}")
    print(f"\n----\n")
    print(f"{sep*64}\nBC3MIX ROUND64 CONSTANTS:")
    print(f"\n----\n")
    for idx in range(ROUNDS64):
        constant = BC3MIX_CONSTANTS[idx]
        print(f"\t0x{constant:016x}")
    print(f"\n----\n")
    print(f"E64 = 0x{E64:016x}")
    print(f"P64 = 0x{P64:016x}")
    print(f"g64 = 0x{g64:016x}")
    print(f"p64 = 0x{p64:016x}")
    print(f"\n----\n")
    print(f"{sep*68}\nBC3MIX ROUND128 CONSTANTS:")
    print(f"\n----\n")
    for idx in range(END64, END128):
        constant = BC3MIX_CONSTANTS[idx]
        print(f"\t0x{constant:032x}")
    print(f"\n----\n")
    print(f"E128 = 0x{E128:032x}")
    print(f"P128 = 0x{P128:032x}")
    print(f"g128 = 0x{g128:032x}")
    print(f"p128 = 0x{p128:032x}")
    print(f"\n----\n")
    print(f"{sep*64}\nBC3MIX ROUND256 CONSTANTS:")
    print(f"\n----\n")
    for idx in range(END128, END256):
        constant = BC3MIX_CONSTANTS[idx]
        print(f"\t0x{constant:064x}")
    print(f"\n----\n")
    print(f"E256            = 0x{E256:064x}")
    print(f"P256            = 0x{P256:064x}")
    print(f"H.x             = 0x{H[0]:064x}")
    print(f"H.y             = 0x{H[1]:064x}")
    print(f"J.x             = 0x{J[0]:064x}")
    print(f"J.y             = 0x{J[1]:064x}")
    print(f"K.x             = 0x{K[0]:064x}")
    print(f"K.y             = 0x{K[1]:064x}")
    print(f"L.x             = 0x{L[0]:064x}")
    print(f"L.y             = 0x{L[1]:064x}")
    print(f"INVALID_POINT.x = 0x{INVALID_POINT[0]:064x}")
    print(f"INVALID_POINT.y = 0x{INVALID_POINT[1]:064x}")
    print(f"\n----\n")
    print(f"{sep*64}\nBC3MIX FINAL CONSTANTS:")
    print(f"\n----\n")
    for fconst in FINAL_CONSTANTS:
        print(f"\t0x{fconst:064x}")
    print(f"\n----\n")
    print(f"g256 = 0x{g256:064x}")
    print(f"p256 = 0x{p256:064x}")
    print(f"\n----\n")
    print(f"{sep*64}\nBC3FOLD CONSTANTS:")
    print(f"\n----\n")
    print(f"BC3FOLD_CONST = 0x{BC3FOLD_CONST:064x}")
    print(f"\n----\n")
    print(f"E512 = 0x{E512:0128x}")
    print(f"P512 = 0x{P512:0128x}")
    print(f"g512 = 0x{g512:0128x}")
    print(f"p512 = 0x{p512:0128x}")
    print(f"\n----\n")


def sha3_256t(data: bytes) -> bytes:
    return hashlib.sha3_256(hashlib.sha3_256(hashlib.sha3_256(data).digest()).digest()).digest()



BC3_GENESIS_BLOCKHASH_ASCII  = b"000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6"
BC3_SHA3FORK_BLOCKHASH_ASCII = b"000000007c535e87764888eaf5d38359e2ba731a9fc075d01448cd90616575ab"


def main():
    '''num = to_int(hashlib.sha256(b"BC3Dev").digest())
    for i in range(256):
        num = compress(num, 256)
        print(f"compress = {hex(num)}")'''
    parser = ap.ArgumentParser()
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()
    '''a = 14
    b = 27
    print(beta(a, 64))
    print(beta(b, 64))
    print(beta(a, 64) ^ beta(b, 64))
    print(beta(a ^ b, 64))'''
    '''for fname in args.files:
        with open(fname, "rb") as f:
            b = f.read()
        before = time.time_ns()
        res = bc3mix(b)
        after = time.time_ns()
        print(f"duration = {(after - before)/1_000_000_000}s")
        print(f"Hash = {res.hex()}")
        before = time.time_ns()
        res = sha3_256t(b)
        after = time.time_ns()
        print(f"duration = {(after - before)/1_000_000_000}s")
        print(f"Hash = {res.hex()}")'''
    print_constants()
    print("======== TEST VECTORS ========")
    vec0 = b"\x00"*64
    hash0 = bc3mix(vec0)
    print(f"Vector = 0x{vec0.hex()}")
    print(f"BC3Mix = 0x{hash0.hex()}")
    print("======== ============ ========")
    vecf = b"\xff"*64
    hashf = bc3mix(vecf)
    print(f"Vector = 0x{vecf.hex()}")
    print(f"BC3Mix = 0x{hashf.hex()}")
    print("======== ============ ========")
    vecup = bytes(idx for idx in range(64))
    hashup = bc3mix(vecup)
    print(f"Vector = 0x{vecup.hex()}")
    print(f"BC3Mix = 0x{hashup.hex()}")
    print("======== ============ ========")
    vecdown = vecup[::-1]
    hashdown = bc3mix(vecdown)
    print(f"Vector = 0x{vecdown.hex()}")
    print(f"BC3Mix = 0x{hashdown.hex()}")
    print("======== ============ ========")
    vecgen = BC3_GENESIS_BLOCKHASH_ASCII
    hashgen = bc3mix(vecgen)
    print(f"Vector = 0x{vecgen.hex()}")
    print(f"BC3Mix = 0x{hashgen.hex()}")
    print("======== ============ ========")
    vecfork = BC3_SHA3FORK_BLOCKHASH_ASCII
    hashfork = bc3mix(vecfork)
    print(f"Vector = 0x{vecfork.hex()}")
    print(f"BC3Mix = 0x{hashfork.hex()}")
    print("======== ============ ========")
    vecarb = b"Arbitrary Length Byte String"
    hasharb = bc3mix(vecarb)
    print(f"Vector = \"{vecarb.decode()}\"")
    print(f"BC3Mix = 0x{hasharb.hex()}")
    print("======== ============ ========")
    vecarb2 = b"Another Arbitrary Length Byte String"
    hasharb2 = bc3mix(vecarb2)
    print(f"Vector = \"{vecarb2.decode()}\"")
    print(f"BC3Mix = 0x{hasharb2.hex()}")
    print("======== ============ ========")
    vecarb3 = b"Another Arbitrary Length Byte Strinh"
    hasharb3 = bc3mix(vecarb3)
    print(f"Vector = \"{vecarb3.decode()}\"")
    print(f"BC3Mix = 0x{hasharb3.hex()}")
    print("======== ============ ========")
    vecarb4 = b"Another arbitrary-length byte string that is over 64 bytes long!! Yeah."
    hasharb4 = bc3mix(vecarb4)
    print(f"Vector = \"{vecarb4.decode()}\"")
    print(f"BC3Mix = 0x{hasharb4.hex()}")
    print("======== ============ ========")
    vec_empty = b""
    hash_empty = bc3mix(vec_empty)
    print(f"Vector = \"{vec_empty.decode()}\"")
    print(f"BC3Mix = 0x{hash_empty.hex()}")
    '''print("======== TEST VECTORS (BC3Mix-Simple) ========")
    vec0 = b"\x00"*64
    hash0 = bc3mix_simple(vec0)
    print(f"Vector = 0x{vec0.hex()}")
    print(f"BC3Mix = 0x{hash0.hex()}")
    print("======== ============ ========")
    vecf = b"\xff"*64
    hashf = bc3mix_simple(vecf)
    print(f"Vector = 0x{vecf.hex()}")
    print(f"BC3Mix = 0x{hashf.hex()}")'''


if __name__ == "__main__":
    main()
