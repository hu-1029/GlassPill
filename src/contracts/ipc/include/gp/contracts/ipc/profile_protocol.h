#pragma once

#include <gp/base/core/win32.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace gp::contracts::ipc
{
// 独立控制消息，绝不复用 SharedStateV1 的保留区。版本与清单 schema 分别协商。
inline constexpr uint32_t kProfileProtocolVersion = 1;
inline constexpr uint32_t kMaxProfilePayload = 65536;
inline constexpr HRESULT kProfileConflict = HRESULT_FROM_WIN32(ERROR_TRANSACTIONAL_CONFLICT);

enum class ProfileOperation : uint32_t
{
    Probe = 1,
    Preview = 2,
    Commit = 3,
    Undo = 4
};

struct ProfileMessage
{
    uint32_t length = 0; // 含消息头与随附数据
    uint32_t version = kProfileProtocolVersion;
    uint32_t session = 0;
    ProfileOperation operation = ProfileOperation::Probe;
    uint64_t requestId = 0;
    uint64_t revision = 0;      // 请求基线，回执原样带回
    uint64_t transactionId = 0; // 提交与撤销必填
};

struct ProfileReply
{
    ProfileMessage header;
    HRESULT status = E_FAIL;
    uint32_t reserved = 0;
    uint64_t currentRevision = 0;
};

static_assert(std::is_trivially_copyable_v<ProfileMessage> && std::is_standard_layout_v<ProfileMessage>);
static_assert(sizeof(ProfileMessage) == 40 && offsetof(ProfileMessage, requestId) == 16 &&
              offsetof(ProfileMessage, transactionId) == 32);
static_assert(std::is_trivially_copyable_v<ProfileReply> && std::is_standard_layout_v<ProfileReply>);
static_assert(sizeof(ProfileReply) == 56 && offsetof(ProfileReply, status) == 40 &&
              offsetof(ProfileReply, currentRevision) == 48);

// 调用者先验证管道用户身份并复制完整定长头。此处只检查消息边界和当前会话。
[[nodiscard]] inline HRESULT ValidateProfileRequest(const ProfileMessage& request, size_t received, uint32_t session,
                                                    uint64_t currentRevision) noexcept
{
    if (request.version != kProfileProtocolVersion)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!session || request.session != session)
        return E_ACCESSDENIED;
    if (!request.requestId || received != request.length || received < sizeof(ProfileMessage) ||
        received > sizeof(ProfileMessage) + kMaxProfilePayload)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    switch (request.operation)
    {
    case ProfileOperation::Probe:
        return request.transactionId == 0 ? S_OK : E_INVALIDARG;
    case ProfileOperation::Preview:
        if (request.transactionId || received == sizeof(ProfileMessage))
            return E_INVALIDARG;
        break;
    case ProfileOperation::Commit:
        if (!request.transactionId || received == sizeof(ProfileMessage))
            return E_INVALIDARG;
        break;
    case ProfileOperation::Undo:
        if (!request.transactionId || received != sizeof(ProfileMessage))
            return E_INVALIDARG;
        break;
    default:
        return E_INVALIDARG;
    }
    return request.revision == currentRevision ? S_OK : kProfileConflict;
}

// 与仍在等待的已校验请求配对。撤销引用已提交的事务号，重试不创建新事务。
[[nodiscard]] inline HRESULT ReadProfileReply(const ProfileMessage& pending, const ProfileReply& reply,
                                              size_t received) noexcept
{
    const auto& header = reply.header;
    if (header.version != kProfileProtocolVersion || header.version != pending.version)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!pending.session || header.session != pending.session)
        return E_ACCESSDENIED;
    if (received != header.length || received < sizeof(ProfileReply) ||
        received > sizeof(ProfileReply) + kMaxProfilePayload || reply.reserved != 0)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (!pending.requestId || header.requestId != pending.requestId || header.transactionId != pending.transactionId ||
        header.operation != pending.operation || header.revision != pending.revision)
        return kProfileConflict;
    if (SUCCEEDED(reply.status) && pending.operation != ProfileOperation::Probe &&
        (reply.currentRevision < pending.revision ||
         (pending.operation == ProfileOperation::Preview && reply.currentRevision != pending.revision)))
        return kProfileConflict;
    return reply.status;
}
} // namespace gp::contracts::ipc
