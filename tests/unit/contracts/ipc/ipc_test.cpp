#include <gp/base/core/strings.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/contracts/ipc/symbol_protocol.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <objbase.h>
#include <string>
#include <string_view>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::ipc::SharedSection;
using gp::contracts::ipc::EngineSection;
using gp::contracts::ipc::EngineStatus;
using gp::contracts::ipc::FeatureSlot;
using gp::contracts::ipc::FeatureStatus;
using gp::contracts::ipc::HostCommand;
using gp::contracts::ipc::HostSection;
using gp::contracts::ipc::IsSeqSnapshotConsistent;
using gp::contracts::ipc::IsSeqWriteInProgress;
using gp::contracts::ipc::kConflictExplorerPatcher;
using gp::contracts::ipc::kConflictNone;
using gp::contracts::ipc::kConflictRoundedTB;
using gp::contracts::ipc::kConflictStartAllBack;
using gp::contracts::ipc::kConflictTaskbarX;
using gp::contracts::ipc::kConflictTranslucentTB;
using gp::contracts::ipc::kConflictWindhawk;
using gp::contracts::ipc::kErrorSourceCapacity;
using gp::contracts::ipc::kFeatureIdCapacity;
using gp::contracts::ipc::kLoadPathInjected;
using gp::contracts::ipc::kLoadPathShellServiceObject;
using gp::contracts::ipc::kMaxFeatureSlots;
using gp::contracts::ipc::kSeqLockMaxReadRetries;
using gp::contracts::ipc::kSeqLockPublishIncrement;
using gp::contracts::ipc::kSharedStateMagic;
using gp::contracts::ipc::kSharedStateVersion;
using gp::contracts::ipc::kSymbolResponseTimeoutMs;
using gp::contracts::ipc::NegotiateProtocolVersion;
using gp::contracts::ipc::SafeModeReason;
using gp::contracts::ipc::SharedStateV1;
using gp::contracts::ipc::VersionNegotiationAction;

// 编译期验证：SharedStateV1 可被 SharedSection 识别为偏移 0 内嵌 SharedHeader 类型
static_assert(gp::base::ipc::detail::HasEmbeddedHeaderAtOffsetZero<SharedStateV1>::value);

// 编译期锁定协议枚举值，防止后续在中间插入新值破坏跨进程 ABI
static_assert(static_cast<uint32_t>(EngineStatus::NotLoaded) == 0U);
static_assert(static_cast<uint32_t>(EngineStatus::Starting) == 1U);
static_assert(static_cast<uint32_t>(EngineStatus::Running) == 2U);
static_assert(static_cast<uint32_t>(EngineStatus::Degraded) == 3U);
static_assert(static_cast<uint32_t>(EngineStatus::SafeMode) == 4U);
static_assert(static_cast<uint32_t>(EngineStatus::Stopping) == 5U);
static_assert(static_cast<uint32_t>(EngineStatus::Faulted) == 6U);

static_assert(static_cast<uint32_t>(FeatureStatus::Disabled) == 0U);
static_assert(static_cast<uint32_t>(FeatureStatus::Unsupported) == 1U);
static_assert(static_cast<uint32_t>(FeatureStatus::Starting) == 2U);
static_assert(static_cast<uint32_t>(FeatureStatus::Running) == 3U);
static_assert(static_cast<uint32_t>(FeatureStatus::Faulted) == 4U);
static_assert(static_cast<uint32_t>(FeatureStatus::Conflicted) == 5U);
static_assert(static_cast<uint32_t>(FeatureStatus::Degraded) == 6U);

static_assert(static_cast<uint32_t>(HostCommand::None) == 0U);
static_assert(static_cast<uint32_t>(HostCommand::ReloadSettings) == 1U);
static_assert(static_cast<uint32_t>(HostCommand::StopAllFeatures) == 2U);
static_assert(static_cast<uint32_t>(HostCommand::StartAllFeatures) == 3U);
static_assert(static_cast<uint32_t>(HostCommand::UnloadEngine) == 4U);
static_assert(static_cast<uint32_t>(HostCommand::EnterSafeMode) == 5U);
static_assert(static_cast<uint32_t>(HostCommand::DumpDiagnostics) == 6U);

static_assert(static_cast<uint32_t>(SafeModeReason::None) == 0U);
static_assert(static_cast<uint32_t>(SafeModeReason::CrashLoop) == 1U);
static_assert(static_cast<uint32_t>(SafeModeReason::ShiftKey) == 2U);
static_assert(static_cast<uint32_t>(SafeModeReason::UserForced) == 3U);
static_assert(static_cast<uint32_t>(SafeModeReason::HostCommanded) == 4U);
static_assert(static_cast<uint32_t>(SafeModeReason::UnsupportedBuild) == 5U);

static_assert(kConflictNone == 0U);
static_assert(kConflictStartAllBack == (1U << 0U));
static_assert(kConflictExplorerPatcher == (1U << 1U));
static_assert(kConflictWindhawk == (1U << 2U));
static_assert(kConflictTranslucentTB == (1U << 3U));
static_assert(kConflictRoundedTB == (1U << 4U));
static_assert(kConflictTaskbarX == (1U << 5U));

std::wstring MakeUniqueTestSectionName()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return L"Local\\GlassPill.ContractIpcTest." + FormatGuid(guid);
}

