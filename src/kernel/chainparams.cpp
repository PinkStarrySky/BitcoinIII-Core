// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <kernel/chainparams.h>

#include <arith_uint256.h>
#include <chainparamsseeds.h>
#include <consensus/amount.h>
#include <consensus/merkle.h>
#include <consensus/params.h>
#include <crypto/hex_base.h>
#include <hash.h>
#include <kernel/messagestartchars.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <uint256.h>
#include <util/chaintype.h>
#include <util/log.h>
#include <util/strencodings.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <utility>

using namespace util::hex_literals;

static CBlock CreateGenesisBlock(const char* pszTimestamp, const CScript& genesisOutputScript, uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{
    CMutableTransaction txNew;
    txNew.version = 1;
    txNew.vin.resize(1);
    txNew.vout.resize(1);
    txNew.vin[0].scriptSig = CScript() << 486604799 << CScriptNum(4) << std::vector<unsigned char>((const unsigned char*)pszTimestamp, (const unsigned char*)pszTimestamp + strlen(pszTimestamp));
    txNew.vout[0].nValue = genesisReward;
    txNew.vout[0].scriptPubKey = genesisOutputScript;

    CBlock genesis;
    genesis.nTime    = nTime;
    genesis.nBits    = nBits;
    genesis.nNonce   = nNonce;
    genesis.nVersion = nVersion;
    genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
    genesis.hashPrevBlock.SetNull();
    genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
    return genesis;
}

/** Build the genesis block. Its generation output is not spendable. */
static CBlock CreateGenesisBlock(uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{
    const char* pszTimestamp = "IMF 15/Apr/2026 Fiscal Policy Under Pressure: High Debt, Rising Risks";
    const CScript genesisOutputScript = CScript() << "04678afdb0fe5548271967f1a67130b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38c4f35504e51ec112de5c384df7ba0b8d578a4c702b6bf11d5f"_hex << OP_CHECKSIG;
    return CreateGenesisBlock(pszTimestamp, genesisOutputScript, nTime, nNonce, nBits, nVersion, genesisReward);
}

/**
 * Main network on which people trade goods and services.
 */
class CMainParams : public CChainParams {
public:
    CMainParams() {
        m_chain_type = ChainType::MAIN;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.BIP34Height = 250;
        consensus.BIP34Hash = uint256{"0000000000009aaeefa1cf580a717eb5b87a2f03bb93692f639cf72eb1e888ee"};
        consensus.BIP65Height = 260;
        consensus.BIP66Height = 270;
        consensus.CSVHeight = 280;
        consensus.SegwitHeight = 290;
        consensus.SHA3Height = 30'240;          // SHA3-256t PoW Fork Height (15 epochs)
        consensus.BC3Height = 64'360;           // BC3Hash and ASERT activate together
        consensus.nBitsSHA3Height = 0x1d00ffff; // nBits at SHA3-256t fork height (diff=1)
        consensus.nBitsBC3Height  = 0x1c0ffff0; // nBits at BC3Hash+ASERT fork height (diff=16)
        consensus.MinBIP9WarningHeight = 2306;  // segwit activation height + miner confirmation window
        consensus.powLimit = uint256{"00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff"};
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;

        assert(consensus.SHA3Height % consensus.DifficultyAdjustmentInterval() == 0); // SHA3-256t fork height MUST be a multiple of the DA interval

        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.enforce_BIP94 = false;
        consensus.fPowNoRetargeting = false;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].threshold = 1815;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].period = 2016;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = 1777300000;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = 1777300000 + 31536000;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 2016;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].threshold = 1815; // 90%
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].period = 2016;

        consensus.nMinimumChainWork = uint256{"0000000000000000000000000000000000000000000000a844a211189400f35f"};  // Chainwork at block 64390
        consensus.defaultAssumeValid = uint256{"000000000dbb2ffe8ccc3561b7db675dbdfe663a66a4a3b7a1bba74a7cc70662"}; // Block 64390

        pchMessageStart[0] = 0x8a;
        pchMessageStart[1] = 0x34;
        pchMessageStart[2] = 0x58;
        pchMessageStart[3] = 0x76;
        nDefaultPort = 38338;
        nPruneAfterHeight = 200000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        genesis = CreateGenesisBlock(1777245555, 2442659435, 0x1d00ffff, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetSHA256dHash();
        assert(consensus.hashGenesisBlock == uint256{"000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6"});
        assert(genesis.hashMerkleRoot == uint256{"8e1df52fddd25c460304ff8ea7bcb570850bf0b0c027eecf8ebf8ab17d3e93b1"});

        // Note that of those which support the service bits prefix, most only support a subset of
        // possible options.
        // This is fine at runtime as we'll fall back to using them as an addrfetch if they don't support the
        // service bits we want, but we should get them updated to support all service bits wanted by any
        // release ASAP to avoid it where possible.
        vSeeds.emplace_back("seed.bc3.network.");
        vSeeds.emplace_back("seed.bc3pool.org.");

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,0);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,5);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,128);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x88, 0xB2, 0x1E};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x88, 0xAD, 0xE4};

        bech32_hrp = "bc";

        vFixedSeeds = std::vector<uint8_t>(std::begin(chainparams_seed_main), std::end(chainparams_seed_main));

        fDefaultConsistencyChecks = false;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                {     0, uint256{"000000000c226a41e70717f6d4fbdcb6bfb4fdc40831ccc87fa9cfdd2c57bff6"}}, // Genesis block
                {   250, uint256{"0000000000009aaeefa1cf580a717eb5b87a2f03bb93692f639cf72eb1e888ee"}}, // BIP34 activation height
                {   256, uint256{"000000001346683ec691296457ef5e64aa7f70fa041a56731f2cbdb651fee746"}},
                {   512, uint256{"0000000032ec0a31ac6fa599bebc9202ab1c196edd4a919c33f8324df3dee46a"}},
                {  1024, uint256{"00000000b9e8f3af6d7f9cd48e18ee66b91fe4d281f968f1efc475f09a6b99a3"}},
                {  2016, uint256{"000000000001e14d2befeee1446b8c908f62a4d147088e82cc1001f8d585ea2f"}}, // Epoch 1 start
                {  2048, uint256{"0000000026633fe101b56ec7a3c3423e3e29ea37184cd78c1ece16005e26073c"}},
                {  4032, uint256{"00000000085eb69bcd6ecb2d9f0063efb59fc19ab82d3afa2733b6fdbff1e7eb"}}, // Epoch 2 start
                {  4096, uint256{"0000000000000491b329c02a5d3b870f781a598f6dc73147cfaee907b27d2caf"}},
                {  6048, uint256{"00000000018c3a9ca9e8b750c1c052141abb7d5f0904de45a9678ff21d14c2f6"}}, // Taproot activation height
                {  8192, uint256{"0000000000054fc3668111eb9da553ea90cc1588e0353b507d0ab21e54b427a6"}},
                { 16384, uint256{"00000000000051c8cab3a4e06d637de00eef696596f462ec51b25e7b0ceacaf9"}},
                { 22810, uint256{"00000000000003a8c623c46ffb4c99bef3c9b662b6de81364d41be0c56f988cf"}},
                { 28829, uint256{"000000000000000873d78aa1ca70007bd63a6db79de852f90f935313fe96b199"}},
                { 30239, uint256{"000000000000000415a74b85128a7dd1dd1fa4205bdc0ef7d155fc377676d230"}}, // Last SHA-256d block
                { 30240, uint256{"000000007c535e87764888eaf5d38359e2ba731a9fc075d01448cd90616575ab"}}, // SHA3-256t FORK BLOCK - first SHA3-256t block
                { 38337, uint256{"000000000091a6e8fa13d42afdb70e480aee879b41b3abfabb92575b9925d90c"}},
                { 43713, uint256{"000000000006e7f0308b7e608890942f9943e09ce4bb346d09a9072163831099"}},
                { 56950, uint256{"0000000000001c407126f3c5787d8aba9d1c9f0cae48ac752ebdd2e1921bf969"}},
                { 64352, uint256{"00000000000028b1b4ed56bae3247e2bd309b0b882a4cbc928d93a7c673eb1b4"}},
                { 64359, uint256{"00000000000008cc8b3b25f3d32ea394097e8234a340ce2bda1a20cff2ce1992"}}, // last SHA3-256t block
                { 64360, uint256{"000000000da56f194224134e40a1d3d93fd1aa6bd00d54d3b59b2f1e8c823b06"}}, // BC3Hash + aserti9-2d FORK BLOCK
                { 64390, uint256{"000000000dbb2ffe8ccc3561b7db675dbdfe663a66a4a3b7a1bba74a7cc70662"}}
            }
        };

        m_assumeutxo_data = {};

        /* at height 64352: getchaintxstats 2016
        {
            "time": 1791557035,
            "txcount": 588721,
            "window_final_block_hash": "00000000000028b1b4ed56bae3247e2bd309b0b882a4cbc928d93a7c673eb1b4",
            "window_final_block_height": 64352,
            "window_block_count": 2016,
            "window_interval": 2007472,
            "window_tx_count": 13572,
            "txrate": 0.006760741868379733
        }
        */
        chainTxData = ChainTxData{
            // Data from RPC at height 64352: `getchaintxstats 2016`.
            .nTime = 1791557035,
            .tx_count = 588721,
            .dTxRate = 0.006760741868379733
        };

        // ASERT-safe commitment bound; see doc/bc3/asert-headersync.md.
        m_headers_sync_params = HeadersSyncParams{
            .commitment_period = 250,
            .redownload_buffer_size = 15218,
        };
    }
};

