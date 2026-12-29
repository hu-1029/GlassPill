#include "normalize.h"

#include <gtest/gtest.h>

#include <chrono>
#include <semaphore>
#include <string>
#include <thread>

namespace
{
using namespace gp::services::displays;
using namespace gp::contracts::ipc;
using gp::contracts::settings::ProbeOutcome;
using namespace std::chrono_literals;

DisplaySnapshot Pair(DisplayEpoch epoch = {21, 1}) noexcept
{
    DisplaySnapshot s{};
    s.epoch = epoch;
    s.status = S_OK;
    s.build = 22631;
    s.revision = 100;
    s.architecture = IMAGE_FILE_MACHINE_AMD64;
    s.count = 2;
    s.targets[0] = {101, {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 96, 0, 60000, 1001, 1, S_OK, L"SCREENA"};
    s.targets[1] = {102, {-1080, -200, 0, 1720}, {-1080, -200, 0, 1660}, 144, 90, 120, 1, 0, S_OK, L"SCREENB"};
    return s;
}

TEST(Displays, SameModelSerialIsStableAndBadEdidIsNeverAKey)
{
    std::array<uint8_t, 128> data{0, 255, 255, 255, 255, 255, 255, 0, 12, 34, 56, 78, 1};
    auto seal = [&] {
        data.back() = 0;
        unsigned sum = 0;
        for (auto b : data)
            sum += b;
        data.back() = static_cast<uint8_t>(0U - sum);
    };
    seal();
    auto first = detail::DeviceKey(data);
    ASSERT_TRUE(first);
    data[12] = 2;
    EXPECT_EQ(detail::DeviceKey(data).Error(), HRESULT_FROM_WIN32(ERROR_CRC));
    seal();
    auto second = detail::DeviceKey(data);
    ASSERT_TRUE(second);
    EXPECT_NE(first.Value(), second.Value());
    data[12] = 1;
    seal();
    EXPECT_EQ(first.Value(), detail::DeviceKey(data).Value());
    data[12] = 0;
    seal();
    EXPECT_EQ(detail::DeviceKey(data).Error(), kDisplayUnsupported);
    EXPECT_FALSE(detail::DeviceKey({}));
}

TEST(Displays, CloneAndDuplicateIdentityFallBackToGlobalEvenAfterUnplug)
{
    std::set<uint64_t> conflicts;
    auto s = Pair();
    std::swap(s.targets[0], s.targets[1]);
    ASSERT_EQ(detail::Normalize(s, conflicts), S_OK);
    EXPECT_EQ(s.targets[0].key, 102U);
    EXPECT_EQ(Inspect(s, s.epoch, Capability::Binding).Value().outcome, ProbeOutcome::Verified);
    s.targets[1] = s.targets[0];
    s.targets[1].source[0] = L's';
    s.targets[1].key = 101;
    s.targets[0].primary = s.targets[1].primary = 1;
    ASSERT_EQ(detail::Normalize(s, conflicts), S_OK);
    EXPECT_EQ(s.targets[0].key, 0U);
    EXPECT_EQ(s.targets[1].key, 0U);
    EXPECT_EQ(Inspect(s, s.epoch, Capability::Binding).Value().outcome, ProbeOutcome::Unsupported);
    EXPECT_EQ(Inspect(s, s.epoch, Capability::Topology).Value().outcome, ProbeOutcome::Verified);
    s = Pair();
    s.targets[1].key = s.targets[0].key;
    ASSERT_EQ(detail::Normalize(s, conflicts), S_OK);
    EXPECT_EQ(s.targets[0].key, 0U);
    EXPECT_EQ(s.targets[1].key, 0U);
    s = Pair();
    s.count = 1;
    ASSERT_EQ(detail::Normalize(s, conflicts), S_OK);
    EXPECT_EQ(s.targets[0].key, 0U);
}

TEST(Displays, FailureAndRevisionAreBoundToCurrentProbe)
{
    auto s = Pair();
    s.targets[1].key = 0;
    s.targets[1].identity = E_ACCESSDENIED;
    const auto result = Inspect(s, s.epoch, Capability::Binding);
    ASSERT_TRUE(result);
    EXPECT_EQ(result.Value().outcome, ProbeOutcome::Failed);
    EXPECT_EQ(result.Value().status, E_ACCESSDENIED);
    EXPECT_EQ(result.Value().revision, 100U);
    ++s.revision;
    ++s.epoch.generation;
    EXPECT_EQ(Inspect(s, result.Value().epoch, Capability::Binding).Error(), kDisplayStale);
    EXPECT_EQ(Inspect(s, {22, 2}, Capability::Topology).Error(), kDisplayStale);
    s.status = kDisplayUnsupported;
    EXPECT_EQ(Inspect(s, s.epoch, Capability::Topology).Value().outcome, ProbeOutcome::Unsupported);
    s = Pair();
    s.targets[1].refreshDenominator = 0;
    EXPECT_EQ(ValidateDisplays(s), E_INVALIDARG);
    s = Pair();
    s.targets[1].source[31] = L'X';
    EXPECT_EQ(ValidateDisplays(s), E_INVALIDARG);
}

std::binary_semaphore started{0}, releaseFirst{0};
DisplaySnapshot Replay(DisplayEpoch epoch) noexcept
{
    auto sample = Pair(epoch);
    if (epoch.generation == 1)
    {
        started.release();
        (void)releaseFirst.try_acquire_for(5s);
    }
    if (epoch.generation == 2)
        sample.status = E_ACCESSDENIED;
    if (epoch.generation == 3)
        std::swap(sample.targets[0], sample.targets[1]);
    return sample;
}

TEST(Displays, DiscardLateCallbackRevokeFailureReconnectAndStop)
{
    const auto name = L"Local\\GlassPill.Test.Displays." + std::to_wstring(GetCurrentProcessId());
    Publisher publisher;
    EXPECT_EQ(publisher.Start(0, Replay, name), E_INVALIDARG);
    ASSERT_EQ(publisher.Start(21, Replay, name), S_OK);
    ASSERT_TRUE(started.try_acquire_for(5s));
    auto reader = DisplaySection::OpenExisting(name, kDisplayMagic, kDisplayVersion);
    ASSERT_TRUE(reader);
    auto read = [&] {
        DisplaySnapshot sample{};
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        do
        {
            if (reader.Value().Get()->TryRead(sample) && sample.status != E_PENDING)
                return sample;
            std::this_thread::sleep_for(1ms);
        } while (std::chrono::steady_clock::now() < deadline);
        return sample;
    };
    publisher.Refresh();
    auto pending = reader.Value().Get()->Read();
    EXPECT_EQ(pending.status, E_PENDING);
    EXPECT_EQ(pending.epoch.generation, 2U);
    releaseFirst.release();
    auto failed = read();
    EXPECT_EQ(failed.status, E_ACCESSDENIED);
    EXPECT_EQ(failed.count, 0U);
    EXPECT_EQ(failed.targets[0].key, 0U);
    publisher.Refresh();
    auto restored = read();
    ASSERT_EQ(ValidateDisplays(restored), S_OK);
    EXPECT_EQ(restored.epoch.generation, 3U);
    EXPECT_EQ(restored.targets[0].key, 102U);
    EXPECT_EQ(restored.targets[1].key, 101U);
    publisher.Stop();
    publisher.Stop();
    auto stopped = read();
    EXPECT_EQ(stopped.status, HRESULT_FROM_WIN32(ERROR_CANCELLED));
    EXPECT_EQ(stopped.count, 0U);
    ASSERT_EQ(publisher.Start(21, Replay, name), S_OK);
    auto restarted = read();
    ASSERT_EQ(ValidateDisplays(restarted), S_OK);
    EXPECT_GT(restarted.epoch.generation, stopped.epoch.generation);
    EXPECT_EQ(Inspect(restarted, restored.epoch, Capability::Binding).Error(), kDisplayStale);
    EXPECT_EQ(Inspect(restarted, {21, 1}, Capability::Binding).Error(), kDisplayStale);
}
} // namespace
