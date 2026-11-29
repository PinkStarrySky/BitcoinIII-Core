# ASERT header synchronization and resource analysis

`HeadersSyncState` retains the fixed-size branch data ASERT needs: the last
header's height, timestamp and target, and the timestamp of F-1. A sync beginning
at or after F-1 obtains the reference from `chain_start.GetAncestor(F-1)`.
Otherwise it records F-1 when that header arrives. Redownload reconstructs its
own reference from its own headers; it does not reuse the presync reference.
This matters if the peer changes branches between the two downloads. No block
index format, database field, global anchor cache or active-tip lookup is added.

Both phases check the required PoW version selector and exact `nBits` from F
onward, using the same `GetNextASERTWorkRequired` function as indexed validation.
That function implements the fixed reset at F, the no-retarget mode, and the
explicit post-F minimum-difficulty exception. Before F the historical bounded
difficulty-transition check remains. The sync state still assumes its caller
already checked actual PoW and continuity; it does not claim to perform all
contextual timestamp, deployment or block checks. Released headers pass ordinary
indexed validation before acceptance. Chainwork remains `GetBlockProof` on the
actual accepted targets, without height comparisons or hash-cost multipliers.

The pending-header scheduler, known-parent `CheckHeaderBeforeHash` rejection,
per-peer batch limit and eight-expensive-hash scheduling quantum are unchanged.
For a parent already in the index, wrong ASERT targets are rejected before
BC3Hash. For unindexed presync parents, exact ASERT checks run after the bounded
PoW batch. Thus a peer may waste a batch of bounded scheduled hash work before
rejection; this is not an assertion that every invalid header is rejected
without hashing. Cache and memo entries remain locally calculated digests,
never cached consensus decisions.

## Why the previous quantitative argument is insufficient

The earlier model assigned each attack the bandwidth cost of sending the
historical 56,950-header minimum-chainwork chain. ASERT does not preserve legacy
epoch transition bounds, and an arbitrary starting point can also change the
number of headers required. That historical height is not a defensible universal
minimum attack length. Consequently the prior `500 / 15,218` parameter pair's
old numerical claim is not carried forward.

For a changed redownload header to be released while its replacement branch is
still below the work threshold, at least `floor(B / P)` one-bit commitments on
its descendants must match, where B is the lookahead buffer and P the commitment
period. Absent a block-hash collision, changing an ancestor changes all descendant
hashes. The following bound
grants the attacker knowledge of the commitment alignment, ignores all PoW cost,
and allows an independent forgery attempt for every header delivered:

```text
headers_per_second = 6,000,000,000 / (81 * 8)
forged_headers_per_second <= headers_per_second * 2^(-floor(B / P))
allowed_extra_headers_per_second = 0.2 / 600
```

The 600 here is the configured 600-second network spacing used by the resource
model, not a constant embedded in consensus ASERT arithmetic. The model assumes
unpredictable salted commitments and fresh sync state after failure, as in the
upstream protocol. It bounds expected permanent storage caused by low-work
forgeries, not storage on branches that supply enough actual work. It also does
not bound transaction memory, total process RSS or CPU usage.

All public networks use period 250. Regtest uses period 125. Buffer lengths are
unchanged, retaining the previous digest-memo ceiling:

| Network | Period | Buffer | Minimum commitment bits | Forged headers/second bound |
|---|---:|---:|---:|---:|
| Main | 250 | 15,218 | 60 | 8.032e-12 |
| Testnet3 | 250 | 14,460 | 57 | 6.425e-11 |
| Testnet4 | 250 | 16,092 | 64 | 5.020e-13 |
| Signet | 250 | 15,724 | 62 | 2.008e-12 |
| Regtest | 125 | 7,017 | 56 | 1.285e-10 |

The largest bound is below the allowed growth rate by over 2.5 million times.
The old mainnet pair exceeds this new conservative budget by 25.87 times. This
does not demonstrate a practical attack against the old pair; it demonstrates
that the old pair does not satisfy the stronger argument used here.

`python3 test/util/check_bc3_presync.py --simulate` reads every network's actual
parameters and memo ceiling, evaluates this bound, and additionally runs the
upstream batch/alignment simulation with a one-header attack-input budget. In
the 2026-10-08 run, mainnet's simulated expected accepted headers per attack was
`6.763818637803534e-17`, versus the single-header budget `3.6e-11`; every network
passed both checks. No measured BC3Hash throughput is used to discount attacks.

## Temporary memory and scheduling limits

ASERT adds only fixed-size context, not retained ancestors. Commitment memory is
still capped by the existing MTP-based maximum chain length: six headers per
second between the starting median time and the current time plus the permitted
future allowance. Exact ASERT validation may rule out additional sequences, but
the resource bound does not depend on that improvement. A sync exceeding the
commitment cap terminates. The cap is fixed when the sync begins; a chain growing
beyond it can be retried in a new sync.

The reproducible script deliberately retains Bitcoin's older 2009-01-03 genesis
date when calculating a common 2028-10-10 memory horizon. This overestimates the
BC3 genesis-to-horizon interval. At period 250 this is 1,871,424 payload bytes of
commitments; at period 125 it is 3,742,848. `bitdeque` adds allocation granularity
and container overhead. In production the actual starting branch's MTP is used,
and this is a time-dependent bound, not a fixed lifetime byte limit.

Other independently bounded components are:

* One pending wire batch of at most 2,000 80-byte headers and its 112-byte
  serialized-header/digest memo entries: 384,000 payload bytes together.
* A redownload deque of at most `B + 2,000` 48-byte compressed headers, at most
  868,416 payload bytes for testnet4.
* Each retained or released digest memo has an allocation ceiling of 18,092
  entries, or 2,026,304 entry bytes. During release both memos can coexist.
* Returned full-header vectors, vector reallocation peaks, deque overhead and
  allocator metadata add memory. These component counts are not an RSS promise.
  The shared digest cache and immutable hashing tables are additional global
  allocations with their existing configured budgets.

Each peer can retain one pending batch. The message loop yields after eight
BC3 evaluations or waits for in-flight evaluations; memo/cache hits are cheap
and do not consume that quantum. This quantum applies to the pending-header
loop; completing a batch can require a constant number of additional last-header
bookkeeping evaluations when caching is disabled. The P2P regression allows at
most two additional evaluations per complete batch. Many peers can still
collectively consume CPU.
The schedule limits an individual peer's turn and preserves opportunities for
other peers, subject to operating-system scheduling and the connection limits;
it is not a global CPU quota or a proof of immunity against every network DoS.

## Regression coverage

`headers_sync_asert_tests` mines genuine BC3Hash headers and checks presync and
redownload against indexed `GetNextWorkRequired`. It interleaves branches that
share F-1 but have different F headers and branches with different F-1 timestamps;
starts before F-1, at F-1, at F and after F; splits every header into a separate
state-machine call; rebuilds the reference after a branch change on redownload;
and rejects wrong fixed/ASERT targets with otherwise valid claimed PoW. These
tests also cover all no-retarget/minimum-difficulty flag combinations, reject
the wrong hash selector despite valid claimed PoW, and exhaust a deliberately
small MTP-derived commitment cap without releasing or crediting the excess
header. These
small-batch unit tests explicitly mark messages as full to exercise state-machine
boundaries. Actual P2P framing, reconnection, fairness, memory, and restart results
are recorded separately in the release handoff.
