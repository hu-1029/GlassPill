#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/symbols/symbol_resolver.h>
#include <gp/engine/xaml/rule_engine.h>
#include <gp/engine/xaml/xaml_host.h>

#include "services_setup.h"

#include <gtest/gtest.h>

namespace
{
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
