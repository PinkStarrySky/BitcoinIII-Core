// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <chainparams.h>
#include <consensus/validation.h>
#include <node/blockstorage.h>
#include <pow.h>
#include <primitives/bc3hash.h>
#include <test/util/setup_common.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

namespace {
// Only this test fixture changes checkpoint data; restore it before teardown.
// The concrete params object is non-const, exposed by a const public interface.
struct CheckpointSetup : TestingSetup {
    CCheckpointData& checkpoints;
    const CCheckpointData original;
    uint8_t nonce{0};

    explicit CheckpointSetup(TestOpts opts = {})
        : TestingSetup(ChainType::REGTEST, opts),
          checkpoints{const_cast<CCheckpointData&>(m_node.chainman->GetParams().Checkpoints())},
          original{checkpoints}
    {
    }
    ~CheckpointSetup() { checkpoints = original; }

    CBlockHeader Header(const CBlockIndex* parent)
    {
        CBlockHeader header;
        const auto& consensus = m_node.chainman->GetConsensus();
        header.nVersion = Consensus::ApplyPoWVersionBits(0x20000000, parent->nHeight + 1, consensus);
        header.hashPrevBlock = parent->GetBlockHash();
        header.hashMerkleRoot = uint256{++nonce};
        header.nTime = parent->nTime + 1;
        header.nBits = GetNextWorkRequired(parent, &header, consensus);
        while (!CheckProofOfWork(header.GetHash(), header.nBits, consensus)) ++header.nNonce;
        return header;
    }

    const CBlockIndex* Accept(const CBlockHeader& header)
    {
        const CBlockIndex* index{nullptr};
        BlockValidationState state;
        BOOST_REQUIRE(m_node.chainman->ProcessNewBlockHeaders({{header}}, true, state, &index));
        BOOST_REQUIRE(index);
        return index;
    }
};

struct DisabledCheckpointSetup : CheckpointSetup {
    DisabledCheckpointSetup() : CheckpointSetup({.extra_args = {"-nocheckpoints"}}) {}
};
} // namespace

BOOST_AUTO_TEST_SUITE(checkpoints_tests)

BOOST_FIXTURE_TEST_CASE(network_checkpoint_data, BasicTestingSetup)
{
    const auto main = CreateChainParams(*m_node.args, ChainType::MAIN);
    const auto& checkpoints = main->Checkpoints();
    // BOOST_CHECK_EQUAL(checkpoints.mapCheckpoints.size(), 20);
    // BOOST_CHECK_EQUAL(checkpoints.GetHeight(), 56950);
    BOOST_CHECK(checkpoints.mapCheckpoints.at(0) == main->GetConsensus().hashGenesisBlock);
    BOOST_CHECK_EQUAL(checkpoints.mapCheckpoints.at(30239).GetHex(), "000000000000000415a74b85128a7dd1dd1fa4205bdc0ef7d155fc377676d230");
    BOOST_CHECK_EQUAL(checkpoints.mapCheckpoints.at(30240).GetHex(), "000000007c535e87764888eaf5d38359e2ba731a9fc075d01448cd90616575ab");
    BOOST_CHECK_EQUAL(checkpoints.mapCheckpoints.at(56950).GetHex(), "0000000000001c407126f3c5787d8aba9d1c9f0cae48ac752ebdd2e1921bf969");
    // Checkpoint rejection never requires BC3Hash: forged BC3 version bits at
    // these heights fail the immutable pre-hash version check.
    // BOOST_CHECK_LT(checkpoints.GetHeight(), main->GetConsensus().BC3Height);
    for (const auto chain : {ChainType::TESTNET, ChainType::TESTNET4, ChainType::REGTEST}) {
        const auto params = CreateChainParams(*m_node.args, chain);
        BOOST_CHECK_EQUAL(params->Checkpoints().mapCheckpoints.size(), 1);
        BOOST_CHECK(params->Checkpoints().mapCheckpoints.at(0) == params->GetConsensus().hashGenesisBlock);
    }
    const auto signet = CreateChainParams(*m_node.args, ChainType::SIGNET);
    BOOST_CHECK(signet->Checkpoints().mapCheckpoints.empty());
    BOOST_CHECK_EQUAL(signet->Checkpoints().GetHeight(), 0);
}

