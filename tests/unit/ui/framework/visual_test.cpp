#include <gp/contracts/settings/visual_spec.h>
#include <gp/ui/framework/dpi.h>
#include <gp/ui/framework/visual.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <dxgi.h>
#include <string>

namespace
{
using namespace gp::ui::framework;
namespace math = gp::base::math;
namespace settings = gp::contracts::settings;
constexpr math::Frame kStart{{-108.25, 3.5, 15.25, 47, 6}, 0xFF000000U};
constexpr math::Frame kEnd{{35.75, -25, 250.25, 61.25, 16}, 0xFFABCDEFU};

TEST(WindowVisual, BothAdaptersMatchPhysicalEdgesAndHitGeometry)
{
    constexpr uint64_t start = 1000000000000ULL;
    for (const auto decay : {0U, 6U, 32U})
    {
        settings::VisualSpec spec;
        spec.decay = decay;
        spec.tintArgb = kEnd.argb;
        spec.radius256 = 4096;
        ASSERT_EQ(settings::ValidateVisualSpec(spec), S_OK);
        // 独立实例模拟系统合成与用户窗口各自持有的状态，只传数值。
        math::Transition pixels(kStart), window(kStart);
        auto target = kEnd;
        target.argb = spec.tintArgb;
        target.bounds.radius = spec.radius256 / 256.0;
        ASSERT_TRUE(pixels.Retarget(start, target, spec.durationUs, spec.decay));
        ASSERT_TRUE(window.Retarget(start, target, spec.durationUs, spec.decay));
        for (const auto elapsed : {0U, 1U, 4167U, 8333U, 75000U, 149999U, 150000U, 160000U})
        {
            const auto time = start + elapsed;
            const auto frame = SampleWindow(window, time);
            ASSERT_TRUE(frame.Ok());
            const auto& value = frame.Value();
            const auto& box = value.bounds;
            EXPECT_TRUE(value.Contains({box.x + box.width / 2, box.y + box.height / 2}));
            EXPECT_FALSE(value.Contains({box.x, box.y}));
            EXPECT_FALSE(value.Contains({box.x + box.width, box.y + box.height / 2}));
            for (const Dpi dpi : {Dpi{96}, Dpi{120}, Dpi{144}, Dpi{192}, Dpi{288}})
            {
                math::PixelFrame converted;
                ASSERT_TRUE(math::SamplePixels(pixels, time, dpi.Scale(), converted));
                EXPECT_LE(std::abs(dpi.ToPixels(box.x) - converted.left), 1);
                EXPECT_LE(std::abs(dpi.ToPixels(box.y) - converted.top), 1);
                EXPECT_LE(std::abs(dpi.ToPixels(box.x + box.width) - converted.right), 1);
                EXPECT_LE(std::abs(dpi.ToPixels(box.y + box.height) - converted.bottom), 1);
                EXPECT_LE(std::abs(dpi.ToPixels(value.radius) - converted.radius), 1);
                EXPECT_EQ(converted.abgr,
                          gp::base::config::ColorToArgb(Color{value.tint.b, value.tint.g, value.tint.r, value.tint.a}));
                if (elapsed == 0 || elapsed >= spec.durationUs)
                {
                    const auto& expected = elapsed == 0 ? kStart : kEnd;
                    EXPECT_EQ(converted.left, std::lround(expected.bounds.left * dpi.Scale()));
                    EXPECT_EQ(converted.bottom, std::lround(expected.bounds.bottom * dpi.Scale()));
                }
            }
        }
    }
}

TEST(WindowVisual, ReverseStopAndReducedMotionKeepAdaptersInSync)
{
    math::Transition pixels(kStart), window(kStart);
    for (auto* timeline : {&pixels, &window})
    {
        ASSERT_TRUE(timeline->Retarget(0, kEnd, 150000, 6));
        const auto current = timeline->Sample(40000);
        ASSERT_TRUE(timeline->Retarget(40000, kStart, 150000, 6));
        EXPECT_EQ(timeline->Sample(40000), current);
        ASSERT_TRUE(timeline->Stop(50000));
        EXPECT_FALSE(timeline->Active(50000));
        EXPECT_EQ(timeline->Sample(50000), timeline->Sample(250000));
    }
    math::PixelFrame frame;
    ASSERT_TRUE(math::SamplePixels(pixels, 250000, 2, frame));
    const auto frozen = SampleWindow(window, 250000);
    ASSERT_TRUE(frozen.Ok());
    EXPECT_EQ(frame.left, Dpi{192}.ToPixels(frozen.Value().bounds.x));
    settings::VisualPolicy policy;
    policy.reduceMotion = true;
    const auto plan = settings::ResolveVisualSpec({}, policy, {6, 22621, 1, 64, 1, 1, 0}, {});
    ASSERT_TRUE(plan.Ok());
    ASSERT_TRUE(window.Retarget(300000, kStart, plan.Value().effective.durationUs, 0));
    EXPECT_EQ(window.Sample(300000), kStart);
    EXPECT_FALSE(window.Active(300000));
}

// 独立内存画布保留已呈现的像素。设备重建前检查每个像素，不依赖驱动或桌面。
class TestSurface final : public VisualSurface
{
  public:
    HRESULT Present(const WindowFrame& frame) noexcept override
    {
        events.push_back('P');
        if (failures)
        {
            --failures;
            return failure;
        }
        buffer.fill(gp::base::config::ColorToArgb(frame.tint));
        return S_OK;
    }
    void ReleaseDevice() noexcept override
    {
        events.push_back('X');
    }
    HRESULT PresentSolid(const WindowFrame& frame) noexcept override
    {
        events.push_back('S');
        if (FAILED(solidResult))
            return solidResult;
        buffer.fill(gp::base::config::ColorToArgb(frame.tint));
        return S_OK;
    }
    HRESULT Rebuild() noexcept override
    {
        events.push_back('R');
        for (const auto argb : buffer)
            if ((argb >> 24) != 255)
                return E_UNEXPECTED;
        return rebuildResult;
    }
    std::array<uint32_t, 64> buffer{};
    std::string events;
    unsigned failures = 1;
    HRESULT failure = DXGI_ERROR_DEVICE_REMOVED;
    HRESULT rebuildResult = S_OK;
    HRESULT solidResult = S_OK;
};

TEST(WindowVisual, DeviceLossDrawsSolidBeforeSingleRebuildAndFreezesMotion)
{
    TestSurface surface;
    VisualPresenter presenter;
    math::Transition motion({kStart.bounds, 0x33112233U});
    ASSERT_TRUE(motion.Retarget(0, kEnd, 100, 0));
    const auto current = motion.Sample(20);
    EXPECT_EQ(presenter.Present(surface, motion, 20), S_OK);
    EXPECT_EQ(surface.events, "PXSRP");
    EXPECT_FALSE(motion.Active(20));
    EXPECT_EQ(motion.Sample(1000), current);
    EXPECT_FALSE(presenter.StaticOnly());
    EXPECT_EQ(surface.buffer.front(), current.argb);
}

TEST(WindowVisual, RepeatFailureStaysSolidUntilDeviceReplacement)
{
    TestSurface surface;
    VisualPresenter presenter;
    math::Transition motion({kStart.bounds, 0x33112233U});
    surface.failures = 2;
    EXPECT_EQ(presenter.Present(surface, motion, 0), DXGI_ERROR_DEVICE_REMOVED);
    EXPECT_EQ(surface.events, "PXSRPXS");
    EXPECT_TRUE(presenter.StaticOnly());
    EXPECT_EQ(surface.buffer.front(), 0xFF112233U);
    EXPECT_EQ(presenter.Present(surface, motion, 1), S_FALSE);
    EXPECT_EQ(surface.events, "PXSRPXSS");
    presenter.DeviceReplaced();
    EXPECT_EQ(presenter.Present(surface, motion, 2), S_OK);
    EXPECT_EQ(surface.buffer.front(), 0x33112233U);
    EXPECT_FALSE(presenter.StaticOnly());
    surface.failures = 1;
    surface.rebuildResult = E_OUTOFMEMORY;
    EXPECT_EQ(presenter.Present(surface, motion, 3), E_OUTOFMEMORY);
    EXPECT_TRUE(presenter.StaticOnly());
    EXPECT_EQ(surface.buffer.front(), 0xFF112233U);
}

TEST(WindowVisual, InvalidGeometryOrdinaryErrorAndFailedFallbackNeverRebuild)
{
    TestSurface surface;
    VisualPresenter presenter;
    math::Transition invalid({{0, 0, -1, 2, 0}, 0});
    EXPECT_EQ(presenter.Present(surface, invalid, 0), E_INVALIDARG);
    EXPECT_TRUE(surface.events.empty());
    math::Transition motion(kStart);
    surface.failure = E_ACCESSDENIED;
    EXPECT_EQ(presenter.Present(surface, motion, 0), E_ACCESSDENIED);
    EXPECT_EQ(surface.events, "P");
    surface.failure = DXGI_ERROR_DEVICE_RESET;
    surface.failures = 1;
    surface.solidResult = E_FAIL;
    EXPECT_EQ(presenter.Present(surface, motion, 1), E_FAIL);
    EXPECT_EQ(surface.events, "PPXS");
    EXPECT_TRUE(presenter.StaticOnly());
}
} // namespace
