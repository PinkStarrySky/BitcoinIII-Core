# BC3Hash consensus and integration

This BitcoinIII candidate is based on Bitcoin Core v31.1. Mainnet switches from
SHA3-256t to BC3Hash and aserti9-2d at height **64,400**, inclusive. The inherited genesis blocks,
network magic, ports, address encodings, monetary rules, and proof-of-work limits
are preserved. Runtime hash mode, caching, and work scheduling do not select
consensus rules.

## Network defaults

| Chain | First SHA3-256t height | First BC3Hash height | P2P / RPC |
|---|---:|---:|---|
| main | 30,240 | 64,400 | 38338 / 38337 |
| testnet3 | 2,016 | 64,400 | 28338 / 28337 |
| testnet4 | 2,016 | 64,400 | 58338 / 58337 |
| signet | 2,016 | 64,400 | 48338 / 48337 |
| regtest | 2,016 | 4,032 | 28448 / 28447 |

Public-network heights and targets are fixed consensus parameters. Regtest can
override heights using `-testactivationheight=sha3@144` and
`-testactivationheight=bc3@151`. BC3 accepts any positive height; the historical
SHA3 override must remain a positive retarget boundary. If regtest activates
BC3Hash first, the later SHA3 activation is superseded.

Regtest retains its inherited difficulty-one genesis. Tests can explicitly use
`-testactivationheight=easymining@1` to begin easy mining after that genesis; a
SHA3 height override also gives the synthetic SHA3 fork an easy target. The
separate `-test=bc3asert` profile starts at `0x207fffff`, resets at F to
`0x2070ffff`, and disables both minimum-difficulty exceptions and no-retargeting.
The old `-test=bc3retarget` name is retained as an alias for this ASERT profile;
its superseded scaling-factor semantics are intentionally removed. Without
this profile, regtest resets to `0x207fffff` at F and preserves the parent's
target afterward, including delayed blocks and old 144-block boundaries.
These profiles apply only to regtest. See [configuration and arithmetic details](bc3/asert.md).

## Header identity and version rules

Serialize exactly 80 bytes: little-endian version, the two 32-byte hashes in
internal byte order, then little-endian time, nBits, and nonce. Hash selection
uses the serialized version alone:

| Bit 11 (`0x800`) | Bit 12 (`0x1000`) | Algorithm |
|---|---|---|
| clear | clear | double SHA-256 |
| clear | set | triple SHA3-256 (SHA3-256t) |
| set | either | BC3Hash |

Neither selector is removed from the preimage. Changing bit 12 after activation
therefore changes the digest. Raw digest bytes are stored in `uint256`; RPC
block identifiers display those bytes in reverse order, as hexadecimal.

Before SHA3 activation, both bits must be clear. During the SHA3 era, only bit
12 must be set. At and after BC3 activation, bit 11 must be set and bit 12 may
have either value. Height means the candidate parent's height plus one, including
side branches and reorganizations. Templates expose the required selector in
`vbrequired`; version rolling must preserve that required bit.

**Compatibility constraint:** the older client permits premature bit 11 and
hashes it with its historical algorithm. Assigning BC3Hash to that bit and
rejecting it before activation is an additional pre-activation consensus
restriction. A historical audit can demonstrate preservation of observed block
IDs, but cannot prevent a future old-client-valid premature-bit block. Deployment
must coordinate this reservation before treating the candidate as ready.

## Frozen hash definition

The exact supplied Python references and constants are in [bc3/reference](bc3/reference),
with SHA-256 fingerprints in [source-hashes.json](bc3/reference/source-hashes.json).
The multi-branch `bc3hash()` function is authoritative. `bc3hash_alt()`,
`bc3mix_simple()`, and arbitrary-length folding do not select consensus hashing.

Let `D` be the ASCII bytes `BC3Hash-BlockHash-Algorithm/BitcoinIII-PoW/2026` and
`h` the serialized header. Concatenation adds no terminator or extra separator:

