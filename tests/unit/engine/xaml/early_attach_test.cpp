#include "early_attach.h"

#include <gtest/gtest.h>

#include <cwchar>
#include <utility>
#include <winstring.h>

namespace
{
using gp::engine::xaml::detail::EarlyAttach;
constexpr wchar_t kHost[] = L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource";

HRESULT WINAPI FakeOriginal(HSTRING, REFIID, void** factory)
{
    *factory = nullptr;
    return S_OK;
}

struct FakeRegistry
{
    int attempts = 0;
    int removes = 0;
    bool missing = false;
    decltype(&::RoGetActivationFactory) replacement = nullptr;

    HRESULT Install(const gp::engine::hook::IatHookSpec& spec)
    {
        ++attempts;
        EXPECT_EQ("RoGetActivationFactory", spec.funcName);
        EXPECT_NE(nullptr, spec.module);
        if (missing)
        {
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }
        replacement = reinterpret_cast<decltype(replacement)>(spec.replacement);
        *spec.outOriginal = reinterpret_cast<void*>(&FakeOriginal);
        return S_OK;
    }

    void Activate(const wchar_t* name) const
    {
        HSTRING_HEADER header{};
        HSTRING className = nullptr;
        ASSERT_EQ(S_OK, ::WindowsCreateStringReference(name, static_cast<UINT32>(wcslen(name)), &header, &className));
        ASSERT_NE(nullptr, replacement);
        void* output = &header;
        EXPECT_EQ(S_OK, replacement(className, __uuidof(IUnknown), &output));
        EXPECT_EQ(nullptr, output);
    }
};

class EarlyAttachTest : public testing::Test
{
  protected:
    FakeRegistry hooks;
    int calls = 0;
    int wakes = 0;
    HRESULT result = S_OK;
    std::shared_ptr<EarlyAttach> early =
        std::make_shared<EarlyAttach>([this](const auto& spec) { return hooks.Install(spec); },
                                      [this] {
                                          ++hooks.removes;
                                          return S_OK;
                                      },
                                      [this] {
                                          ++calls;
                                          hooks.Activate(kHost);
                                          return result;
                                      },
                                      [this] { ++wakes; });

    HRESULT NotifyModule()
    {
        // 借测试程序自身作为模块令牌，不加载 XAML，也不修改实际导入表。
        wil::unique_hmodule module;
        EXPECT_TRUE(::GetModuleHandleExW(0, nullptr, module.put()));
        return early->OnModule(std::move(module));
    }

    void TearDown() override
    {
        early->Stop();
    }
};

TEST_F(EarlyAttachTest, WaitsForModuleMatchesOnlyHostAndDisarmsBeforeCleanup)
{
    EXPECT_EQ(E_PENDING, early->OnModule({}));
    EXPECT_EQ(0, hooks.attempts);
    ASSERT_EQ(E_PENDING, NotifyModule());
    EXPECT_EQ(E_PENDING, NotifyModule());
    EXPECT_EQ(1, hooks.attempts);
    hooks.Activate(L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSourceExtra");
    EXPECT_EQ(0, calls);
    hooks.Activate(kHost);
    hooks.Activate(kHost);
    EXPECT_EQ(1, calls);
    EXPECT_EQ(1, wakes);
    EXPECT_EQ(0, hooks.removes);
    EXPECT_EQ(S_OK, early->Poll(false));
    early->Stop();
    EXPECT_EQ(1, hooks.removes);
    hooks.Activate(kHost);
    EXPECT_EQ(1, calls);
}

TEST_F(EarlyAttachTest, MissingImportFallsBackWithoutUninstallingAnotherGroup)
{
    hooks.missing = true;
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND), NotifyModule());
    EXPECT_GE(hooks.attempts, 1);
    EXPECT_EQ(0, hooks.removes);
    EXPECT_EQ(0, calls);
}

TEST_F(EarlyAttachTest, FailedAttachStillReleasesHookAndRequestsFallback)
{
    result = E_FAIL;
    ASSERT_EQ(E_PENDING, NotifyModule());
    hooks.Activate(kHost);
    EXPECT_EQ(1, wakes);
    EXPECT_TRUE(FAILED(early->Poll(false)));
    EXPECT_EQ(1, hooks.removes);
}

TEST_F(EarlyAttachTest, NoActivationTimesOutAndLateCallsPassThrough)
{
    ASSERT_EQ(E_PENDING, NotifyModule());
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), early->Poll(true));
    EXPECT_EQ(1, hooks.removes);
    hooks.Activate(kHost);
    EXPECT_EQ(0, calls);
}

TEST_F(EarlyAttachTest, StopCancelsArmedHook)
{
    ASSERT_EQ(E_PENDING, NotifyModule());
    early->Stop();
    hooks.Activate(kHost);
    EXPECT_EQ(0, calls);
    EXPECT_EQ(0, wakes);
    EXPECT_EQ(1, hooks.removes);
}
} // namespace
