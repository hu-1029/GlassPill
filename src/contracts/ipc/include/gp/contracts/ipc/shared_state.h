#pragma once

// 宿主（GlassPill.exe）与 explorer 进程内引擎（GlassLoader.dll）共享状态内存布局契约。
// 依赖铁律 R7：本文件内所有已发布枚举值、字段偏移与结构体大小永久冻结，禁止修改或重排；
// 如需新增字段须使用 reserved 空间（保持总大小与既有字段偏移不变），破坏性变更须升级版本号。

#include <gp/base/core/win32.h>
#include <gp/base/ipc/shared_memory.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace gp::contracts::ipc
{

/// 仅在本次 DumpDiagnostics 已确认且进程序号匹配后读取。
inline constexpr wchar_t kDiagnosticsSnapshot[] = L"engine-diag-snapshot.json";

/// 共享状态头部魔数：小端 FourCC "GPST"（内存字节序为 'G', 'P', 'S', 'T'）。
inline constexpr uint32_t kSharedStateMagic = 0x54535047U;

/// 共享状态 V1 协议版本号。
inline constexpr uint32_t kSharedStateVersion = 1U;

/// FeatureSlot::id 固定缓冲区容量（含结尾空字符 '\0'，ASCII 功能标识）。
inline constexpr size_t kFeatureIdCapacity = 48U;

/// EngineSection::lastErrorSource 固定缓冲区容量（含结尾空字符 '\0'）。
inline constexpr size_t kErrorSourceCapacity = 48U;

/// 共享状态中可同时上报的最大功能槽位数。
inline constexpr size_t kMaxFeatureSlots = 16U;

/// EngineSection::loadPath 取值：通过 ShellServiceObjects 早期加载。
inline constexpr uint32_t kLoadPathShellServiceObject = 0U;

/// EngineSection::loadPath 取值：通过宿主兜底注入（InitializeXamlDiagnosticsEx）加载。
inline constexpr uint32_t kLoadPathInjected = 1U;

/// HostSection::conflictFlags 冲突软件位标志（R7：底层位值冻结，仅允许在未使用高位新增）。
inline constexpr uint32_t kConflictNone = 0U;
inline constexpr uint32_t kConflictStartAllBack = 1U << 0U;
inline constexpr uint32_t kConflictExplorerPatcher = 1U << 1U;
inline constexpr uint32_t kConflictWindhawk = 1U << 2U;
inline constexpr uint32_t kConflictTranslucentTB = 1U << 3U;
inline constexpr uint32_t kConflictRoundedTB = 1U << 4U;
inline constexpr uint32_t kConflictTaskbarX = 1U << 5U;

/// 引擎整体运行状态（底层数值冻结，禁止在中间插入或重排）。
enum class EngineStatus : uint32_t
{
    NotLoaded = 0U,
    Starting = 1U,
    Running = 2U,
    Degraded = 3U,
    SafeMode = 4U,
    Stopping = 5U,
    Faulted = 6U,
};

/// 单个功能模块的运行状态（底层数值冻结，禁止在中间插入或重排）。
enum class FeatureStatus : uint32_t
{
    Disabled = 0U,
    Unsupported = 1U,
    Starting = 2U,
    Running = 3U,
    Faulted = 4U,
    Conflicted = 5U,
    Degraded = 6U,
};

/// 宿主下发给引擎的控制命令（底层数值冻结，禁止在中间插入或重排）。
enum class HostCommand : uint32_t
{
    None = 0U,
    ReloadSettings = 1U,
    StopAllFeatures = 2U,
    StartAllFeatures = 3U,
    UnloadEngine = 4U,
    EnterSafeMode = 5U,
    DumpDiagnostics = 6U,
    UnloadForUpgrade = 7U,
};

/// 引擎进入安全模式的原因分类（底层数值冻结，禁止在中间插入或重排）。
enum class SafeModeReason : uint32_t
{
    None = 0U,
    CrashLoop = 1U,
    ShiftKey = 2U,
    UserForced = 3U,
    HostCommanded = 4U,
    UnsupportedBuild = 5U,
};

#pragma pack(push, 8)

/// 单个功能模块在共享状态中的状态槽位（固定 56 字节）。
struct FeatureSlot
{
    char id[kFeatureIdCapacity];
    FeatureStatus status;
    HRESULT lastError;
};

/// 宿主段：仅由宿主进程写入，引擎与设置中心只读（固定 72 字节；commandSeq 采用 seqlock 奇偶语义）。
struct HostSection
{
    uint32_t hostPid;
    uint32_t hostVersion[4];
    uint64_t commandSeq;
    HostCommand command;
    /// 宿主检测到的同类 Shell/任务栏美化软件冲突位掩码（按位或组合 kConflict* 常量，自原 reserved[0] 划出）。
    uint32_t conflictFlags;
    uint32_t reserved[7];
};

/// 引擎段：仅由 explorer 内引擎写入，宿主与设置中心只读（固定 1064 字节；statusSeq 采用 seqlock 奇偶语义）。
struct EngineSection
{
    uint32_t enginePid;
    uint32_t engineVersion[4];
    EngineStatus status;
    SafeModeReason safeModeReason;
    uint32_t loadPath;
    uint64_t commandAckSeq;
    uint64_t statusSeq;
    HRESULT lastError;
    char lastErrorSource[kErrorSourceCapacity];
    uint32_t featureCount;
    FeatureSlot features[kMaxFeatureSlots];
    uint32_t reserved[16];
};

/// 宿主与引擎共享状态 V1 顶层结构（固定 1152 字节；偏移 0 内嵌 SharedHeader 供 SharedSection 自动校验）。
struct SharedStateV1
{
    base::ipc::SharedHeader header;
    HostSection host;
    EngineSection engine;
};

#pragma pack(pop)

// ---------------------------------------------------------------------------
// 编译期 ABI 布局锁定（R7：任何无意改动字段类型、顺序或对齐都将立即触发编译失败）
// ---------------------------------------------------------------------------

static_assert(std::is_trivially_copyable_v<FeatureSlot>, "FeatureSlot 必须为 trivially copyable 类型。");
static_assert(std::is_standard_layout_v<FeatureSlot>, "FeatureSlot 必须为 standard-layout 类型。");
static_assert(sizeof(FeatureSlot) == 56U, "FeatureSlot 大小必须固定为 56 字节。");
static_assert(offsetof(FeatureSlot, id) == 0U, "FeatureSlot::id 偏移锁定为 0。");
static_assert(offsetof(FeatureSlot, status) == 48U, "FeatureSlot::status 偏移锁定为 48。");
static_assert(offsetof(FeatureSlot, lastError) == 52U, "FeatureSlot::lastError 偏移锁定为 52。");

static_assert(std::is_trivially_copyable_v<HostSection>, "HostSection 必须为 trivially copyable 类型。");
static_assert(std::is_standard_layout_v<HostSection>, "HostSection 必须为 standard-layout 类型。");
static_assert(sizeof(HostSection) == 72U, "HostSection 大小必须固定为 72 字节。");
static_assert(offsetof(HostSection, hostPid) == 0U, "HostSection::hostPid 偏移锁定为 0。");
static_assert(offsetof(HostSection, hostVersion) == 4U, "HostSection::hostVersion 偏移锁定为 4。");
static_assert(offsetof(HostSection, commandSeq) == 24U, "HostSection::commandSeq 偏移锁定为 24。");
static_assert(offsetof(HostSection, command) == 32U, "HostSection::command 偏移锁定为 32。");
static_assert(offsetof(HostSection, conflictFlags) == 36U, "HostSection::conflictFlags 偏移锁定为 36。");
static_assert(offsetof(HostSection, reserved) == 40U, "HostSection::reserved 偏移锁定为 40。");

static_assert(std::is_trivially_copyable_v<EngineSection>, "EngineSection 必须为 trivially copyable 类型。");
static_assert(std::is_standard_layout_v<EngineSection>, "EngineSection 必须为 standard-layout 类型。");
static_assert(sizeof(EngineSection) == 1064U, "EngineSection 大小必须固定为 1064 字节。");
static_assert(offsetof(EngineSection, enginePid) == 0U, "EngineSection::enginePid 偏移锁定为 0。");
static_assert(offsetof(EngineSection, engineVersion) == 4U, "EngineSection::engineVersion 偏移锁定为 4。");
static_assert(offsetof(EngineSection, status) == 20U, "EngineSection::status 偏移锁定为 20。");
static_assert(offsetof(EngineSection, safeModeReason) == 24U, "EngineSection::safeModeReason 偏移锁定为 24。");
static_assert(offsetof(EngineSection, loadPath) == 28U, "EngineSection::loadPath 偏移锁定为 28。");
static_assert(offsetof(EngineSection, commandAckSeq) == 32U, "EngineSection::commandAckSeq 偏移锁定为 32。");
static_assert(offsetof(EngineSection, statusSeq) == 40U, "EngineSection::statusSeq 偏移锁定为 40。");
static_assert(offsetof(EngineSection, lastError) == 48U, "EngineSection::lastError 偏移锁定为 48。");
static_assert(offsetof(EngineSection, lastErrorSource) == 52U, "EngineSection::lastErrorSource 偏移锁定为 52。");
static_assert(offsetof(EngineSection, featureCount) == 100U, "EngineSection::featureCount 偏移锁定为 100。");
static_assert(offsetof(EngineSection, features) == 104U, "EngineSection::features 偏移锁定为 104。");
static_assert(offsetof(EngineSection, reserved) == 1000U, "EngineSection::reserved 偏移锁定为 1000。");

static_assert(std::is_trivially_copyable_v<SharedStateV1>, "SharedStateV1 必须为 trivially copyable 类型。");
static_assert(std::is_standard_layout_v<SharedStateV1>, "SharedStateV1 必须为 standard-layout 类型。");
static_assert(sizeof(SharedStateV1) == 1152U, "SharedStateV1 大小必须固定为 1152 字节。");
static_assert(offsetof(SharedStateV1, header) == 0U, "SharedStateV1::header 偏移锁定为 0。");
static_assert(offsetof(SharedStateV1, host) == 16U, "SharedStateV1::host 偏移锁定为 16。");
static_assert(offsetof(SharedStateV1, engine) == 88U, "SharedStateV1::engine 偏移锁定为 88。");

// 确保所有 64 位序列号在 SharedStateV1 中自然 8 字节对齐，满足 x64 / ARM64 无锁原子操作要求
static_assert((offsetof(SharedStateV1, host) + offsetof(HostSection, commandSeq)) % 8U == 0U,
              "host.commandSeq 必须 8 字节对齐。");
static_assert((offsetof(SharedStateV1, engine) + offsetof(EngineSection, commandAckSeq)) % 8U == 0U,
              "engine.commandAckSeq 必须 8 字节对齐。");
static_assert((offsetof(SharedStateV1, engine) + offsetof(EngineSection, statusSeq)) % 8U == 0U,
              "engine.statusSeq 必须 8 字节对齐。");

} // namespace gp::contracts::ipc
