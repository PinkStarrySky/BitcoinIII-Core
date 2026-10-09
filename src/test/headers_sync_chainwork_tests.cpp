// Copyright (c) 2022-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <chainparams.h>
#include <consensus/params.h>
#include <headerssync.h>
#include <net_processing.h>
#include <pow.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <util/time.h>
#include <validation.h>

#include <cstddef>
#include <deque>
#include <limits>
#include <vector>

#include <boost/test/unit_test.hpp>

using State = HeadersSyncState::State;

// Standard set of checks common to all scenarios. Macro keeps failure lines at the call-site.
#define CHECK_RESULT(result_expression, hss, exp_state, exp_success, exp_request_more,                   \
                     exp_headers_size, exp_pow_validated_prev, exp_locator_hash)                         \
    do {                                                                                                 \
        const auto result{result_expression};                                                            \
        BOOST_REQUIRE_EQUAL(hss.GetState(), exp_state);                                                  \
        BOOST_CHECK_EQUAL(result.success, exp_success);                                                  \
        BOOST_CHECK_EQUAL(result.request_more, exp_request_more);                                        \
        BOOST_CHECK_EQUAL(result.pow_validated_headers.size(), exp_headers_size);                        \
        const std::optional<uint256> pow_validated_prev_opt{exp_pow_validated_prev};                     \
        if (pow_validated_prev_opt) {                                                                    \
            BOOST_CHECK_EQUAL(result.pow_validated_headers.at(0).hashPrevBlock, pow_validated_prev_opt); \
        } else {                                                                                         \
            BOOST_CHECK_EQUAL(exp_headers_size, 0);                                                      \
        }                                                                                                \
        const std::optional<uint256> locator_hash_opt{exp_locator_hash};                                 \
        if (locator_hash_opt) {                                                                          \
            BOOST_CHECK_EQUAL(hss.NextHeadersRequestLocator().vHave.at(0), locator_hash_opt);            \
        } else {                                                                                         \
            BOOST_CHECK_EQUAL(exp_state, State::FINAL);                                                  \
        }                                                                                                \
    } while (false)