/**
 * Testnet (v3): public test network which is reset from time to time.
 */
class CTestNetParams : public CChainParams {
public:
    CTestNetParams() {
        m_chain_type = ChainType::TESTNET;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.BIP34Height = 250;
        consensus.BIP34Hash = uint256{};
        consensus.BIP65Height = 260;
        consensus.BIP66Height = 270;
        consensus.CSVHeight = 280;
        consensus.SegwitHeight = 290;
        consensus.SHA3Height = 2016;
        consensus.BC3Height = 64360;
        consensus.nBitsSHA3Height = 0x1d00ffff; // nBits at SHA3-256t fork height (diff=1)
        consensus.MinBIP9WarningHeight = 2306;  // segwit activation height + miner confirmation window
        consensus.powLimit = uint256{"00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff"};
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;

        assert(consensus.SHA3Height % consensus.DifficultyAdjustmentInterval() == 0); // SHA3-256t fork height MUST be a multiple of the DA interval

        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.enforce_BIP94 = false;
        consensus.fPowNoRetargeting = false;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].threshold = 1512;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].period = 2016;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = 1777300000;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = 1777300000 + 31536000;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].threshold = 1512; // 75%
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].period = 2016;

        consensus.nMinimumChainWork = uint256{"0000000000000000000000000000000000000000000000000000000000000000"};
        consensus.defaultAssumeValid = uint256{"0000000022d1be6a55d804e774153f263f29523ff058cb2a00376362da78a8f6"};

        pchMessageStart[0] = 0xb4;
        pchMessageStart[1] = 0x2a;
        pchMessageStart[2] = 0x42;
        pchMessageStart[3] = 0xc8;
        nDefaultPort = 28338;
        nPruneAfterHeight = 1000;
        m_assumed_blockchain_size = 200;
        m_assumed_chain_state_size = 19;

        genesis = CreateGenesisBlock(1777250000, 102859864, 0x1d00ffff, 1, 50 * COIN); // same Merkle root, different block hash
        consensus.hashGenesisBlock = genesis.GetSHA256dHash();
        assert(consensus.hashGenesisBlock == uint256{"0000000022d1be6a55d804e774153f263f29523ff058cb2a00376362da78a8f6"});
        assert(genesis.hashMerkleRoot == uint256{"8e1df52fddd25c460304ff8ea7bcb570850bf0b0c027eecf8ebf8ab17d3e93b1"});

        vFixedSeeds.clear();
        vSeeds.clear();

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tb";

        vFixedSeeds = std::vector<uint8_t>(std::begin(chainparams_seed_test), std::end(chainparams_seed_test));

        fDefaultConsistencyChecks = false;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                {0, uint256{"0000000022d1be6a55d804e774153f263f29523ff058cb2a00376362da78a8f6"}}
            }
        };

        m_assumeutxo_data = {};

        chainTxData = ChainTxData{

        };

        // ASERT-safe commitment bound; see doc/bc3/asert-headersync.md.
        m_headers_sync_params = HeadersSyncParams{
            .commitment_period = 250,
            .redownload_buffer_size = 14460,
        };
    }
};