```text
s384 = SHA3-384(D || "/SHA3-384" || h)
s512 = SHA3-512(D || "/SHA3-512" || h)
mix  = BC3Mix512(s512)
sha  = SHA-512(D || "/SHA-512" || h)
r160 = RIPEMD-160(D || "/RIPEMD-160" || h)
bs   = BLAKE2s-256(D || "/BLAKE2s" || h, person=0a20e811610908ba)
bb   = BLAKE2b-512(D || "/BLAKE2b" || h, person=1e80f2fddc5818d6fe9b581e3bd4930b)
hash = SHA3-256(D || "/SHA3-256" || s384 || mix || sha || r160 || bs || bb)
```

Personalization fields are raw decoded bytes. BC3Mix consumes exactly the raw
64-byte SHA3-512 digest. Its big-endian words, constants, modular arithmetic,
secp256k1 points, round order, and invalid-point sentinel are defined by the
frozen reference. [Header vectors](bc3/vectors/header-vectors.json) cover all
four selector combinations and raw/display byte order.

The isolated backend uses the existing, unchanged Core secp256k1 implementation.
Its variable-time arithmetic handles public hash inputs only. No signature or
wallet arithmetic is replaced. The current backend requires a 64-bit compiler
supporting `unsigned __int128`; unsupported compilers fail configuration.

## Activation target

At BC3 activation, require exactly `nBitsBC3Height`: **`0x1c0ffff0`**
(difficulty 16) on mainnet, testnet3, testnet4, and signet. No old-epoch retarget,
candidate timestamp, testnet exception, or ASERT calculation can change F.
For mainnet, with `F = 64400`:

```text
height < F: historical BC3 rules
height == F: 0x1c0ffff0
height > F:
    CalculateASERT(DecodeCompact(0x1c0ffff0), nPowTargetSpacing,
                   time(parent) - time(branch block F-1),
                   parent.height - F, powLimit, 172800).GetCompact()
```

F is the anchor block and its parent's timestamp is the reference time. The
inherited mainnet limit remains
`00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff`.
The integer calculation uses the degree-9/Q31 aserti9-2d rules documented in
[the ASERT specification](bc3/asert.md). Mainnet, testnet3 and testnet4 use
primitive integer types and `arith_uint256`. Only regtest and signet use 512-bit
intermediate targets because their inherited limits exceed 224 bits. Both
backends implement identical rounding and clamping rules.
The historical SHA3 reset and all pre-F retarget behavior are unchanged.
After F, testnet3/testnet4 allow a minimum target after a delay greater than
twice `nPowTargetSpacing`; the next timely block returns directly to absolute
ASERT. Signet has no minimum-difficulty exception. Old epoch boundaries have
no effect on ASERT. BIP94's separate timestamp checks and the miner's timestamp
floor remain in force at their original boundaries.

The retained mainnet limit still requires about 2^32 attempts per minimum-difficulty
block. ASERT cannot ease the target beyond that limit.

## Resource controls and mining

`-bc3hashmode=compact` is the default and uses about 7 MiB of immutable tables;
`fast` uses about 257 MiB. Outputs are identical. `-bc3hashcache=64` sets the
shared digest cache's default MiB budget; zero disables persistent entries.
Both settings freeze before worker startup. Cache keys contain all 80 bytes;
entries contain locally computed digests, never validity decisions. The cache
shares identical in-flight computations, evicts within a fixed allocation, and
hashes outside shard locks. Bounded per-message memos retain computed hashes
through header presynchronization even with the cache disabled.

Cheap target and contextual checks precede expensive hashing where possible.
Each peer retains at most one pending 2,000-header wire batch. Processing yields
between peers after eight header lookups that compute a BC3 hash or wait for an
in-flight computation; cache and memo hits do not consume that quantum. The
complete batch then enters normal header synchronization, preserving message
ordering, getheaders continuation, and upstream work checks.

A redownload memo holds at most 18,092 exact-header/digest entries, covering the
largest network buffer plus one wire batch. Current and released batches also
have bounded memos. This memory is separate from the shared cache budget.
Existing receive backpressure and connection limits remain in force. There is
no new global CPU quota or aggregate admission counter: many peers and distinct
valid inputs can still consume CPU and grow work-backed header storage. These
controls do not change valid proof-of-work or replace contextual validation.

