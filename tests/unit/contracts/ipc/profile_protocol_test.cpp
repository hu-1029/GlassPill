#include <gp/contracts/ipc/profile_protocol.h>
#include <gp/contracts/ipc/shared_state.h>

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cstdint>

namespace
{
using namespace gp::contracts::ipc;
static_assert(kSharedStateVersion == 1U && sizeof(SharedStateV1) == 1152);
constexpr ProfileMessage kCommit{99, 1, 7, ProfileOperation::Commit, 42, 9, 123};
constexpr ProfileMessage kUndo{40, 1, 7, ProfileOperation::Undo, 43, 10, 123};

TEST(ProfileProtocolTest, FixedEnvelopeAndFourOperations)
{
    constexpr std::array<uint8_t, 40> sample{99, 0, 0, 0, 1, 0, 0, 0, 7, 0, 0, 0, 3,   0, 0, 0, 42, 0, 0, 0,
                                             0,  0, 0, 0, 9, 0, 0, 0, 0, 0, 0, 0, 123, 0, 0, 0, 0,  0, 0, 0};
    const auto request = std::bit_cast<ProfileMessage>(sample);
    EXPECT_EQ(request.operation, ProfileOperation::Commit);
    EXPECT_EQ(request.transactionId, kCommit.transactionId);
    EXPECT_EQ(ValidateProfileRequest(request, 99, 7, 9), S_OK);
    EXPECT_EQ(ValidateProfileRequest(kUndo, 40, 7, 10), S_OK);
    ProfileMessage probe{40, 1, 7, ProfileOperation::Probe, 1, 0, 0};
    EXPECT_EQ(ValidateProfileRequest(probe, 40, 7, 9), S_OK);
    ProfileMessage preview{99, 1, 7, ProfileOperation::Preview, 2, 9, 0};
    EXPECT_EQ(ValidateProfileRequest(preview, 99, 7, 9), S_OK);
    preview.transactionId = 1;
    EXPECT_EQ(ValidateProfileRequest(preview, 99, 7, 9), E_INVALIDARG);
}

TEST(ProfileProtocolTest, RejectMalformedOrStaleRequests)
{
    const auto check = [](ProfileMessage request) { return ValidateProfileRequest(request, request.length, 7, 9); };
    for (auto length : {0U, 39U, 40U, 41U + kMaxProfilePayload})
    {
        auto request = kCommit;
        request.length = length;
        EXPECT_TRUE(FAILED(check(request)));
    }
    auto request = kCommit;
    request.length = 40U + kMaxProfilePayload;
    EXPECT_EQ(check(request), S_OK);
    EXPECT_TRUE(FAILED(ValidateProfileRequest(request, 40, 7, 9)));
    EXPECT_EQ(ValidateProfileRequest(kCommit, 99, 8, 9), E_ACCESSDENIED);
    EXPECT_EQ(ValidateProfileRequest(kCommit, 99, 7, 10), kProfileConflict);
    EXPECT_EQ(ValidateProfileRequest(kUndo, 40, 7, 11), kProfileConflict);
    request = kCommit;
    ++request.version;
    EXPECT_EQ(check(request), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    request = kCommit;
    request.transactionId = 0;
    EXPECT_EQ(check(request), E_INVALIDARG);
    request = kCommit;
    request.operation = static_cast<ProfileOperation>(99);
    EXPECT_EQ(check(request), E_INVALIDARG);
}

TEST(ProfileProtocolTest, FailureReplayUndoAndLateReplies)
{
    ProfileReply reply{kCommit, E_FAIL, 0, 9};
    reply.header.length = sizeof(ProfileReply);
    const auto read = [&](const ProfileMessage& pending) { return ReadProfileReply(pending, reply, sizeof(reply)); };
    EXPECT_EQ(read(kCommit), E_FAIL);
    EXPECT_EQ(read(kCommit), E_FAIL);
    reply.status = S_OK;
    reply.currentRevision = 10;
    EXPECT_EQ(read(kCommit), S_OK);
    EXPECT_EQ(read(kUndo), kProfileConflict);
    reply.header = kUndo;
    reply.header.length = sizeof(ProfileReply);
    reply.currentRevision = 11;
    EXPECT_EQ(read(kUndo), S_OK);
    reply.currentRevision = 9;
    EXPECT_EQ(read(kUndo), kProfileConflict);
    reply.currentRevision = 11;
    EXPECT_EQ(read(kCommit), kProfileConflict);
    EXPECT_TRUE(FAILED(ReadProfileReply(kUndo, reply, sizeof(reply) - 1)));
    for (auto field : {&ProfileMessage::requestId, &ProfileMessage::transactionId, &ProfileMessage::revision})
    {
        ++(reply.header.*field);
        EXPECT_EQ(read(kUndo), kProfileConflict);
        --(reply.header.*field);
    }
    reply.header.operation = ProfileOperation::Commit;
    EXPECT_EQ(read(kUndo), kProfileConflict);
    ++reply.header.session;
    EXPECT_EQ(read(kUndo), E_ACCESSDENIED);
}
} // namespace
