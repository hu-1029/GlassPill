#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/symbols/symbol_resolver.h>
#include <gp/engine/xaml/rule_engine.h>
#include <gp/engine/xaml/xaml_host.h>

#include "services_setup.h"

#include <gtest/gtest.h>

namespace
{
TEST(LoaderServices, FailedShellStartLeavesOnlyModuleNotifications)
{
    using namespace gp::engine;
    runtime::EngineThread thread;
    ASSERT_EQ(S_OK, thread.Start());
    ASSERT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            auto active = std::make_shared<shell::ShellStateSource>();
                            ASSERT_EQ(S_OK, active->Start(thread));
                            const auto subscribe = gp::apps::loader::MakeTaskbarSubscription(S_OK, active);
                            ASSERT_TRUE(subscribe);
                            EXPECT_TRUE(subscribe([] {}));

                            // 同一 STA 上第二个事件源无法启动，宿主仍可等待 XAML 模块。
                            auto duplicate = std::make_shared<shell::ShellStateSource>();
                            const auto started = duplicate->Start(thread);
                            ASSERT_TRUE(FAILED(started));
                            EXPECT_FALSE(gp::apps::loader::MakeTaskbarSubscription(started, duplicate));
                            runtime::ServiceRegistry services;
                            gp::apps::loader::RegisterEngineServices(services, thread);
                            EXPECT_FALSE(services.Contains<shell::ShellStateSource>());
                            EXPECT_TRUE(services.Contains<xaml::XamlHost>());
                            EXPECT_TRUE(services.Contains<xaml::RuleEngine>());
                        },
                        5000));
    EXPECT_EQ(S_OK, thread.Stop(5000));
}

TEST(LoaderServices, RegistersAndClearsOnEngineThreadWithoutLoadingXaml)
{
    using namespace gp::engine;
    runtime::EngineThread thread;
    ASSERT_EQ(S_OK, thread.Start());
    const auto cycle = [&] {
        runtime::ServiceRegistry services;
        gp::apps::loader::RegisterEngineServices(services, thread);
        EXPECT_TRUE(services.Contains<hook::HookRegistry>());
        EXPECT_TRUE(services.Contains<symbols::SymbolResolver>());
        EXPECT_TRUE(services.Contains<shell::ShellStateSource>());
        EXPECT_TRUE(services.Contains<xaml::XamlHost>());
        EXPECT_TRUE(services.Contains<xaml::RuleEngine>());
        EXPECT_EQ(nullptr, ::GetModuleHandleW(L"Windows.UI.Xaml.dll"));
        services.Clear();
        EXPECT_EQ(0U, services.Size());
    };
    ASSERT_EQ(S_OK, thread.InvokeSync(cycle, 5000));
    // 再次注册可验证首轮确实撤销了线程独占的 Shell 事件源。
    ASSERT_EQ(S_OK, thread.InvokeSync(cycle, 5000));
    EXPECT_EQ(S_OK, thread.Stop(5000));
}
} // namespace
