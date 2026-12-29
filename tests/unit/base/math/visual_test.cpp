#include <gp/base/math/visual.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
using namespace gp::base::math;
constexpr Frame kFrom{{-100, 10, 20, 40, 3}, 0x00224466U};
constexpr Frame kTo{{100, 30, 320, 80, 8}, 0xFFABCDEFU};

TEST(VisualMath, TimeOriginClampingAndDamping)
{
    constexpr auto start = UINT64_MAX - 20;
    EXPECT_EQ(Progress(start - 1, start, 0), 0);
    EXPECT_EQ(Progress(start, start, 0), 1);
    EXPECT_EQ(Progress(start + 10, start, 20), 0.5);
    EXPECT_EQ(Progress(UINT64_MAX, start, 20), 1);
    EXPECT_EQ(Curve(0.5, 0), 0.875);
    EXPECT_NEAR(Curve(0.5, 6), (1 - 4 * std::exp(-3.0)) / (1 - 7 * std::exp(-6.0)), 1e-12);
    for (const auto decay : {0U, 1U, 6U, 32U})
    {
        double last = 0;
        for (int i = 0; i <= 1000; ++i)
        {
            const auto current = Curve(i / 1000.0, decay);
            EXPECT_GE(current, last);
            EXPECT_LE(current, 1.0);
            last = current;
        }
        EXPECT_EQ(last, 1);
    }
}

TEST(VisualMath, TransparentTintAndCompositionPacking)
{
    EXPECT_EQ(MixArgb(0x00FF0000U, 0xFF0000FFU, 0.5), 0x800000FFU);
    EXPECT_EQ(MixArgb(0xFF000000U, 0xFFFFFFFFU, 0.5), 0xFF808080U);
    EXPECT_EQ(MixArgb(0x00000000U, 0x00123456U, 0.5), 0U);
    Transition motion(kFrom);
    ASSERT_TRUE(motion.Retarget(0, kTo, 100, 0));
    PixelFrame frame;
    ASSERT_TRUE(SamplePixels(motion, 50, 1.5, frame));
    EXPECT_EQ(frame.left, 113);
    EXPECT_EQ(frame.top, 41);
    EXPECT_EQ(frame.abgr, 0xDFEFCDABU);
    ASSERT_TRUE(SamplePixels(motion, 100, 2, frame));
    EXPECT_EQ(frame.right, 640);
    EXPECT_EQ(frame.abgr, 0xFFEFCDABU);
}

TEST(VisualMath, ReverseInterruptAndIgnoreEarlierCommands)
{
    for (auto decay : {0U, 8U})
    {
        Transition motion(kFrom);
        ASSERT_TRUE(motion.Retarget(100, kTo, 200, decay));
        const auto halfway = motion.Sample(200);
        ASSERT_TRUE(motion.Retarget(200, kFrom, 200, decay));
        EXPECT_EQ(motion.Sample(200), halfway);
        EXPECT_FALSE(motion.Retarget(199, kTo, 0, decay));
        EXPECT_LT(motion.Sample(225).bounds.left, halfway.bounds.left);
        const auto stopped = motion.Sample(230);
        ASSERT_TRUE(motion.Stop(230));
        EXPECT_EQ(motion.Sample(400), stopped);
        EXPECT_FALSE(motion.Active(400));
        ASSERT_TRUE(motion.Retarget(500, kTo, 100, decay));
        EXPECT_EQ(motion.Sample(500), stopped);
        ASSERT_TRUE(motion.Retarget(550, kTo, 100, decay));
        EXPECT_EQ(motion.Sample(600), kTo);
        EXPECT_FALSE(motion.Active(600));
        ASSERT_TRUE(motion.Retarget(601, kFrom, 0, decay));
        EXPECT_EQ(motion.Sample(601), kFrom);
        EXPECT_FALSE(motion.Active(601));
    }
}

TEST(VisualMath, RoundedHitEdgesAndInvalidNumbers)
{
    const Box box{-10, -10, 10, 10, 40};
    EXPECT_EQ(box.Radius(), 10);
    EXPECT_FALSE(box.Contains(-9, -9));
    EXPECT_TRUE(box.Contains(-10, 0));
    EXPECT_TRUE(box.Contains(0, -10));
    EXPECT_FALSE(box.Contains(10, 0));
    EXPECT_FALSE(box.Contains(0, 10));
    EXPECT_FALSE(Box{}.Contains(0, 0));
    Transition motion(kFrom);
    Frame invalid = kTo;
    invalid.bounds.left = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(motion.Retarget(0, invalid, 1, 0));
    EXPECT_FALSE(motion.Retarget(0, kTo, 1, 33));
    PixelFrame frame{1};
    for (double scale : {0.0, -1.0, 1e12, std::numeric_limits<double>::infinity()})
        EXPECT_FALSE(SamplePixels(motion, 1, scale, frame));
    EXPECT_EQ(frame.left, 1);
    EXPECT_EQ(motion.Sample(1), kFrom);
}
} // namespace