/**
 * Testnet (v4): public test network which is reset from time to time.
 */
class CTestNet4Params : public CChainParams {
public:
    CTestNet4Params() {
        m_chain_type = ChainType::TESTNET4;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.BIP34Height = 250;
        consensus.BIP34Hash = uint256{};
        consensus.BIP65Height = 260;
        consensus.BIP66Height = 270;
        consensus.CSVHeight = 280;
        consensus.SegwitHeight = 290;
        consensus.SHA3Height = 2016;
        consensus.BC3Height = 64360;
        consensus.nBitsSHA3Height = 0x1d00ffff; // nBits at SHA3-256t fork height (diff=1)
        consensus.MinBIP9WarningHeight = 2306;  // segwit activation height + miner confirmation window
        consensus.powLimit = uint256{"00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff"};
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;

        assert(consensus.SHA3Height % consensus.DifficultyAdjustmentInterval() == 0); // SHA3-256t fork height MUST be a multiple of the DA interval

        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.enforce_BIP94 = true;
        consensus.fPowNoRetargeting = false;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].threshold = 1512;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].period = 2016;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].threshold = 1512; // 75%
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].period = 2016;

        consensus.nMinimumChainWork = uint256{"0000000000000000000000000000000000000000000000000000000000000000"};
        consensus.defaultAssumeValid = uint256{"0000000011290b093f8422d064715932d33a17c7ff35a9f965feb3ac73b8dbdc"}; // 0

        pchMessageStart[0] = 0x2f;
        pchMessageStart[1] = 0xac;
        pchMessageStart[2] = 0xc5;
        pchMessageStart[3] = 0xa7;
        nDefaultPort = 58338;
        nPruneAfterHeight = 1000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        const char* testnet4_genesis_msg = "IMF 15/Apr/2026 Fiscal Policy Under Pressure: High Debt, Rising Risks";
        const CScript testnet4_genesis_script = CScript() << "0400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"_hex << OP_CHECKSIG;
        genesis = CreateGenesisBlock(testnet4_genesis_msg,
                                     testnet4_genesis_script,
                                     1777257000,
                                     1609338968,
                                     0x1d00ffff,
                                     1,
                                     50 * COIN);
        consensus.hashGenesisBlock = genesis.GetSHA256dHash();
        assert(consensus.hashGenesisBlock == uint256{"0000000011290b093f8422d064715932d33a17c7ff35a9f965feb3ac73b8dbdc"});
        assert(genesis.hashMerkleRoot == uint256{"6f24d7660ff79dad7cbab144b3da40e063ea34c50ce959b0efcc9bc8d2bbef50"});

        vFixedSeeds.clear();
        vSeeds.clear();

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tb";

        vFixedSeeds = std::vector<uint8_t>(std::begin(chainparams_seed_testnet4), std::end(chainparams_seed_testnet4));

        fDefaultConsistencyChecks = false;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                {0, uint256{"0000000011290b093f8422d064715932d33a17c7ff35a9f965feb3ac73b8dbdc"}}
            }
        };

        m_assumeutxo_data = {};

        chainTxData = ChainTxData{

        };

        // ASERT-safe commitment bound; see doc/bc3/asert-headersync.md.
        m_headers_sync_params = HeadersSyncParams{
            .commitment_period = 250,
            .redownload_buffer_size = 16092,
        };
    }
};

