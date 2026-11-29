// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <consensus/validation.h>
#include <kernel/bitcoinkernel.h>
#include <kernel/bitcoinkernel_wrapper.h>

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(btck_checkpoint_validation_result_adapter)
{
    // Internal adapter regression: the C API's Handle<> represents an opaque
    // validation-state handle as the native BlockValidationState address.
    // Exercise that boundary directly, without adding a public mutation API.
    BlockValidationState native;
    native.Invalid(BlockValidationResult::BLOCK_CHECKPOINT, "bad-fork-prior-to-checkpoint");
    const auto* handle = reinterpret_cast<const btck_BlockValidationState*>(&native);
    BOOST_CHECK_EQUAL(btck_block_validation_state_get_validation_mode(handle), btck_ValidationMode_INVALID);
    BOOST_CHECK_EQUAL(btck_block_validation_state_get_block_validation_result(handle), btck_BlockValidationResult_CHECKPOINT);
    const btck::BlockValidationStateView view{handle};
    BOOST_CHECK(view.GetBlockValidationResult() == btck::BlockValidationResult::CHECKPOINT);
    const btck::BlockValidationState copy{view};
    BOOST_CHECK(copy.GetBlockValidationResult() == btck::BlockValidationResult::CHECKPOINT);
    BOOST_CHECK(copy.GetValidationMode() == btck::ValidationMode::INVALID);

    // Preserve the pre-existing ABI result numbers when extending the enum.
    static_assert(btck_BlockValidationResult_TIME_FUTURE == 7);
    static_assert(btck_BlockValidationResult_HEADER_LOW_WORK == 8);
    static_assert(btck_BlockValidationResult_CHECKPOINT == 9);
}
