# BC3 aserti3-2d consensus

Mainnet activates BC3Hash and ASERT at height 64,400. The activation header must
use exactly `0x1c0ffff0`, independent of its parent's difficulty, timestamp,
legacy epoch position, or any delayed-block exception. The mainnet proof-of-work
limit remains unchanged. See [the fork specification](../bc3-fork.md) for hash
selection and the full network table.

## Pinned upstream source

The integer `CalculateASERT` implementation and its test vectors come from
Bitcoin Cash Node **v29.2.0**, commit
**07576013c91ff4a3a74acd85f189c69121cdad1b**:

- [src/pow.cpp](https://github.com/bitcoin-cash-node/bitcoin-cash-node/blob/07576013c91ff4a3a74acd85f189c69121cdad1b/src/pow.cpp)
- [src/pow.h](https://github.com/bitcoin-cash-node/bitcoin-cash-node/blob/07576013c91ff4a3a74acd85f189c69121cdad1b/src/pow.h)
- [src/test/pow_tests.cpp](https://github.com/bitcoin-cash-node/bitcoin-cash-node/blob/07576013c91ff4a3a74acd85f189c69121cdad1b/src/test/pow_tests.cpp)
- [contrib/testgen/validate_nbits_aserti3_2d.py](https://github.com/bitcoin-cash-node/bitcoin-cash-node/blob/07576013c91ff4a3a74acd85f189c69121cdad1b/contrib/testgen/validate_nbits_aserti3_2d.py)

Copyright (c) 2017-2020 The Bitcoin developers (arithmetic),
Copyright (c) 2017-2022 The Bitcoin developers (upstream tests).
Distributed under the MIT software license, retained in the source headers and
the repository's [COPYING](../../COPYING). Only the ASERT arithmetic/interface
and relevant vectors were ported; BCH's other difficulty algorithms and
activation system were not copied.

## Reference and arithmetic

For a candidate after F, let `p` be its parent on the candidate's own branch.
The reference target is the decoded fixed activation target, the height
difference is `p.height - F`, and the elapsed time is
`p.time - p.GetAncestor(F-1).time`. With `s = nPowTargetSpacing`, the exponential
argument is `(elapsed - s * (height_difference + 1)) / 172800`.
F itself is the anchor, so the first adjustment at F+1 includes the F-1 to F
interval. The candidate timestamp does not affect mainnet difficulty.

The upstream integer approximation, truncation toward zero, signed shift,
polynomial, saturation, and compact encoding are preserved. Mainnet, testnet3,
and testnet4 have the upstream-required 32 leading zero target bits and use its
256-bit implementation. Regtest's 255-bit and signet's 234-bit inherited limits
do not satisfy that assertion. These two test networks explicitly select a
separate Boost 512-bit intermediate implementation, with checked left shifts
and saturation before narrowing. It matches upstream over the upstream range;
independent unbounded-integer vectors exercise the wider range. No new compiler
or platform restriction is introduced by ASERT.

References are derived from branch ancestry, with no global anchor cache, disk
index field, or database migration. Two branches sharing F-1 may have different
F timestamps. Branches diverging earlier may have different F-1 timestamps.
Both differences matter even though F has the same target. Headersync retains
separate compact contexts for presync and redownload, rebuilding each from its
indexed start and the headers in that phase.

## Network exceptions and configuration

| Network | Fixed target at F | After F | Arithmetic |
|---|---|---|---|
| main | `1c0ffff0` | ASERT | upstream |
| testnet3 | `1c0ffff0` | ASERT; delayed candidate gets powLimit | upstream |
| testnet4 | `1c0ffff0` | ASERT; delayed candidate gets powLimit | upstream |
| signet | `1c0ffff0` | ASERT; signet challenge still required | wider |
| regtest default | `207fffff` | preserve parent's bits | wider, unused in no-retarget mode |
| regtest `bc3asert` | `2070ffff` | ASERT, no DAA exceptions | wider |

A delayed testnet candidate means its timestamp is **strictly greater than**
its parent's timestamp plus twice `nPowTargetSpacing`. This never overrides F.
After a special delayed block, the next timely block uses the absolute ASERT
schedule directly. Testnet4's pre-F BIP94 epoch-first-target rule is unchanged.
The BIP94 timestamp restriction is independently preserved at legacy boundaries
after F; it does not cause a difficulty retarget. Regtest can enable that
timestamp rule with the existing `test=bip94` option.

Select a public test network in `~/.bitcoinIII/bitcoinIII.conf` using one of
`testnet=1`, `testnet4=1`, or `signet=1`. Their activation constants and ASERT
half-life are not configurable. Their existing networking, signet challenge,
and RPC options remain available. No public-network activation override is
added.

For a local regtest network exercising real ASERT and both algorithm switches:

```ini
regtest=1
[regtest]
test=bc3asert
testactivationheight=sha3@144
testactivationheight=bc3@151
connect=0
dnsseed=0
fixedseeds=0
bind=127.0.0.1
rpcbind=127.0.0.1
rpcallowip=127.0.0.1
```

`bc3asert` starts mineable targets at height one and explicitly disables both
minimum-difficulty and no-retarget exceptions. Its pre-F synthetic epoch
retargets use the existing widened fixture arithmetic. `test=bc3retarget` is an
alias with the same new behavior. For the default no-retarget profile, omit
`test=bc3asert`; `testactivationheight=easymining@1` makes height one mineable
without waiting for the historical delayed-block exception. The genesis block
is unchanged in both profiles. Configuration names have no leading dash;
command-line forms do.

## Validation and recovery

Indexed admission and mining call the same `GetNextWorkRequired` entry point.
The legacy `CalculateNextWorkRequired` helper asserts that its candidate is
before F. Neither old 2016-block nor regtest 144-block boundaries invoke it
after activation. `UpdateTime` only recomputes difficulty for networks allowing
delayed blocks and still respects the fixed reset. The separate miner timestamp
floor remains in force.

Startup verifies every stored header's identity, target range, and proof of
work, then validates exact difficulty against its own linked parent. It checks
side branches and failed-block records too. A known-invalid body with a valid
header remains loadable. A known-invalid header from incompatible software must
be removed by full reindex: simply ignoring its difficulty would be unsafe
because reconsideration clears failure flags without redoing header admission.
The error log identifies the incompatible record and recommends `-reindex`.
`-reindex-chainstate` does not repair an incompatible header index.

Chainwork remains the ordinary sum of proofs derived from accepted targets.
There are no height-based preferences or hash-cost weights.