/**
 * Signet: test network with an additional consensus parameter (see BIP325).
 */
class SigNetParams : public CChainParams {
public:
    explicit SigNetParams(const SigNetOptions& options)
    {
        std::vector<uint8_t> bin;
        vFixedSeeds.clear();
        vSeeds.clear();

        if (!options.challenge) {
            bin = "512103ad5e0edad18cb1f0fc0d28a3d4f1f3e445640337489abb10404f2d1e086be430210359ef5021964fe22d6f8e05b2463c9540ce96883fe3b278760f048f5189f2e6c452ae"_hex_v_u8;
            vFixedSeeds = std::vector<uint8_t>(std::begin(chainparams_seed_signet), std::end(chainparams_seed_signet));

            consensus.nMinimumChainWork = uint256{"0000000000000000000000000000000000000000000000000000000000000000"};
            consensus.defaultAssumeValid = uint256{"0000000002945238d1ab4bcc22adbf6cdd9f3f72c907d298d55d70a885657854"};
            m_assumed_blockchain_size = 0;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{

            };
        } else {
            bin = *options.challenge;
            consensus.nMinimumChainWork = uint256{};
            consensus.defaultAssumeValid = uint256{};
            m_assumed_blockchain_size = 0;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{
                0,
                0,
                0,
            };
            LogInfo("Signet with challenge %s", HexStr(bin));
        }

        if (options.seeds) {
            vSeeds = *options.seeds;
        }

        m_chain_type = ChainType::SIGNET;
        consensus.signet_blocks = true;
        consensus.signet_challenge.assign(bin.begin(), bin.end());
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.BIP34Height = 1;
        consensus.BIP34Hash = uint256{};
        consensus.BIP65Height = 1;
        consensus.BIP66Height = 1;
        consensus.CSVHeight = 1;
        consensus.SegwitHeight = 1;
        consensus.SHA3Height = 2016;
        consensus.BC3Height = 64360;
        consensus.nBitsSHA3Height = 0x1d00ffff;           // nBits at SHA3-256t fork height (diff=1)
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;

        assert(consensus.SHA3Height % consensus.DifficultyAdjustmentInterval() == 0); // SHA3-256t fork height MUST be a multiple of the DA interval

        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.enforce_BIP94 = false;
        consensus.fPowNoRetargeting = false;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].threshold = 1815;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].period = 2016;
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256{"00000377ae000000000000000000000000000000000000000000000000000000"};
        // Signet also lacks BCHN's 32-bit headroom (its limit is 234 bits).
        consensus.fASERTUseWideArithmetic = true;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].threshold = 1815; // 90%
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].period = 2016;

        // message start is defined as the first 4 bytes of the sha256d of the block script
        HashWriter h{};
        h << consensus.signet_challenge;
        uint256 hash = h.GetHash();
        std::copy_n(hash.begin(), 4, pchMessageStart.begin());

        nDefaultPort = 48338;
        nPruneAfterHeight = 1000;

        genesis = CreateGenesisBlock(1777260000, 753062192, 0x1d00ffff, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetSHA256dHash();
        assert(consensus.hashGenesisBlock == uint256{"0000000002945238d1ab4bcc22adbf6cdd9f3f72c907d298d55d70a885657854"});
        assert(genesis.hashMerkleRoot == uint256{"8e1df52fddd25c460304ff8ea7bcb570850bf0b0c027eecf8ebf8ab17d3e93b1"});

        m_assumeutxo_data = {};

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tb";

        fDefaultConsistencyChecks = false;
        m_is_mockable_chain = false;

        // ASERT-safe commitment bound; see doc/bc3/asert-headersync.md.
        m_headers_sync_params = HeadersSyncParams{
            .commitment_period = 250,
            .redownload_buffer_size = 15724,
        };
    }
};

