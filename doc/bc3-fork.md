# BC3Hash consensus and integration

This BitcoinIII candidate is based on Bitcoin Core v31.1. Mainnet switches from
SHA3-256t to BC3Hash at height **64,512**, inclusive. The inherited genesis blocks,
network magic, ports, address encodings, monetary rules, and proof-of-work limits
are preserved. Runtime hash mode, caching, and work scheduling do not select
consensus rules.

## Network defaults

| Chain | First SHA3-256t height | First BC3Hash height | P2P / RPC |
|---|---:|---:|---|
| main | 30,240 | 64,512 | 38338 / 38337 |
| testnet3 | 2,016 | 64,512 | 28338 / 28337 |
| testnet4 | 2,016 | 64,512 | 58338 / 58337 |
| signet | 2,016 | 64,512 | 48338 / 48337 |
| regtest | 2,016 | 4,032 | 28448 / 28447 |

All activation heights are retarget boundaries. Public-network heights and
factors are fixed consensus parameters. Regtest can override the heights using
`-testactivationheight=sha3@144` and `-testactivationheight=bc3@288`. Each override
must be a positive retarget boundary. If regtest activates BC3Hash first, the
later SHA3 activation is superseded.

Regtest retains its inherited difficulty-one genesis. Tests can explicitly use
`-testactivationheight=easymining@1` to begin easy mining after that genesis; a
SHA3 height override also gives the synthetic SHA3 fork an easy target. The
separate `-test=bc3retarget` profile enables real retargeting with an initial
`0x1f008000` target, disables minimum-difficulty exceptions, and permits testing
the activation adjustment without target saturation. These profiles apply only
to regtest.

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

At BC3 activation, perform the ordinary retarget and multiply its unrounded
target by **51,200**: the fixed hash-cost ratio is 800 and remaining occupancy is
1/64. These are fixed consensus factors, not a runtime speed measurement.
For mainnet, with `F = 64512`:

```text
elapsed = clamp(time(F-1) - time(F-2016), 1209600/4, 1209600*4)
base = DecodeCompact(nBits(F-1))
ordinary = min(floor(base * elapsed / 1209600), powLimit)
scaled = min(powLimit, max(1, floor(ordinary * 800 * 64)))
nBits(F) = EncodeCompact(scaled)
```

There is one compact rounding, after scaling. Intermediates use 512-bit unsigned
arithmetic. The inherited mainnet limit remains
`00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff`.
The adjustment applies once, on each candidate branch at F; ordinary retargeting
resumes afterward. The SHA3 fork's historical fixed target reset is unchanged.
Testnet4 retains BIP94's epoch-first target selection. The height-only preliminary
transition check remains permissive under minimum-difficulty rules because it
does not receive that epoch-first target; contextual validation checks exact
nBits using the full branch history.

The retained mainnet limit still requires about 2^32 attempts per minimum-difficulty
block. Hash-cost scaling cannot ease the target beyond that limit. Capacity and
fixed-factor suitability require separate release review.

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

Mainnet uses commitment period 500 with the existing 15,218-header redownload
buffer. The upstream simulator, using BC3's historical minimum-chainwork height
56,950 and its conservative 6 Gbit/s attack model, gives about 2.33e-7 accepted
forged headers per attempt against a 2.05e-6 budget. This is model-based resource
analysis, not a DoS immunity guarantee. Run `python3 test/util/check_bc3_presync.py`
to reproduce the comparison with Bitcoin's original period 641.

Internal nonce scanning bypasses the shared cache. Pools and miners must hash
the full wrapper and serialized header, preserve bit 11 after F, and submit
actual BC3Hash work. Share-difficulty conventions remain separate from network
acceptance. Legacy miners, pools, explorers, and block-ID consumers need updates.

Index loading rechecks mandatory version and target rules. An old-client datadir
that followed an incompatible post-activation branch may require reindexing from
valid chain data. Test upgrade and recovery with separate datadirs before release.

## Reproducible checks

Build out of tree using portable release flags. `bc3_crypto_tests` checks the
supplied vectors, independent big-integer arithmetic, curve boundaries, streaming,
unaligned input, and concurrent initialization in compact and fast modes.
`bc3_header_tool selftest compact 0` and `selftest compact 1` check all header
selectors, byte mutations, exact cache reuse, concurrency, eviction, and budgets.
`bc3_calibrate` compares complete BC3Hash against the upstream SHA3-256t primitive.
The test suite includes activation/retarget vectors, network defaults, and genuine
BC3Hash fork/reorg/mining tests on isolated loopback nodes.
`python3 test/util/bc3_target_oracle.py` independently verifies both frozen target
fixtures; `--write` regenerates them after an intentional consensus change.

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
