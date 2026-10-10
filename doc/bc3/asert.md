# BC3 aserti9-2d consensus

Mainnet activates BC3Hash and ASERT at height 64,400. The activation header must
use exactly `0x1c0ffff0`, independent of its parent's difficulty, timestamp,
legacy epoch position, or any delayed-block exception. The mainnet proof-of-work
limit remains unchanged. See [the fork specification](../bc3-fork.md) for hash
selection and the full network table.

## Arithmetic provenance

The original candidate used Bitcoin Cash Node v29.2.0's aserti3-2d, from commit
`07576013c91ff4a3a74acd85f189c69121cdad1b`. This candidate replaces that cubic/Q16
approximation with the supplied degree-9/Q31 aserti9-2d specification. The
absolute schedule, two-day half-life, activation anchor and network exceptions
are unchanged. Fractional targets generally differ from the cubic, so all nodes
must use this arithmetic for the upcoming fork.

The inherited BCHN tests retain their MIT attribution in the source headers.
See the repository's [COPYING](../../COPYING).

## Reference and arithmetic

For a candidate after F, let `p` be its parent on the candidate's own branch.
The reference target is the decoded fixed activation target, the height
difference is `p.height - F`, and the elapsed time is
`p.time - p.GetAncestor(F-1).time`. With `s = nPowTargetSpacing`, the exponential
argument is `(elapsed - s * (height_difference + 1)) / 172800`.
F itself is the anchor, so the first adjustment at F+1 includes the F-1 to F
interval. The candidate timestamp does not affect mainnet difficulty.

Set `S = 2^31`, `delta = elapsed - s * (height_difference + 1)`, and
`exponent = trunc(delta * S / half_life)`, with truncation toward zero even for
negative deltas. Decompose it as `whole = floor(exponent / S)` and
`fraction = exponent - whole * S`, so `0 <= fraction < S`.

The polynomial's Q31 integer coefficients, in ascending degree, are:

```text
2147483648, 1488522236, 515882495, 119194168, 20654757,
2863430, 330624, 32990, 2640, 308
```

Starting with the last coefficient, evaluate by Horner's rule:
`p = coefficient + floor((p * fraction + 2^30) / 2^31)` at every step.
Each multiplication rounds to nearest, ties upward. The adjusted coefficient
32990 makes the coefficient sum exactly `2*S`, preserving the polynomial's
`f(1) = 2` boundary. At fraction zero the factor is `S`; at `S-1` it is `2*S-1`.
The final target is `floor(reference_target * p * 2^(whole-31))`, clamped to
`[1, powLimit]` before compact encoding. These exact coefficients, exponent
precision and rounding steps are consensus rules; floating-point substitution
or rounding only once at the end changes the result.

Mainnet, testnet3 and testnet4 use `CalculateASERT`, which uses only primitive
integer types and `arith_uint256`. Its required `powLimit < 2^224` headroom
ensures the target times the less-than-2^32 Q31 factor fits in 256 bits. It does
not call the Boost arithmetic backend. Signet and regtest select
`CalculateASERTWide`, whose 512-bit intermediate preserves the up-to-288-bit
product for every nonzero 256-bit `powLimit`. Both backends check left shifts
against the limit before shifting, and share the same primitive exponent and
polynomial calculations. Their results are identical throughout the narrow
backend's supported range; this backend split changes no consensus targets.
Exponent quotient/remainder decomposition avoids signed scaling overflow, and
binary long division handles unusually large positive half-lives without a
native 128-bit integer dependency. There is no new platform requirement.

Invalid internal caller parameters abort before dangerous arithmetic: the
reference must be positive and no greater than the limit; spacing and half-life
must be positive; height difference must be nonnegative and less than
`INT64_MAX`; the scheduled interval and signed time error must fit `int64_t`.
The narrow backend also rejects `powLimit >= 2^224`, even for exponents that
would saturate, so unsupported limits cannot silently overflow.
Extreme valid time errors saturate to the minimum target or limit. Header
validation supplies bounded timestamps/heights and validated consensus
parameters; malformed peer targets are rejected by the existing admission rules.

References are derived from branch ancestry, with no global anchor cache, disk
index field, or database migration. Two branches sharing F-1 may have different
F timestamps. Branches diverging earlier may have different F-1 timestamps.
Both differences matter even though F has the same target. Headersync retains
separate compact contexts for presync and redownload, rebuilding each from its
indexed start and the headers in that phase.

## Network exceptions and configuration

| Network | Fixed target at F | After F | Arithmetic |
|---|---|---|---|
| main | `1c0ffff0` | ASERT | Q31, arith_uint256 |
| testnet3 | `1c0ffff0` | ASERT; delayed candidate gets powLimit | Q31, arith_uint256 |
| testnet4 | `1c0ffff0` | ASERT; delayed candidate gets powLimit | Q31, arith_uint256 |
| signet | `1c0ffff0` | ASERT; signet challenge still required | Q31, widened |
| regtest default | `207fffff` | preserve parent's bits | unused in no-retarget mode |
| regtest `bc3asert` | `2070ffff` | ASERT, no DAA exceptions | Q31, widened |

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