constexpr size_t TARGET_BLOCKS{15'000};
constexpr arith_uint256 CHAIN_WORK{TARGET_BLOCKS * 2};

// Subtract MAX_HEADERS_RESULTS (2000 headers/message) + an arbitrary smaller
// value (123) so our redownload buffer is well below the number of blocks
// required to reach the CHAIN_WORK threshold, to behave similarly to mainnet.
constexpr size_t REDOWNLOAD_BUFFER_SIZE{TARGET_BLOCKS - (MAX_HEADERS_RESULTS + 123)};
constexpr size_t COMMITMENT_PERIOD{600}; // Somewhat close to mainnet.

struct HeadersGeneratorSetup : public RegTestingSetup {
    // These long-chain commitment tests intentionally exercise the legacy
    // constant-target fixture. ASERT has separate branch-sensitive tests below.
    const Consensus::Params consensus{[] {
        auto params = Params().GetConsensus();
        params.BC3Height = std::numeric_limits<int>::max();
        params.SHA3Height = std::numeric_limits<int>::max();
        return params;
    }()};
    // The network genesis has difficulty one. This fixture needs a synthetic
    // starting header with two units of work, just like its generated headers.
    const CBlockHeader start_header{[] {
        CBlockHeader header{Params().GenesisBlock()};
        header.nBits = UintToArith256(Params().GetConsensus().powLimit).GetCompact();
        while (!CheckProofOfWork(header.GetHash(), header.nBits, Params().GetConsensus())) ++header.nNonce;
        return header;
    }()};
    const uint256 start_hash{start_header.GetHash()};
    CBlockIndex chain_start{start_header};

    HeadersGeneratorSetup()
    {
        chain_start.phashBlock = &start_hash;
        chain_start.nChainWork = GetBlockProof(chain_start);
    }

    // Generate headers for two different chains (using differing merkle roots
    // to ensure the headers are different).
    const std::vector<CBlockHeader>& FirstChain()
    {
        // Block header hash target is half of max uint256 (2**256 / 2), expressible
        // roughly as the coefficient 0x7fffff with the exponent 0x20 (32 bytes).
        // This implies around every 2nd hash attempt should succeed, which
        // is why CHAIN_WORK == TARGET_BLOCKS * 2.
        assert(start_header.nBits == 0x207fffff);

        // Subtract 1 since the starting header also contributes work so we reach
        // the CHAIN_WORK target.
        static const auto first_chain{GenerateHeaders(/*count=*/TARGET_BLOCKS - 1, start_header.GetHash(),
                start_header.nVersion, start_header.nTime, /*merkle_root=*/uint256::ZERO, start_header.nBits)};
        return first_chain;
    }
    const std::vector<CBlockHeader>& SecondChain()
    {
        // Subtract 2 to keep total work below the target.
        static const auto second_chain{GenerateHeaders(/*count=*/TARGET_BLOCKS - 2, start_header.GetHash(),
                start_header.nVersion, start_header.nTime, /*merkle_root=*/uint256::ONE, start_header.nBits)};
        return second_chain;
    }

    HeadersSyncState CreateState()
    {
        return {/*id=*/0,
                consensus,
                HeadersSyncParams{
                    .commitment_period = COMMITMENT_PERIOD,
                    .redownload_buffer_size = REDOWNLOAD_BUFFER_SIZE,
                },
                chain_start,
                /*minimum_required_work=*/CHAIN_WORK};
    }

private:
    /** Search for a nonce to meet (regtest) proof of work */
    void FindProofOfWork(CBlockHeader& starting_header);
    /**
     * Generate headers in a chain that build off a given starting hash, using
     * the given nVersion, advancing time by 1 second from the starting
     * prev_time, and with a fixed merkle root hash.
     */
    std::vector<CBlockHeader> GenerateHeaders(size_t count,
            uint256 prev_hash, int32_t nVersion, uint32_t prev_time,
            const uint256& merkle_root, uint32_t nBits);
};

void HeadersGeneratorSetup::FindProofOfWork(CBlockHeader& starting_header)
{
    while (!CheckProofOfWork(starting_header.GetHash(), starting_header.nBits, Params().GetConsensus())) {
        ++starting_header.nNonce;
    }
}

std::vector<CBlockHeader> HeadersGeneratorSetup::GenerateHeaders(
        const size_t count, uint256 prev_hash, const int32_t nVersion,
        uint32_t prev_time, const uint256& merkle_root, const uint32_t nBits)
{
    std::vector<CBlockHeader> headers(count);
    for (auto& next_header : headers) {
        next_header.nVersion = nVersion;
        next_header.hashPrevBlock = prev_hash;
        next_header.hashMerkleRoot = merkle_root;
        next_header.nTime = ++prev_time;
        next_header.nBits = nBits;

        FindProofOfWork(next_header);
        prev_hash = next_header.GetHash();
    }
    return headers;
}

// In this test, we construct two sets of headers from a synthetic start, one with
// sufficient proof of work and one without.
// 1. We deliver the first set of headers and verify that the headers sync state
//    updates to the REDOWNLOAD phase successfully.
//    Then we deliver the second set of headers and verify that they fail
//    processing (presumably due to commitments not matching).
// 2. Verify that repeating with the first set of headers in both phases is
//    successful.
// 3. Repeat the second set of headers in both phases to demonstrate behavior
//    when the chain a peer provides has too little work.
BOOST_FIXTURE_TEST_SUITE(headers_sync_chainwork_tests, HeadersGeneratorSetup)

BOOST_AUTO_TEST_CASE(sneaky_redownload)
{
    const auto& first_chain{FirstChain()};
    const auto& second_chain{SecondChain()};

    // Feed the first chain to HeadersSyncState, by delivering 1 header
    // initially and then the rest.
    HeadersSyncState hss{CreateState()};

    // Just feed one header and check state.
    // Pretend the message is still "full", so we don't abort.
    CHECK_RESULT(hss.ProcessNextHeaders({{first_chain.front()}}, /*full_headers_message=*/true),
        hss, /*exp_state=*/State::PRESYNC,
        /*exp_success=*/true, /*exp_request_more=*/true,
        /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
        /*exp_locator_hash=*/first_chain.front().GetHash());

    // This chain should look valid, and we should have met the proof-of-work
    // requirement during PRESYNC and transitioned to REDOWNLOAD.
    CHECK_RESULT(hss.ProcessNextHeaders(std::span{first_chain}.subspan(1), true),
        hss, /*exp_state=*/State::REDOWNLOAD,
        /*exp_success=*/true, /*exp_request_more=*/true,
        /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
        /*exp_locator_hash=*/start_header.GetHash());

    // Below is the number of commitment bits that must randomly match between
    // the two chains for this test to spuriously fail. 1 / 2^25 =
    // 1 in 33'554'432 (somewhat less due to HeadersSyncState::m_commit_offset).
    static_assert(TARGET_BLOCKS / COMMITMENT_PERIOD == 25);

    // Try to sneakily feed back the second chain during REDOWNLOAD.
    CHECK_RESULT(hss.ProcessNextHeaders(second_chain, true),
        hss, /*exp_state=*/State::FINAL,
        /*exp_success=*/false, // Foiled! We detected mismatching headers.
        /*exp_request_more=*/false,
        /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
        /*exp_locator_hash=*/std::nullopt);
}

BOOST_AUTO_TEST_CASE(happy_path)
{
    const auto& first_chain{FirstChain()};

    // Headers message that moves us to the next state doesn't need to be full.
    for (const bool full_headers_message : {false, true}) {
        // This time we feed the first chain twice.
        HeadersSyncState hss{CreateState()};

        // Sufficient work transitions us from PRESYNC to REDOWNLOAD:
        const auto first_prev_hash{start_header.GetHash()};
        CHECK_RESULT(hss.ProcessNextHeaders(first_chain, full_headers_message),
            hss, /*exp_state=*/State::REDOWNLOAD,
            /*exp_success=*/true, /*exp_request_more=*/true,
            /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
            /*exp_locator_hash=*/first_prev_hash);

        // Process only so that the internal threshold isn't exceeded, meaning
        // validated headers shouldn't be returned yet:
        CHECK_RESULT(hss.ProcessNextHeaders({first_chain.begin(), REDOWNLOAD_BUFFER_SIZE}, true),
            hss, /*exp_state=*/State::REDOWNLOAD,
            /*exp_success=*/true, /*exp_request_more=*/true,
            /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
            /*exp_locator_hash=*/first_chain[REDOWNLOAD_BUFFER_SIZE - 1].GetHash());

        // We start receiving headers for permanent storage before completing:
        CHECK_RESULT(hss.ProcessNextHeaders({{first_chain[REDOWNLOAD_BUFFER_SIZE]}}, true),
            hss, /*exp_state=*/State::REDOWNLOAD,
            /*exp_success=*/true, /*exp_request_more=*/true,
            /*exp_headers_size=*/1, /*exp_pow_validated_prev=*/first_prev_hash,
            /*exp_locator_hash=*/first_chain[REDOWNLOAD_BUFFER_SIZE].GetHash());

        // Feed in remaining headers, meeting the work threshold again and
        // completing the REDOWNLOAD phase:
        CHECK_RESULT(hss.ProcessNextHeaders({first_chain.begin() + REDOWNLOAD_BUFFER_SIZE + 1, first_chain.end()}, full_headers_message),
            hss, /*exp_state=*/State::FINAL,
            /*exp_success=*/true, /*exp_request_more=*/false,
            // All headers except the one already returned above:
            /*exp_headers_size=*/first_chain.size() - 1, /*exp_pow_validated_prev=*/first_chain.front().GetHash(),
            /*exp_locator_hash=*/std::nullopt);
    }
}

BOOST_AUTO_TEST_CASE(too_little_work)
{
    const auto& second_chain{SecondChain()};

    // Verify that just trying to process the second chain would not succeed
    // (too little work).
    HeadersSyncState hss{CreateState()};
    BOOST_REQUIRE_EQUAL(hss.GetState(), State::PRESYNC);

    // Pretend just the first message is "full", so we don't abort.
    CHECK_RESULT(hss.ProcessNextHeaders({{second_chain.front()}}, true),
        hss, /*exp_state=*/State::PRESYNC,
        /*exp_success=*/true, /*exp_request_more=*/true,
        /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
        /*exp_locator_hash=*/second_chain.front().GetHash());

    // Tell the sync logic that the headers message was not full, implying no
    // more headers can be requested. For a low-work-chain, this should cause
    // the sync to end with no headers for acceptance.
    CHECK_RESULT(hss.ProcessNextHeaders(std::span{second_chain}.subspan(1), false),
        hss, /*exp_state=*/State::FINAL,
        // Nevertheless, no validation errors should have been detected with the
        // chain:
        /*exp_success=*/true,
        /*exp_request_more=*/false,
        /*exp_headers_size=*/0, /*exp_pow_validated_prev=*/std::nullopt,
        /*exp_locator_hash=*/std::nullopt);
}

BOOST_AUTO_TEST_SUITE_END()

namespace {
struct ASERTHeaders {
    std::vector<CBlockHeader> headers;
    std::vector<uint256> hashes;
    std::deque<CBlockIndex> index;

    ASERTHeaders(const Consensus::Params& params, int reference_time_offset, int anchor_time_offset,
                 int delayed_height = -1)
    {
        constexpr int COUNT{24};
        headers.reserve(COUNT);
        hashes.reserve(COUNT);
        for (int height{0}; height < COUNT; ++height) {
            CBlockHeader header;
            header.nVersion = Consensus::ApplyPoWVersionBits(4, height, params);
            header.nTime = 1'700'000'000 + height * params.nPowTargetSpacing;
            if (delayed_height >= 0 && height >= delayed_height) header.nTime += params.nPowTargetSpacing * 3;
            if (height == params.BC3Height - 1) header.nTime += reference_time_offset;
            if (height == params.BC3Height) header.nTime += anchor_time_offset;
            if (height) header.hashPrevBlock = hashes.back();
            header.nBits = height ? GetNextWorkRequired(&index.back(), &header, params)
                                 : UintToArith256(params.powLimit).GetCompact();
            while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) ++header.nNonce;
            headers.push_back(header);
            hashes.push_back(header.GetHash());
            index.emplace_back(header);
            index.back().phashBlock = &hashes.back();
            index.back().nHeight = height;
            if (height) index.back().pprev = &index[height - 1];
            index.back().nChainWork = (height ? index[height - 1].nChainWork : arith_uint256{}) + GetBlockProof(header);
            index.back().BuildSkip();
        }
    }
};

class ASERTSyncState : public HeadersSyncState {
public:
    ASERTSyncState(const Consensus::Params& params, const CBlockIndex& start, const arith_uint256& work,
                   bool check_commitments = true)
        : HeadersSyncState(0, params, HeadersSyncParams{.commitment_period = check_commitments ? 1U : 1000U,
                                                       .redownload_buffer_size = 4}, start, work)
    {
        // A separate test deliberately changes branches on redownload while
        // still supplying sufficient actual work. No commitment may mask an
        // accidental reuse of the presync branch's ASERT reference timestamp.
        if (!check_commitments) const_cast<size_t&>(m_commit_offset) = 999;
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE(headers_sync_asert_tests, RegTestingSetup)

BOOST_AUTO_TEST_CASE(branch_context_and_split_messages)
{
    auto params = Params().GetConsensus();
    params.BC3Height = 5;
    params.nBitsBC3Height = 0x2070ffff;
    params.fPowNoRetargeting = false;
    params.fPowAllowMinDifficultyBlocks = false;
    params.fASERTUseWideArithmetic = true;
    const ASERTHeaders first{params, 0, 0};
    const ASERTHeaders other_reference{params, 86'400, 0};
    const ASERTHeaders other_anchor{params, 0, 60'000};
    BOOST_CHECK_EQUAL(first.hashes[4], other_anchor.hashes[4]);
    BOOST_CHECK(first.hashes[5] != other_anchor.hashes[5]);
    BOOST_CHECK(first.hashes[4] != other_reference.hashes[4]);
    BOOST_CHECK(first.headers[6].nBits != other_reference.headers[6].nBits);
    BOOST_CHECK(first.headers[6].nBits != other_anchor.headers[6].nBits);

    // Start before F-1, at F-1, at F, and after F. Every message consists of
    // one header, so activation and both sides of the anchor are split. The
    // three branch contexts are advanced interleaved in each phase.
    for (int start_height : {2, 4, 5, 8}) {
        ASERTSyncState a{params, first.index[start_height], first.index.back().nChainWork};
        ASERTSyncState b{params, other_reference.index[start_height], other_reference.index.back().nChainWork};
        ASERTSyncState c{params, other_anchor.index[start_height], other_anchor.index.back().nChainWork};
        for (int phase{0}; phase < 2; ++phase) {
            size_t released_a{0}, released_b{0}, released_c{0};
            for (size_t h = start_height + 1; h < first.headers.size(); ++h) {
                const auto ra = a.ProcessNextHeaders({&first.headers[h], 1}, true);
                const auto rb = b.ProcessNextHeaders({&other_reference.headers[h], 1}, true);
                const auto rc = c.ProcessNextHeaders({&other_anchor.headers[h], 1}, true);
                BOOST_REQUIRE(ra.success && rb.success && rc.success);
                released_a += ra.pow_validated_headers.size();
                released_b += rb.pow_validated_headers.size();
                released_c += rc.pow_validated_headers.size();
            }
            BOOST_CHECK(a.GetState() == (phase ? State::FINAL : State::REDOWNLOAD));
            BOOST_CHECK(b.GetState() == a.GetState());
            BOOST_CHECK(c.GetState() == a.GetState());
            BOOST_CHECK_EQUAL(released_a, phase ? first.headers.size() - start_height - 1 : 0);
            BOOST_CHECK_EQUAL(released_b, released_a);
            BOOST_CHECK_EQUAL(released_c, released_a);
        }
    }

    // A redownload must rebuild F-1 from the headers it actually receives,
    // even if the presync stage already learned another branch's F-1.
    ASERTSyncState changed{params, first.index[2], first.index.back().nChainWork, false};
    BOOST_REQUIRE(changed.ProcessNextHeaders(std::span{first.headers}.subspan(3), true).success);
    BOOST_REQUIRE(changed.GetState() == State::REDOWNLOAD);
    BOOST_REQUIRE(changed.ProcessNextHeaders(std::span{other_reference.headers}.subspan(3), true).success);
    BOOST_CHECK(changed.GetState() == State::FINAL);
}

BOOST_AUTO_TEST_CASE(wrong_bits_with_valid_proof)
{
    auto params = Params().GetConsensus();
    params.BC3Height = 5;
    params.nBitsBC3Height = 0x2070ffff;
    params.fPowNoRetargeting = false;
    params.fPowAllowMinDifficultyBlocks = false;
    params.fASERTUseWideArithmetic = true;
    const ASERTHeaders chain{params, 86'400, 0};
    // Wrong activation target and wrong post-activation target both have
    // genuine BC3Hash PoW meeting the target they claim.
    for (size_t bad_height : {5U, 6U, 9U}) {
        CBlockHeader bad{chain.headers[bad_height]};
        bad.nBits = UintToArith256(params.powLimit).GetCompact();
        BOOST_REQUIRE(bad.nBits != chain.headers[bad_height].nBits);
        while (!CheckProofOfWork(bad.GetHash(), bad.nBits, params)) ++bad.nNonce;
        BOOST_REQUIRE(CheckProofOfWork(bad.GetHash(), bad.nBits, params));
        for (bool redownload : {false, true}) {
            ASERTSyncState state{params, chain.index[2], chain.index.back().nChainWork};
            if (redownload) {
                BOOST_REQUIRE(state.ProcessNextHeaders(std::span{chain.headers}.subspan(3), true).success);
                BOOST_REQUIRE(state.GetState() == State::REDOWNLOAD);
            }
            BOOST_REQUIRE(state.ProcessNextHeaders(std::span{chain.headers}.subspan(3, bad_height - 3), true).success);
            const auto result = state.ProcessNextHeaders({&bad, 1}, true);
            BOOST_CHECK(!result.success);
            BOOST_CHECK(result.pow_validated_headers.empty());
            BOOST_CHECK(state.GetState() == State::FINAL);
        }
    }
}

BOOST_AUTO_TEST_CASE(network_exceptions_match_indexed_validation)
{
    for (bool no_retarget : {false, true}) {
        for (bool min_difficulty : {false, true}) {
            auto params = Params().GetConsensus();
            params.BC3Height = 5;
            params.nBitsBC3Height = 0x201fffff;
            params.fPowNoRetargeting = no_retarget;
            params.fPowAllowMinDifficultyBlocks = min_difficulty;
            params.fASERTUseWideArithmetic = true;
            // Delayed F still has the exact reset. Delayed F+1 may use the
            // network exception; no-retarget mode takes priority over it.
            const ASERTHeaders chain{params, 0, 0, 5};
            BOOST_CHECK_EQUAL(chain.headers[5].nBits, params.nBitsBC3Height);
            const ASERTHeaders delayed_next{params, 0, 0, 6};
            if (no_retarget) {
                BOOST_CHECK_EQUAL(delayed_next.headers[6].nBits, params.nBitsBC3Height);
            } else if (min_difficulty) {
                BOOST_CHECK_EQUAL(delayed_next.headers[6].nBits, UintToArith256(params.powLimit).GetCompact());
                BOOST_CHECK(delayed_next.headers[7].nBits != delayed_next.headers[6].nBits);
            }
            for (const auto* branch : {&chain, &delayed_next}) {
                ASERTSyncState state{params, branch->index[2], branch->index.back().nChainWork};
                for (int phase{0}; phase < 2; ++phase) {
                    const auto result = state.ProcessNextHeaders(std::span{branch->headers}.subspan(3), true);
                    BOOST_REQUIRE(result.success);
                    BOOST_CHECK(state.GetState() == (phase ? State::FINAL : State::REDOWNLOAD));
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(wrong_hash_selector_does_not_contribute_work)
{
    auto params = Params().GetConsensus();
    params.BC3Height = 5;
    params.nBitsBC3Height = 0x2070ffff;
    const ASERTHeaders chain{params, 0, 0};
    CBlockHeader bad{chain.headers[5]};
    bad.nVersion &= ~static_cast<int32_t>(BC3_VBIT);
    while (!CheckProofOfWork(bad.GetHash(), bad.nBits, params)) ++bad.nNonce;
    for (bool redownload : {false, true}) {
        ASERTSyncState state{params, chain.index[4], chain.index.back().nChainWork};
        if (redownload) BOOST_REQUIRE(state.ProcessNextHeaders(std::span{chain.headers}.subspan(5), true).success);
        BOOST_CHECK(!state.ProcessNextHeaders({&bad, 1}, true).success);
        BOOST_CHECK(state.GetState() == State::FINAL);
    }
}

BOOST_AUTO_TEST_CASE(asert_commitment_memory_cap)
{
    auto params = Params().GetConsensus();
    params.BC3Height = 5;
    params.nBitsBC3Height = 0x2070ffff;
    params.fPowNoRetargeting = false;
    params.fPowAllowMinDifficultyBlocks = false;
    const ASERTHeaders chain{params, 0, 0};
    // The MTP-derived limit is six headers per permitted second. Give this
    // adversarial sync only one second of capacity and require unattainable
    // work, so it must stop storing commitments on its seventh header. These
    // headers have correct ASERT and actual PoW; their timestamps deliberately
    // cannot all fit into the allowed interval at this artificial mock time.
    SetMockTime(chain.index[2].GetMedianTimePast() - MAX_FUTURE_BLOCK_TIME + 1);
    ASERTSyncState state{params, chain.index[2], chain.index.back().nChainWork + 1};
    for (size_t height{3}; height < 9; ++height) {
        const auto result = state.ProcessNextHeaders({&chain.headers[height], 1}, true);
        BOOST_REQUIRE(result.success);
        BOOST_CHECK(result.pow_validated_headers.empty());
        BOOST_CHECK(state.GetState() == State::PRESYNC);
    }
    const auto work = state.GetPresyncWork();
    const auto result = state.ProcessNextHeaders({&chain.headers[9], 1}, true);
    BOOST_CHECK(!result.success);
    BOOST_CHECK(result.pow_validated_headers.empty());
    BOOST_CHECK(state.GetState() == State::FINAL);
    BOOST_CHECK(state.GetPresyncWork() == work);
}

BOOST_AUTO_TEST_SUITE_END()