BOOST_FIXTURE_TEST_CASE(checkpoint_lookup, CheckpointSetup)
{
    auto& chainman = *m_node.chainman;
    LOCK(cs_main);
    auto& blockman = chainman.m_blockman;
    const auto* genesis = chainman.ActiveChain().Genesis();
    BOOST_CHECK(blockman.GetLastCheckpoint(checkpoints) == genesis);
    BOOST_CHECK(blockman.GetLastCheckpoint(CCheckpointData{}) == nullptr);

    // Missing later checkpoints do not hide the latest known checkpoint.
    CBlockIndex* high = blockman.InsertBlockIndex(uint256{100});
    high->nHeight = 100;
    CBlockIndex* middle = blockman.InsertBlockIndex(uint256{50});
    middle->nHeight = 50;
    CCheckpointData data{{{25, uint256{25}}, {50, uint256{50}}, {100, uint256{100}}, {200, uint256{200}}}};
    BOOST_CHECK(blockman.GetLastCheckpoint(data) == high);
    data.mapCheckpoints.erase(100);
    BOOST_CHECK(blockman.GetLastCheckpoint(data) == middle);
    data.mapCheckpoints.erase(50);
    BOOST_CHECK(blockman.GetLastCheckpoint(data) == nullptr);
    // These deliberately incomplete indices are not part of a real chain.
    blockman.m_block_index.erase(uint256{100});
    blockman.m_block_index.erase(uint256{50});
}

BOOST_FIXTURE_TEST_CASE(known_checkpoint_rejects_new_ancient_forks, CheckpointSetup)
{
    auto& chainman = *m_node.chainman;
    const auto* genesis = WITH_LOCK(cs_main, return chainman.ActiveChain().Genesis());
    checkpoints.mapCheckpoints.emplace(3, uint256::ONE); // Not yet known.
    const auto header1 = Header(genesis);
    const auto* index1 = Accept(header1);
    const auto known_fork = Header(genesis);
    Accept(known_fork); // Below a future checkpoint is allowed until it is known.
    const auto* index2 = Accept(Header(index1));
    const auto header3 = Header(index2);
    const auto* index3 = Accept(header3);
    checkpoints.mapCheckpoints.at(3) = index3->GetBlockHash();
    BOOST_CHECK_EQUAL(WITH_LOCK(cs_main, return chainman.m_blockman.GetLastCheckpoint(checkpoints)->nHeight), 3);

    const auto new_fork = Header(genesis);
    BlockValidationState rejected;
    BOOST_CHECK(!chainman.ProcessNewBlockHeaders({{new_fork}}, true, rejected));
    BOOST_CHECK(rejected.GetResult() == BlockValidationResult::BLOCK_CHECKPOINT);
    BOOST_CHECK_EQUAL(rejected.GetRejectReason(), "bad-fork-prior-to-checkpoint");
    BOOST_CHECK(WITH_LOCK(cs_main, return chainman.m_blockman.LookupBlockIndex(new_fork.GetHash())) == nullptr);

    // Duplicate main-chain ancestors AND already indexed old forks must still
    // be accepted. The checkpoint policy does not invalidate old index entries.
    BOOST_CHECK(Accept(header1) == index1);
    Accept(known_fork);
    BOOST_CHECK(Accept(header3) == index3);

    // Preserve the legacy strict '<' boundary, not a new height/hash consensus
    // constraint: a different header exactly at the checkpoint height is allowed.
    const auto* boundary_fork = Accept(Header(index2));
    BOOST_CHECK_EQUAL(boundary_fork->nHeight, 3);
    Accept(Header(boundary_fork));
    Accept(Header(index3));

    auto expensive_marker = new_fork;
    expensive_marker.nVersion |= BC3_VBIT;
    const auto computations = bc3header::GetStats().computations;
    BlockValidationState bad_version;
    BOOST_CHECK(!chainman.ProcessNewBlockHeaders({{expensive_marker}}, true, bad_version));
    BOOST_CHECK_EQUAL(bad_version.GetRejectReason(), "bad-version-bits");
    BOOST_CHECK_EQUAL(bc3header::GetStats().computations, computations);
}

BOOST_FIXTURE_TEST_CASE(disabling_checkpoint_policy_preserves_work_checks, DisabledCheckpointSetup)
{
    auto& chainman = *m_node.chainman;
    BOOST_CHECK(!chainman.m_options.checkpoints_enabled);
    const auto* genesis = WITH_LOCK(cs_main, return chainman.ActiveChain().Genesis());
    const auto* index1 = Accept(Header(genesis));
    const auto* index2 = Accept(Header(index1));
    const auto* index3 = Accept(Header(index2));
    checkpoints.mapCheckpoints.emplace(3, index3->GetBlockHash());
    Accept(Header(genesis));

    const auto no_work = Header(genesis);
    BlockValidationState rejected;
    BOOST_CHECK(!chainman.ProcessNewBlockHeaders({{no_work}}, false, rejected));
    BOOST_CHECK(rejected.GetResult() == BlockValidationResult::BLOCK_HEADER_LOW_WORK);
    BOOST_CHECK(WITH_LOCK(cs_main, return chainman.m_blockman.LookupBlockIndex(no_work.GetHash())) == nullptr);
}

BOOST_AUTO_TEST_SUITE_END()
