#include <gp/contracts/ids/ids.h>

#include "gate.h"

#include <gtest/gtest.h>

namespace gp::apps::loader
{
namespace
{
constexpr auto kShell = LoadPath::ShellServiceObject;
constexpr auto kInjected = LoadPath::Injected;
constexpr auto kMinimum = contracts::ids::kMinimumBuild;

TEST(LoaderGate, TestProcessIsRejectedBeforeShellDetection)
{
    Reason reason = Reason::Allowed;
    EXPECT_FALSE(ShouldActivate(kShell, &reason));
    EXPECT_EQ(Reason::NotExplorer, reason);
    EXPECT_FALSE(ShouldActivate(kInjected, nullptr));
}

TEST(LoaderGate, EitherOwnedWindowProvesShellIdentity)
{
    GateInputs inputs{42, 42, 99, L"explorer.exe /arg", kMinimum};
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kInjected, inputs));
    inputs.shellPid = 99;
    inputs.trayPid = 42;
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kShell, inputs));
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kInjected, inputs));
}

TEST(LoaderGate, ForeignOrUnresolvedWindowBlocksEarlyFallback)
{
    GateInputs inputs{42, 99, {}, L"explorer.exe", kMinimum};
    EXPECT_EQ(Reason::NotShell, EvaluateGate(kShell, inputs));
    inputs.shellPid.reset();
    inputs.trayPid = 99;
    EXPECT_EQ(Reason::NotShell, EvaluateGate(kShell, inputs));
    inputs.trayPid = 0;
    EXPECT_EQ(Reason::NotShell, EvaluateGate(kShell, inputs));
}

TEST(LoaderGate, OnlyBareEarlyShellServiceCanStartWithoutWindows)
{
    GateInputs inputs{42, {}, {}, L"\"C:\\Windows Folder\\explorer.exe\"  ", kMinimum};
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kShell, inputs));
    EXPECT_EQ(Reason::NotShell, EvaluateGate(kInjected, inputs));
    for (const auto* line : {L"explorer.exe /separate", L"explorer.exe \"C:\\A B\"", L"explorer.exe \"\"", L""})
    {
        inputs.commandLine = line;
        EXPECT_EQ(Reason::HasArguments, EvaluateGate(kShell, inputs));
    }
}

TEST(LoaderGate, BuildMustBeKnownAndAtLeastMinimum)
{
    GateInputs inputs{42, 42, {}, nullptr, {}};
    EXPECT_EQ(Reason::UnknownBuild, EvaluateGate(kShell, inputs));
    inputs.build = kMinimum - 1;
    EXPECT_EQ(Reason::UnsupportedBuild, EvaluateGate(kInjected, inputs));
    inputs.build = kMinimum;
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kInjected, inputs));
    inputs.build = kMinimum + 1;
    EXPECT_EQ(Reason::Allowed, EvaluateGate(kShell, inputs));
}
} // namespace
} // namespace gp::apps::loader