/**
 * Regression test: intended for private networks only. Has minimal difficulty to ensure that
 * blocks can be found instantly.
 */
class CRegTestParams : public CChainParams
{
public:
    explicit CRegTestParams(const RegTestOptions& opts)
    {
        m_chain_type = ChainType::REGTEST;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 150;
        consensus.BIP34Height = 1; // Always active unless overridden
        consensus.BIP34Hash = uint256();
        consensus.BIP65Height = 1; // Always active unless overridden
        consensus.BIP66Height = 1; // Always active unless overridden
        consensus.CSVHeight = 1; // Always active unless overridden
        consensus.SegwitHeight = 0; // Always active unless overridden
        consensus.SHA3Height = 2016;
        consensus.BC3Height = 4032;
        consensus.nBitsBC3Height = 0x207fffff; // Mineable fixed reset on regtest.
        consensus.fASERTUseWideArithmetic = true;
        consensus.nBitsSHA3Height = 0x1d00ffff; // nBits at SHA3-256t fork height (diff=1)
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256{"7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"};
        consensus.nPowTargetTimespan = 24 * 60 * 60; // one day
        consensus.nPowTargetSpacing = 10 * 60;

        assert(consensus.SHA3Height % consensus.DifficultyAdjustmentInterval() == 0); // SHA3-256t fork height MUST be a multiple of the DA interval

        consensus.test_easy_mining = opts.easy_mining;
        if (opts.sha3_height) {
            if (*opts.sha3_height <= 0 || *opts.sha3_height % consensus.DifficultyAdjustmentInterval() != 0)
                throw std::runtime_error("Regtest SHA3 height must be a positive retarget boundary");
            consensus.SHA3Height = *opts.sha3_height;
            // Explicit regtest-only override keeps artificial forks mineable.
            consensus.nBitsSHA3Height = UintToArith256(consensus.powLimit).GetCompact();
        }
        if (opts.bc3_height) {
            if (*opts.bc3_height <= 0)
                throw std::runtime_error("Regtest BC3 height must be positive");
            consensus.BC3Height = *opts.bc3_height;
        }

        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.enforce_BIP94 = opts.enforce_bip94;
        consensus.fPowNoRetargeting = true;
        if (opts.bc3_asert_test || opts.bc3_retarget_test) {
            // Explicit real-ASERT profile. Easy targets keep integration tests
            // practical while a below-limit reset exposes both adjustments.
            // bc3_retarget_test is the compatibility alias for this profile.
            consensus.test_initial_nbits = 0x207fffff;
            consensus.nBitsSHA3Height = consensus.test_initial_nbits;
            consensus.nBitsBC3Height = 0x2070ffff;
            consensus.fPowAllowMinDifficultyBlocks = false;
            consensus.fPowNoRetargeting = false;
        }
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].threshold = 108;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].period = 144;

        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].threshold = 108; // 75%
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].period = 144;

        consensus.nMinimumChainWork = uint256{};
        consensus.defaultAssumeValid = uint256{};

        pchMessageStart[0] = 0xf1;
        pchMessageStart[1] = 0xb9;
        pchMessageStart[2] = 0xeb;
        pchMessageStart[3] = 0xd0;
        nDefaultPort = 28448;
        nPruneAfterHeight = opts.fastprune ? 100 : 1000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        for (const auto& [dep, height] : opts.activation_heights) {
            switch (dep) {
            case Consensus::BuriedDeployment::DEPLOYMENT_SEGWIT:
                consensus.SegwitHeight = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_HEIGHTINCB:
                consensus.BIP34Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_DERSIG:
                consensus.BIP66Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_CLTV:
                consensus.BIP65Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_CSV:
                consensus.CSVHeight = int{height};
                break;
            }
        }

        for (const auto& [deployment_pos, version_bits_params] : opts.version_bits_parameters) {
            consensus.vDeployments[deployment_pos].nStartTime = version_bits_params.start_time;
            consensus.vDeployments[deployment_pos].nTimeout = version_bits_params.timeout;
            consensus.vDeployments[deployment_pos].min_activation_height = version_bits_params.min_activation_height;
        }

        genesis = CreateGenesisBlock(1777261000,
                                     2363255594,
                                     0x1d00ffff,
                                     1,
                                     50 * COIN);
        consensus.hashGenesisBlock = genesis.GetSHA256dHash();
        assert(consensus.hashGenesisBlock == uint256{"000000004978cc1c47ca1c84eb26c3797691e8a3a5699736ddb57b04e8f947e5"});
        assert(genesis.hashMerkleRoot == uint256{"8e1df52fddd25c460304ff8ea7bcb570850bf0b0c027eecf8ebf8ab17d3e93b1"});

        vFixedSeeds.clear(); //!< Regtest mode doesn't have any fixed seeds.
        vSeeds.clear();
        vSeeds.emplace_back("dummySeed.invalid.");

        fDefaultConsistencyChecks = true;
        m_is_mockable_chain = true;

        checkpointData = {
            {
                {0, uint256{"000000004978cc1c47ca1c84eb26c3797691e8a3a5699736ddb57b04e8f947e5"}},
            }
        };

        m_assumeutxo_data = {};

        chainTxData = ChainTxData{
            .nTime = 0,
            .tx_count = 0,
            .dTxRate = 0.001, // Keep progress estimation testable on regtest.
        };

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "bcrt";

        // ASERT-safe commitment bound; see doc/bc3/asert-headersync.md.
        m_headers_sync_params = HeadersSyncParams{
            .commitment_period = 125,
            .redownload_buffer_size = 7017,
        };
    }
};

