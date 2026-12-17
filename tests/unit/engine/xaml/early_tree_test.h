#pragma once

#include "fake_writer.h"
#include "tree_session.h"

namespace gp::engine::xaml::detail
{
// 真实宿主、规则引擎和早期会话共享同一棵树，仅替换需要 Win11 XAML 的属性写入器。
struct EarlyTreeTest
{
    EarlyTreeTest(runtime::EngineThread& thread, uint32_t build,
                  std::unique_ptr<test::FakeWriter> fake = std::make_unique<test::FakeWriter>())
        : host(std::make_shared<XamlHost>(thread)), writer(*fake), engine(*host, build, std::move(fake)),
          session(std::make_shared<TreeSession>(thread, std::shared_ptr<TreeState>(host, &host->State()), true))
    {
    }

    HRESULT Add(ElementHandle handle, std::wstring type, ElementHandle parent = 0, std::wstring name = {})
    {
        return session->Post(TreeChange::Kind::Add,
                             {handle, std::move(type), std::move(name), parent, {}, ::GetCurrentThreadId()}, {});
    }

    std::shared_ptr<XamlHost> host;
    test::FakeWriter& writer;
    RuleEngine engine;
    std::shared_ptr<TreeSession> session;
};
} // namespace gp::engine::xaml::detail