Presync and redownload independently retain their branch's F-1 timestamp and
validate exact ASERT targets before counting work. Mainnet uses commitment
period 250 with the existing 15,218-header redownload buffer. The
[updated resource analysis](bc3/asert-headersync.md) replaces the historical
minimum-chainwork-height assumption with a bound that grants no mining-cost
credit. Run `python3 test/util/check_bc3_presync.py` to reproduce it.

Internal nonce scanning bypasses the shared cache. Pools and miners must hash
the full wrapper and serialized header, preserve bit 11 after F, and submit
actual BC3Hash work. Share-difficulty conventions remain separate from network
acceptance. Legacy miners, pools, explorers, and block-ID consumers need updates.

Index loading checks stored hashes and proof of work, then rechecks mandatory
version and exact branch-specific difficulty after linking ancestors. This also
runs with `-reindex-chainstate`. An incompatible old-client header anywhere in
the index requires full `-reindex`; the log identifies its height, hash, and
status. Ordinary invalid block bodies still have valid admitted headers and do
not prevent startup. Even a known-invalid incompatible header requires reindex,
because `reconsiderblock` can clear failure flags without header admission.

## Reproducible checks

Build out of tree using portable release flags. `bc3_crypto_tests` checks the
supplied vectors, independent big-integer arithmetic, curve boundaries, streaming,
unaligned input, and concurrent initialization in compact and fast modes.
`bc3_header_tool selftest compact 0` and `selftest compact 1` check all header
selectors, byte mutations, exact cache reuse, concurrency, eviction, and budgets.
`bc3_calibrate` compares complete BC3Hash against the upstream SHA3-256t primitive.
The test suite includes activation/retarget vectors, network defaults, and genuine
BC3Hash fork/reorg/mining tests on isolated loopback nodes.
`python3 test/util/bc3_target_oracle.py` independently verifies the frozen ASERT
target fixtures; `--write` regenerates them after an intentional consensus change.

Current validation outcomes and remaining untested platforms or integration
paths belong in the accompanying handoff reports. Frozen vectors and source
fingerprints establish reproducibility; they are not independent cryptographic
review or production release approval.

## Historical checkpoints

BC3's existing checkpoint map is restored, including all 20 mainnet entries
through height 56950 and the genesis entries for testnet3, testnet4 and regtest.
Signet has no checkpoints. Checkpoints are enabled by default; `-checkpoints=0`
or `-nocheckpoints` disables this policy without disabling proof of work,
minimum-chainwork admission, or header presynchronization.

The policy preserves the previous BC3/Bitcoin Core behavior: once a checkpoint
header is present in the local block index, new headers at heights **below**
that checkpoint are rejected as `bad-fork-prior-to-checkpoint`. Header-only
sync is sufficient to establish this floor; downloading the checkpoint's block
body is unnecessary. Already indexed headers, including historical ancestors
and previously accepted side branches, remain eligible for duplicate handling.
A checkpoint not yet present in the index does not establish a floor. This is
not a new consensus rule requiring exact hash equality at every checkpoint
height, nor does it retroactively invalidate previously indexed branches.

Checkpoint checks remain after the duplicate-header lookup. They depend on the
local block index, so placing them in the immutable pre-hash checks would reject
honest retransmissions of old headers. All deployed checkpoints precede BC3Hash
activation; an expensive BC3Hash marker on a known historical parent is rejected
by the existing version/height precheck before hashing. Checkpoint failures use
the restored validation result and peer punishment path. Kernel C and C++ API
users receive the appended `CHECKPOINT` result, preserving existing result
numbers.

As before, a full `-reindex` repeats header admission and checkpoint policy,
while `-reindex-chainstate` rebuilds UTXOs from already indexed blocks and does
not repeat contextual header checks. Checkpoints supplement the existing
headers-presync and minimum-chainwork protections; they do not replace them.
