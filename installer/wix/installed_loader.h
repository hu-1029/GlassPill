#pragma once

#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>

#include <string>

namespace gp::installer
{
// 升级准备时读取上一个产品的注册。只传文件名，提权动作重新检查并从系统目录拼接路径。
inline std::wstring InstalledLoaderName(const std::wstring& directory)
{
    namespace reg = services::registration;
    const auto status = reg::QueryRegistration({});
    if (status)
    {
        const auto& path = status.Value().registeredDllPath;
        const auto name = path.substr(path.find_last_of(L"\\/") + 1);
        if (reg::IsLoaderFileName(name) && base::core::EqualsIgnoreCase(base::os::JoinPath(directory, name), path))
        {
            return name;
        }
    }
    const auto expected = reg::ResolveLoaderPath(directory);
    return expected.empty() ? contracts::ids::kLoaderDllName : expected.substr(expected.find_last_of(L"\\/") + 1);
}
} // namespace gp::installer