TEST(ContractIpcTest, ValueInitializedSharedStateIsZeroedAndFitsAllFeatureIds)
{
    const SharedStateV1 state{};

    // Header 归零
    EXPECT_EQ(state.header.magic, 0U);
    EXPECT_EQ(state.header.version, 0U);
    EXPECT_EQ(state.header.size, 0U);
    EXPECT_EQ(state.header.reserved, 0U);

    // HostSection 归零
    EXPECT_EQ(state.host.hostPid, 0U);
    for (const uint32_t part : state.host.hostVersion)
    {
        EXPECT_EQ(part, 0U);
    }
    EXPECT_EQ(state.host.commandSeq, 0ULL);
    EXPECT_EQ(state.host.command, HostCommand::None);
    EXPECT_EQ(state.host.conflictFlags, kConflictNone);
    for (const uint32_t slot : state.host.reserved)
    {
        EXPECT_EQ(slot, 0U);
    }

    // EngineSection 归零
    EXPECT_EQ(state.engine.enginePid, 0U);
    for (const uint32_t part : state.engine.engineVersion)
    {
        EXPECT_EQ(part, 0U);
    }
    EXPECT_EQ(state.engine.status, EngineStatus::NotLoaded);
    EXPECT_EQ(state.engine.safeModeReason, SafeModeReason::None);
    EXPECT_EQ(state.engine.loadPath, kLoadPathShellServiceObject);
    EXPECT_EQ(state.engine.commandAckSeq, 0ULL);
    EXPECT_EQ(state.engine.statusSeq, 0ULL);
    EXPECT_EQ(state.engine.lastError, S_OK);
    EXPECT_EQ(state.engine.lastErrorSource[0], '\0');
    EXPECT_EQ(state.engine.featureCount, 0U);

    for (const FeatureSlot& slot : state.engine.features)
    {
        EXPECT_EQ(slot.id[0], '\0');
        EXPECT_EQ(slot.status, FeatureStatus::Disabled);
        EXPECT_EQ(slot.lastError, S_OK);
    }
    for (const uint32_t r : state.engine.reserved)
    {
        EXPECT_EQ(r, 0U);
    }

    // FeatureSlot.id 必须足以容纳所有已知及规划中的最长功能 ID（含结尾 '\0'）
    constexpr std::array<std::string_view, 5> kPlannedFeatureIds = {
        "taskbar_transparency", "taskbar_classic", "start_menu", "context_menu", "explorer_ui",
    };
    for (const std::string_view id : kPlannedFeatureIds)
    {
        EXPECT_LT(id.size(), sizeof(FeatureSlot::id));
    }
    EXPECT_EQ(sizeof(FeatureSlot::id), kFeatureIdCapacity);
    EXPECT_EQ(sizeof(EngineSection::lastErrorSource), kErrorSourceCapacity);
    EXPECT_EQ(std::size(state.engine.features), kMaxFeatureSlots);
}

TEST(ContractIpcTest, MagicHeaderAndSharedSectionIntegrationWork)
{
    // 小端 FourCC 内存字节序应严格等于 "GPST"
    char magicBytes[4] = {};
    std::memcpy(magicBytes, &kSharedStateMagic, sizeof(magicBytes));
    EXPECT_EQ(std::string_view(magicBytes, 4U), "GPST");
    EXPECT_EQ(kSharedStateVersion, 1U);
    EXPECT_EQ(kLoadPathShellServiceObject, 0U);
    EXPECT_EQ(kLoadPathInjected, 1U);

    // 验证 SharedStateV1 与 SharedSection<SharedStateV1> 的内嵌头部自动校验
    const std::wstring sectionName = MakeUniqueTestSectionName();
    auto createdRes = SharedSection<SharedStateV1>::CreateOrOpen(sectionName, kSharedStateMagic, kSharedStateVersion);
    ASSERT_TRUE(createdRes.Ok());

    auto& creator = createdRes.Value();
    ASSERT_NE(creator.Get(), nullptr);
    EXPECT_TRUE(creator.CreatedNew());
    EXPECT_EQ(creator.Get()->header.magic, kSharedStateMagic);
    EXPECT_EQ(creator.Get()->header.version, kSharedStateVersion);
    EXPECT_EQ(creator.Get()->header.size, sizeof(SharedStateV1));

    auto openedRes = SharedSection<SharedStateV1>::OpenExisting(sectionName, kSharedStateMagic, kSharedStateVersion);
    ASSERT_TRUE(openedRes.Ok());
    EXPECT_EQ(openedRes.Value().Get()->header.size, sizeof(SharedStateV1));
}

TEST(ContractIpcTest, ProtocolHelpersAndSymbolTimeoutMatchSpec)
{
    EXPECT_EQ(kSeqLockMaxReadRetries, 1000U);
    EXPECT_EQ(kSeqLockPublishIncrement, 2ULL);
    EXPECT_EQ(kSymbolResponseTimeoutMs, 120000U);

    EXPECT_FALSE(IsSeqWriteInProgress(0ULL));
    EXPECT_TRUE(IsSeqWriteInProgress(1ULL));
    EXPECT_FALSE(IsSeqWriteInProgress(2ULL));
    EXPECT_TRUE(IsSeqWriteInProgress(3ULL));

    EXPECT_TRUE(IsSeqSnapshotConsistent(0ULL, 0ULL));
    EXPECT_TRUE(IsSeqSnapshotConsistent(42ULL, 42ULL));
    EXPECT_FALSE(IsSeqSnapshotConsistent(1ULL, 1ULL));
    EXPECT_FALSE(IsSeqSnapshotConsistent(2ULL, 4ULL));

    EXPECT_EQ(NegotiateProtocolVersion(1U, 1U), VersionNegotiationAction::Compatible);
    EXPECT_EQ(NegotiateProtocolVersion(2U, 1U), VersionNegotiationAction::RebuildSharedState);
    EXPECT_EQ(NegotiateProtocolVersion(1U, 2U), VersionNegotiationAction::DegradeToNoIpc);
}

} // namespace
