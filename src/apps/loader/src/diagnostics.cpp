#include <gp/base/core/strings.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/xaml/rule_engine.h>

#include "services_setup.h"

#include <filesystem>
#include <nlohmann/json.hpp>

namespace gp::apps::loader
{
std::string DiagnosticDetails(const engine::runtime::ServiceRegistry& services)
{
    using namespace engine;
    using Json = nlohmann::json;
    using base::core::WideToUtf8;
    Json details = {{"hooks", nullptr}, {"xaml", nullptr}, {"shellState", nullptr}};
    if (const auto* hooks = services.Get<hook::HookRegistry>())
    {
        auto& entries = details["hooks"] = Json::array();
        for (const auto& item : hooks->Snapshot())
        {
            // 只记录模块相对偏移，不导出绝对地址和完整目录。
            entries.push_back({{"group", item.group},
                               {"name", item.name},
                               {"module", WideToUtf8(std::filesystem::path(item.module).filename().native())},
                               {"offset", item.offset}});
        }
    }
    if (auto* host = services.Get<xaml::XamlHost>())
        details["xaml"]["roots"] = host->Mirror().Roots().size();
    if (const auto* rules = services.Get<xaml::RuleEngine>())
    {
        auto& entries = details["xaml"]["rules"] = Json::array();
        for (const auto& rule : rules->AllHitCounts())
            entries.push_back({{"owner", rule.owner}, {"id", WideToUtf8(rule.id)}, {"hits", rule.hits}});
    }
    if (const auto* source = services.Get<shell::ShellStateSource>())
    {
        const auto& state = source->Current();
        details["shellState"]["sequence"] = state.sequence;
        auto& monitors = details["shellState"]["monitors"] = Json::array();
        for (const auto& m : state.monitors)
        {
            monitors.push_back({{"hasMaximizedWindow", m.hasMaximizedWindow},
                                {"startOpen", m.startOpen},
                                {"searchOpen", m.searchOpen},
                                {"taskViewOpen", m.taskViewOpen},
                                {"hasFullscreenWindow", m.hasFullscreenWindow}});
        }
    }
    return details.dump();
}
} // namespace gp::apps::loader
