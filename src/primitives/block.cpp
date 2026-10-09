// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/block.h>

#include <consensus/params.h>
#include <crypto/sha3.h>
#include <hash.h>
#include <primitives/bc3hash.h>
#include <tinyformat.h>

#include <memory>
#include <span>
#include <sstream>

uint256 CBlockHeader::GetHash() const
{
    if (static_cast<uint32_t>(nVersion) & BC3_VBIT) return bc3header::HashCached(*this);
    if (static_cast<uint32_t>(nVersion) & SHA3_VBIT) return GetSHA3_256dHash();
    return GetSHA256dHash();
}

uint256 CBlockHeader::GetSHA256dHash() const
{
    return (HashWriter{} << *this).GetHash();
}

uint256 CBlockHeader::GetSHA3_256dHash() const
{
    // The historical method name is retained; SHA3-256t applies SHA3 three times.
    const auto bytes{bc3header::Serialize(*this)};
    uint256 result;
    SHA3_256 hasher;
    hasher.Write(bytes).Finalize(result);
    hasher.Reset().Write(result).Finalize(result);
    hasher.Reset().Write(result).Finalize(result);
    return result;
}

std::string CBlock::ToString() const
{
    std::stringstream s;
    s << strprintf("CBlock(hash=%s, ver=0x%08x, hashPrevBlock=%s, hashMerkleRoot=%s, nTime=%u, nBits=%08x, nNonce=%u, vtx=%u)\n",
        GetHash().ToString(),
        nVersion,
        hashPrevBlock.ToString(),
        hashMerkleRoot.ToString(),
        nTime, nBits, nNonce,
        vtx.size());
    for (const auto& tx : vtx) {
        s << "  " << tx->ToString() << "\n";
    }
    return s.str();
}
