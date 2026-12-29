#include <gp/contracts/ipc/display_snapshot.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
using namespace gp::contracts::ipc;

TEST(DisplaySnapshot, PhysicalLogicalRoundTripIncludesWorkEdges)
{
    DisplayTarget screen{};
    for (const uint32_t dpi : {96U, 144U, 192U})
    {
        screen.dpi = dpi;
        for (const auto bounds :
             {DisplayRect{-1080, -360, 0, 1560}, DisplayRect{0, 0, 2560, 1440}, DisplayRect{2560, -2160, 6400, 0}})
        {
            screen.bounds = bounds;
            screen.work = {bounds.left + 47, bounds.top + 1, bounds.right, bounds.bottom - 65};
            const auto origin = ToLogical(screen, {bounds.left, bounds.top});
            ASSERT_TRUE(origin);
            EXPECT_EQ(origin.Value().x, 0.0);
            EXPECT_EQ(origin.Value().y, 0.0);
            auto scaled = ToLogical(screen, {bounds.left + static_cast<int32_t>(dpi), bounds.top});
            ASSERT_TRUE(scaled);
            EXPECT_EQ(scaled.Value().x, 96.0);
            for (auto area : {screen.bounds, screen.work})
            {
                for (auto x : {area.left, area.left + 1, area.right - 1, area.right})
                    for (auto y : {area.top, area.top + 1, area.bottom - 1, area.bottom})
                    {
                        auto logical = ToLogical(screen, {x, y});
                        ASSERT_TRUE(logical);
                        auto back = ToPhysical(screen, logical.Value());
                        ASSERT_TRUE(back);
                        EXPECT_EQ(back.Value(), (DisplayPoint{x, y}));
                    }
            }
        }
    }
}

TEST(DisplaySnapshot, RejectsBadScaleInvalidAreasOverflowAndFutureSchema)
{
    DisplaySnapshot s{};
    auto& t = s.targets[0];
    t.work = t.bounds = {INT32_MIN, 0, INT32_MAX, 1080};
    EXPECT_FALSE(ToLogical(t, {}));
    t.dpi = 144;
    auto wide = ToLogical(t, {INT32_MAX, 0});
    ASSERT_TRUE(wide);
    EXPECT_EQ(ToPhysical(t, wide.Value()).Value().x, INT32_MAX);
    EXPECT_FALSE(ToPhysical(t, {std::numeric_limits<double>::quiet_NaN(), 0}));
    EXPECT_FALSE(ToPhysical(t, {0, 1e40}));
    t.work.top = -1;
    EXPECT_FALSE(ToLogical(t, {}));
    ++s.version;
    EXPECT_EQ(ValidateDisplays(s), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    s.version = kDisplayVersion;
    s.status = S_OK;
    s.count = 33;
    EXPECT_EQ(ValidateDisplays(s), E_INVALIDARG);
}
} // namespace
