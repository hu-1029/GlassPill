#pragma once

// 宿主 <-> 引擎跨进程事件驱动通信协议与版本协商规则（仅注释与 constexpr 规则，无运行期代码）。
//
// ===========================================================================
// 1. 核心原则：全事件驱动、单写者分区隔离、零心跳轮询
// ===========================================================================
// - 写入权限隔离：
//   * HostSection 仅允许宿主进程（GlassPill.exe）写入，引擎只读；
//   * EngineSection 仅允许 explorer 内引擎（GlassLoader.dll）写入，宿主与设置中心只读。
// - 引擎存活判定：
//   * 宿主通过持有并等待目标 explorer.exe 进程句柄（WAIT_OBJECT_0）判断引擎退出，
//     绝不采用定时心跳包或轮询计数，空闲桌面 CPU 占用保持 0.00%。
//
// ===========================================================================
// 2. SeqLock 无锁读写语义（兼容 x64 与 ARM64 弱内存序）
// ===========================================================================
// - HostSection 以 host.commandSeq 作为序列号；EngineSection 以 engine.statusSeq 作为序列号。
// - 写者更新整个 section 时遵循奇偶双递增规则：
//   1) 写前将序列号原子加一（由偶数变为奇数）并执行 acq_rel 内存屏障（ARM64 DMB ISH）；
//   2) 写入本 section 内全部待更新字段；
//   3) 写后将序列号以 release 语义再加一（由奇数变为下一偶数，总增量 +2）。
// - 读者采样整个 section 时遵循一致快照重试规则：
//   1) acquire 读取 seq1；若为奇数则退避重试；
//   2) 拷贝整个 section 快照；
//   3) 执行 acquire 内存屏障后读取 seq2；当且仅当 seq1 == seq2 时快照一致；
//   4) 最多重试 kSeqLockMaxReadRetries 次，防止写者异常崩溃在奇数态时读者死锁。
//
// ===========================================================================
// 3. 交互时序
// ===========================================================================
// [A] 宿主下发命令（Host -> Engine）：
//     1) 宿主按 seqlock 语义开始写入 HostSection（host.commandSeq 加一为奇数）；
//     2) 写入 host.command（以及必要的 hostPid / hostVersion）；
//     3) 宿主按 seqlock 语义完成写入（host.commandSeq 加一为新偶数，发布新命令序号）；
//     4) 触发命名事件 Set(contracts::ids::kEngineCommandEvent)。
//
// [B] 引擎响应命令（Engine -> Host）：
//     1) 引擎线程池等待 kEngineCommandEvent 唤醒；
//     2) 按 seqlock 语义读取 HostSection 快照，检查 host.commandSeq > engine.commandAckSeq；
//     3) 将 host.command 投递到引擎线程执行；
//     4) 执行完成后按 seqlock 语义更新 EngineSection：写入 engine.commandAckSeq = host.commandSeq
//        以及最新状态/错误码，递增 engine.statusSeq（奇 -> 偶）；
//     5) 触发命名事件 Set(contracts::ids::kEngineStatusEvent)。
//
// [C] 引擎主动上报状态变化（Engine -> Host / Settings）：
//     1) 引擎按 seqlock 语义更新 EngineSection（status、safeModeReason、features 等）；
//     2) 递增 engine.statusSeq（奇 -> 偶）；
//     3) 触发命名事件 Set(contracts::ids::kEngineStatusEvent)。
//
// ===========================================================================
// 4. 版本协商规则（跨版本升级共存）
// ===========================================================================
// - OpenExisting 打开共享状态遇到 HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) 时：
//   * 若本地协议版本号 > 远端现有版本号（新版本一方）：
//     由新版本一方负责关闭旧句柄并重建新版本共享状态段；
//   * 若本地协议版本号 < 远端现有版本号（旧版本一方）：
//     旧版本一方不得覆盖或强写共享内存，立即降级为「不通信」模式并记录 Warn 级别日志，
//     保证既有进程平稳运行直至用户完成重启切换。

#include <cstdint>

namespace gp::contracts::ipc
{

/// 读取端在 seqlock 校验失败时的最大自旋重试次数上限（防止写者崩溃在奇数态导致死循环）。
inline constexpr uint32_t kSeqLockMaxReadRetries = 1000U;

/// 每次完整 seqlock 发布引起的序列号净增量（写前 +1 变奇数，写后 +1 变偶数）。
inline constexpr uint64_t kSeqLockPublishIncrement = 2U;

/// 共享状态协议版本协商结果动作。
enum class VersionNegotiationAction : uint32_t
{
    Compatible = 0U,
    RebuildSharedState = 1U,
    DegradeToNoIpc = 2U,
};

/// 判断给定 seqlock 序列号是否处于写者正在更新的奇数状态；永不失败。
[[nodiscard]] constexpr bool IsSeqWriteInProgress(uint64_t seq) noexcept
{
    return (seq & 1ULL) != 0ULL;
}

/// 判断前后两次采样的 seqlock 序列号是否构成稳定一致快照（均为同一偶数）；永不失败。
[[nodiscard]] constexpr bool IsSeqSnapshotConsistent(uint64_t seqBefore, uint64_t seqAfter) noexcept
{
    return !IsSeqWriteInProgress(seqBefore) && seqBefore == seqAfter;
}

/// 根据本地协议版本与共享内存头部版本决定版本协商处理动作；永不失败。
[[nodiscard]] constexpr VersionNegotiationAction NegotiateProtocolVersion(uint32_t localVersion,
                                                                          uint32_t existingVersion) noexcept
{
    if (localVersion == existingVersion)
    {
        return VersionNegotiationAction::Compatible;
    }
    if (localVersion > existingVersion)
    {
        return VersionNegotiationAction::RebuildSharedState;
    }
    return VersionNegotiationAction::DegradeToNoIpc;
}

} // namespace gp::contracts::ipc