std::unique_ptr<const CChainParams> CChainParams::SigNet(const SigNetOptions& options)
{
    return std::make_unique<const SigNetParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::RegTest(const RegTestOptions& options)
{
    return std::make_unique<const CRegTestParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::Main()
{
    return std::make_unique<const CMainParams>();
}

std::unique_ptr<const CChainParams> CChainParams::TestNet()
{
    return std::make_unique<const CTestNetParams>();
}

std::unique_ptr<const CChainParams> CChainParams::TestNet4()
{
    return std::make_unique<const CTestNet4Params>();
}

std::vector<int> CChainParams::GetAvailableSnapshotHeights() const
{
    std::vector<int> heights;
    heights.reserve(m_assumeutxo_data.size());

    for (const auto& data : m_assumeutxo_data) {
        heights.emplace_back(data.height);
    }
    return heights;
}

std::optional<ChainType> GetNetworkForMagic(const MessageStartChars& message)
{
    const auto mainnet_msg = CChainParams::Main()->MessageStart();
    const auto testnet_msg = CChainParams::TestNet()->MessageStart();
    const auto testnet4_msg = CChainParams::TestNet4()->MessageStart();
    const auto regtest_msg = CChainParams::RegTest({})->MessageStart();
    const auto signet_msg = CChainParams::SigNet({})->MessageStart();

    if (std::ranges::equal(message, mainnet_msg)) {
        return ChainType::MAIN;
    } else if (std::ranges::equal(message, testnet_msg)) {
        return ChainType::TESTNET;
    } else if (std::ranges::equal(message, testnet4_msg)) {
        return ChainType::TESTNET4;
    } else if (std::ranges::equal(message, regtest_msg)) {
        return ChainType::REGTEST;
    } else if (std::ranges::equal(message, signet_msg)) {
        return ChainType::SIGNET;
    }
    return std::nullopt;
}
