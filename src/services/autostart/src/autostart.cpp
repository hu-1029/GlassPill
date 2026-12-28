#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/services/autostart/autostart.h>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <format>
#include <objbase.h>
#include <oleauto.h>
#include <sddl.h>
#include <string>
#include <string_view>
#include <taskschd.h>
#include <utility>
#include <vector>

namespace gp::services::autostart
{

namespace
{

using gp::base::core::EqualsIgnoreCase;
using gp::base::core::HResultFromLastError;
using gp::base::core::Trim;

constexpr bool IsNotFoundError(HRESULT hr) noexcept
{
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

class ScopedComInit
{
  public:
    ScopedComInit() noexcept = default;
    ScopedComInit(const ScopedComInit&) = delete;
    ScopedComInit& operator=(const ScopedComInit&) = delete;

    [[nodiscard]] HRESULT Initialize() noexcept
    {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE)
        {
            m_shouldUninitialize = true;
            return S_OK;
        }
        // 调用线程已按 STA 模式初始化 COM 时可直接复用当前套间，且不得反向调用 CoUninitialize。
        if (hr == RPC_E_CHANGED_MODE)
        {
            return S_OK;
        }
        return hr;
    }

    ~ScopedComInit() noexcept
    {
        if (m_shouldUninitialize)
        {
            ::CoUninitialize();
        }
    }

  private:
    bool m_shouldUninitialize = false;
};

VARIANT EmptyVariant() noexcept
{
    VARIANT value;
    ::VariantInit(&value);
    return value;
}

gp::Result<wil::unique_bstr> MakeBstr(std::wstring_view text) noexcept
{
    if (text.size() > static_cast<size_t>(UINT_MAX))
    {
        return gp::Fail(E_INVALIDARG);
    }
    wil::unique_bstr bstr(::SysAllocStringLen(text.empty() ? L"" : text.data(), static_cast<UINT>(text.size())));
    if (!bstr)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
    return gp::Ok(std::move(bstr));
}

gp::Result<std::wstring> QueryCurrentUserSid() noexcept
{
    wil::unique_handle token;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put()) == FALSE)
    {
        return gp::Fail(HResultFromLastError());
    }

    DWORD neededBytes = 0U;
    (void)::GetTokenInformation(token.get(), TokenUser, nullptr, 0U, &neededBytes);
    if (neededBytes == 0U)
    {
        return gp::Fail(HResultFromLastError());
    }

    try
    {
        std::vector<std::byte> buffer(static_cast<size_t>(neededBytes));
        if (::GetTokenInformation(token.get(), TokenUser, buffer.data(), neededBytes, &neededBytes) == FALSE)
        {
            return gp::Fail(HResultFromLastError());
        }

        const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        if (tokenUser->User.Sid == nullptr || ::IsValidSid(tokenUser->User.Sid) == FALSE)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_SID));
        }

        wil::unique_hlocal_string sidString;
        if (::ConvertSidToStringSidW(tokenUser->User.Sid, sidString.put()) == FALSE || sidString.get() == nullptr)
        {
            return gp::Fail(HResultFromLastError());
        }

        return gp::Ok(std::wstring(sidString.get()));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

std::wstring NormalizePathForCompare(std::wstring_view path)
{
    path = Trim(path);
    if (path.size() >= 2U && path.front() == L'"' && path.back() == L'"')
    {
        path.remove_prefix(1U);
        path.remove_suffix(1U);
        path = Trim(path);
    }
    if (path.empty())
    {
        return {};
    }

    std::wstring cleaned(path);
    for (wchar_t& ch : cleaned)
    {
        if (ch == L'/')
        {
            ch = L'\\';
        }
    }

    // GetFullPathNameW 仅作词法规范化，不要求目标文件已经存在于磁盘上。
    const DWORD required = ::GetFullPathNameW(cleaned.c_str(), 0U, nullptr, nullptr);
    if (required > 0U)
    {
        std::wstring full(static_cast<size_t>(required), L'\0');
        const DWORD written = ::GetFullPathNameW(cleaned.c_str(), required, full.data(), nullptr);
        if (written > 0U && written < required)
        {
            full.resize(static_cast<size_t>(written));
            cleaned = std::move(full);
        }
    }

    if (cleaned.size() >= 7U && cleaned.starts_with(L"\\\\?\\") && cleaned[5] == L':')
    {
        cleaned.erase(0U, 4U);
    }

    while (cleaned.size() > 3U && cleaned.back() == L'\\')
    {
        cleaned.pop_back();
    }
    return cleaned;
}

std::wstring ExtractParentDirectory(std::wstring_view path)
{
    const size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring_view::npos)
    {
        return {};
    }
    if (sep == 2U && path.size() >= 3U && path[1] == L':')
    {
        return std::wstring(path.substr(0U, 3U));
    }
    return std::wstring(path.substr(0U, sep));
}

std::wstring NormalizeFolderPath(std::wstring_view folderPath)
{
    std::wstring_view trimmed = Trim(folderPath);
    if (trimmed.empty())
    {
        return std::wstring(kDefaultTaskFolder);
    }

    std::wstring normalized;
    normalized.reserve(trimmed.size() + 1U);
    for (const wchar_t ch : trimmed)
    {
        const wchar_t slash = (ch == L'/') ? L'\\' : ch;
        if (slash == L'\\' && !normalized.empty() && normalized.back() == L'\\')
        {
            continue;
        }
        normalized.push_back(slash);
    }
    if (normalized.empty() || normalized.front() != L'\\')
    {
        normalized.insert(normalized.begin(), L'\\');
    }
    while (normalized.size() > 1U && normalized.back() == L'\\')
    {
        normalized.pop_back();
    }
    return normalized;
}

gp::Result<std::wstring> ResolveTaskName(std::wstring_view explicitName, std::wstring_view userSid) noexcept
{
    try
    {
        const std::wstring_view trimmed = Trim(explicitName);
        if (!trimmed.empty())
        {
            return gp::Ok(std::wstring(trimmed));
        }
        return gp::Ok(std::format(L"GlassPill Host ({})", userSid));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<wil::com_ptr_nothrow<ITaskService>> ConnectTaskService() noexcept
{
    wil::com_ptr_nothrow<ITaskService> service;
    HRESULT hr = ::CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(service.put()));
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }

    hr = service->Connect(EmptyVariant(), EmptyVariant(), EmptyVariant(), EmptyVariant());
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }

    return gp::Ok(std::move(service));
}

gp::Result<wil::com_ptr_nothrow<ITaskFolder>> OpenOrCreateTaskFolder(ITaskService* service,
                                                                     std::wstring_view folderPath,
                                                                     bool createIfMissing) noexcept
{
    auto bstrFolderRes = MakeBstr(folderPath);
    GP_RETURN_IF_FAILED_RESULT(bstrFolderRes);

    wil::com_ptr_nothrow<ITaskFolder> folder;
    HRESULT hr = service->GetFolder(bstrFolderRes.Value().get(), folder.put());
    if (SUCCEEDED(hr))
    {
        return gp::Ok(std::move(folder));
    }
    if (!createIfMissing || !IsNotFoundError(hr) || folderPath == L"\\")
    {
        return gp::Fail(hr);
    }

    auto bstrRootRes = MakeBstr(L"\\");
    GP_RETURN_IF_FAILED_RESULT(bstrRootRes);

    wil::com_ptr_nothrow<ITaskFolder> rootFolder;
    hr = service->GetFolder(bstrRootRes.Value().get(), rootFolder.put());
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }

    // CreateFolder 接收相对根文件夹的子路径（去除前导反斜杠）。
    std::wstring_view relativePath = folderPath;
    while (!relativePath.empty() && relativePath.front() == L'\\')
    {
        relativePath.remove_prefix(1U);
    }
    auto bstrRelativeRes = MakeBstr(relativePath);
    GP_RETURN_IF_FAILED_RESULT(bstrRelativeRes);

    hr = rootFolder->CreateFolder(bstrRelativeRes.Value().get(), EmptyVariant(), folder.put());
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
    {
        hr = service->GetFolder(bstrFolderRes.Value().get(), folder.put());
    }
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }

    return gp::Ok(std::move(folder));
}

} // namespace

HRESULT EnableAutostart(const AutostartOptions& options, const TaskTarget& target) noexcept
try
{
    const std::wstring normalizedExe = NormalizePathForCompare(options.exePath);
    if (normalizedExe.empty())
    {
        return E_INVALIDARG;
    }

    const auto userSidRes = QueryCurrentUserSid();
    if (userSidRes.Failed())
    {
        GP_LOG_ERROR("autostart", "failed to query current user SID: 0x{:08X}", static_cast<DWORD>(userSidRes.Error()));
        return userSidRes.Error();
    }
    const std::wstring& userSid = userSidRes.Value();

    const std::wstring folderPath = NormalizeFolderPath(target.folderPath);
    const auto taskNameRes = ResolveTaskName(target.taskName, userSid);
    RETURN_IF_FAILED(taskNameRes.Error());
    const std::wstring& taskName = taskNameRes.Value();

    ScopedComInit comInit;
    RETURN_IF_FAILED(comInit.Initialize());

    auto serviceRes = ConnectTaskService();
    if (serviceRes.Failed())
    {
        GP_LOG_ERROR("autostart", "failed to connect Task Scheduler service: 0x{:08X}",
                     static_cast<DWORD>(serviceRes.Error()));
        return serviceRes.Error();
    }
    auto service = std::move(serviceRes).Value();

    auto folderRes = OpenOrCreateTaskFolder(service.get(), folderPath, true);
    if (folderRes.Failed())
    {
        GP_LOG_ERROR("autostart", "failed to open/create task folder '{}': 0x{:08X}", folderPath,
                     static_cast<DWORD>(folderRes.Error()));
        return folderRes.Error();
    }
    auto folder = std::move(folderRes).Value();

    wil::com_ptr_nothrow<ITaskDefinition> taskDef;
    RETURN_IF_FAILED(service->NewTask(0U, taskDef.put()));

    // 1. 注册信息
    wil::com_ptr_nothrow<IRegistrationInfo> regInfo;
    RETURN_IF_FAILED(taskDef->get_RegistrationInfo(regInfo.put()));
    auto authorBstr = MakeBstr(L"GlassPill");
    RETURN_IF_FAILED(authorBstr.Error());
    RETURN_IF_FAILED(regInfo->put_Author(authorBstr.Value().get()));

    auto descBstr = MakeBstr(L"Start GlassPill host automatically at user logon.");
    RETURN_IF_FAILED(descBstr.Error());
    RETURN_IF_FAILED(regInfo->put_Description(descBstr.Value().get()));

    // 2. 主体：当前交互式用户、标准权限（不提权）
    wil::com_ptr_nothrow<IPrincipal> principal;
    RETURN_IF_FAILED(taskDef->get_Principal(principal.put()));
    auto userSidBstr = MakeBstr(userSid);
    RETURN_IF_FAILED(userSidBstr.Error());
    RETURN_IF_FAILED(principal->put_UserId(userSidBstr.Value().get()));
    RETURN_IF_FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN));
    RETURN_IF_FAILED(principal->put_RunLevel(TASK_RUNLEVEL_LUA));

    // 3. 设置：电池允许运行、不在空闲时停止、无限执行时间、忽略重复实例
    wil::com_ptr_nothrow<ITaskSettings> settings;
    RETURN_IF_FAILED(taskDef->get_Settings(settings.put()));
    // 登录时宿主需要及时响应桌面。4 对应普通交互进程，默认的 7 是后台优先级。
    RETURN_IF_FAILED(settings->put_Priority(4));
    RETURN_IF_FAILED(settings->put_Enabled(VARIANT_TRUE));
    RETURN_IF_FAILED(settings->put_AllowDemandStart(VARIANT_TRUE));
    RETURN_IF_FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE));
    RETURN_IF_FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE));
    RETURN_IF_FAILED(settings->put_RunOnlyIfIdle(VARIANT_FALSE));
    RETURN_IF_FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW));

    auto timeLimitBstr = MakeBstr(L"PT0S");
    RETURN_IF_FAILED(timeLimitBstr.Error());
    RETURN_IF_FAILED(settings->put_ExecutionTimeLimit(timeLimitBstr.Value().get()));

    wil::com_ptr_nothrow<IIdleSettings> idleSettings;
    RETURN_IF_FAILED(settings->get_IdleSettings(idleSettings.put()));
    RETURN_IF_FAILED(idleSettings->put_StopOnIdleEnd(VARIANT_FALSE));
    RETURN_IF_FAILED(idleSettings->put_RestartOnIdle(VARIANT_FALSE));

    // 4. 触发器：仅绑定当前用户 SID 的登录触发器，无需管理员权限即可注册
    wil::com_ptr_nothrow<ITriggerCollection> triggers;
    RETURN_IF_FAILED(taskDef->get_Triggers(triggers.put()));
    wil::com_ptr_nothrow<ITrigger> trigger;
    RETURN_IF_FAILED(triggers->Create(TASK_TRIGGER_LOGON, trigger.put()));
    wil::com_ptr_nothrow<ILogonTrigger> logonTrigger;
    RETURN_IF_FAILED(trigger.query_to(logonTrigger.put()));

    auto triggerIdBstr = MakeBstr(L"GlassPillLogonTrigger");
    RETURN_IF_FAILED(triggerIdBstr.Error());
    RETURN_IF_FAILED(logonTrigger->put_Id(triggerIdBstr.Value().get()));
    RETURN_IF_FAILED(logonTrigger->put_Enabled(VARIANT_TRUE));
    RETURN_IF_FAILED(logonTrigger->put_UserId(userSidBstr.Value().get()));

    if (options.delaySeconds > 0U)
    {
        const std::wstring delayIso = std::format(L"PT{}S", options.delaySeconds);
        auto delayBstr = MakeBstr(delayIso);
        RETURN_IF_FAILED(delayBstr.Error());
        RETURN_IF_FAILED(logonTrigger->put_Delay(delayBstr.Value().get()));
    }

    // 5. 操作：启动宿主程序
    wil::com_ptr_nothrow<IActionCollection> actions;
    RETURN_IF_FAILED(taskDef->get_Actions(actions.put()));
    wil::com_ptr_nothrow<IAction> action;
    RETURN_IF_FAILED(actions->Create(TASK_ACTION_EXEC, action.put()));
    wil::com_ptr_nothrow<IExecAction> execAction;
    RETURN_IF_FAILED(action.query_to(execAction.put()));

    auto exeBstr = MakeBstr(normalizedExe);
    RETURN_IF_FAILED(exeBstr.Error());
    RETURN_IF_FAILED(execAction->put_Path(exeBstr.Value().get()));

    if (!options.arguments.empty())
    {
        auto argsBstr = MakeBstr(options.arguments);
        RETURN_IF_FAILED(argsBstr.Error());
        RETURN_IF_FAILED(execAction->put_Arguments(argsBstr.Value().get()));
    }

    const std::wstring workingDir = ExtractParentDirectory(normalizedExe);
    if (!workingDir.empty())
    {
        auto workDirBstr = MakeBstr(workingDir);
        RETURN_IF_FAILED(workDirBstr.Error());
        RETURN_IF_FAILED(execAction->put_WorkingDirectory(workDirBstr.Value().get()));
    }

    auto taskNameBstr = MakeBstr(taskName);
    RETURN_IF_FAILED(taskNameBstr.Error());

    wil::com_ptr_nothrow<IRegisteredTask> registeredTask;
    const HRESULT hr = folder->RegisterTaskDefinition(taskNameBstr.Value().get(), taskDef.get(), TASK_CREATE_OR_UPDATE,
                                                      EmptyVariant(), EmptyVariant(), TASK_LOGON_INTERACTIVE_TOKEN,
                                                      EmptyVariant(), registeredTask.put());
    if (FAILED(hr))
    {
        GP_LOG_ERROR("autostart", "failed to register task '{}\\{}': 0x{:08X}", folderPath, taskName,
                     static_cast<DWORD>(hr));
        return hr;
    }

    GP_LOG_INFO("autostart", "enabled task '{}\\{}' (exe='{}', delay={}s)", folderPath, taskName, normalizedExe,
                options.delaySeconds);
    return S_OK;
}
CATCH_RETURN()

HRESULT DisableAutostart(const TaskTarget& target) noexcept
try
{
    std::wstring userSid;
    if (Trim(target.taskName).empty())
    {
        auto userSidRes = QueryCurrentUserSid();
        if (userSidRes.Failed())
        {
            GP_LOG_ERROR("autostart", "failed to query current user SID: 0x{:08X}",
                         static_cast<DWORD>(userSidRes.Error()));
            return userSidRes.Error();
        }
        userSid = std::move(userSidRes).Value();
    }

    const std::wstring folderPath = NormalizeFolderPath(target.folderPath);
    const auto taskNameRes = ResolveTaskName(target.taskName, userSid);
    RETURN_IF_FAILED(taskNameRes.Error());
    const std::wstring& taskName = taskNameRes.Value();

    ScopedComInit comInit;
    RETURN_IF_FAILED(comInit.Initialize());

    auto serviceRes = ConnectTaskService();
    if (serviceRes.Failed())
    {
        GP_LOG_ERROR("autostart", "failed to connect Task Scheduler service: 0x{:08X}",
                     static_cast<DWORD>(serviceRes.Error()));
        return serviceRes.Error();
    }
    auto service = std::move(serviceRes).Value();

    auto folderRes = OpenOrCreateTaskFolder(service.get(), folderPath, false);
    if (folderRes.Failed())
    {
        if (IsNotFoundError(folderRes.Error()))
        {
            return S_OK;
        }
        GP_LOG_ERROR("autostart", "failed to open task folder '{}': 0x{:08X}", folderPath,
                     static_cast<DWORD>(folderRes.Error()));
        return folderRes.Error();
    }
    auto folder = std::move(folderRes).Value();

    auto taskNameBstr = MakeBstr(taskName);
    RETURN_IF_FAILED(taskNameBstr.Error());

    const HRESULT hr = folder->DeleteTask(taskNameBstr.Value().get(), 0L);
    if (IsNotFoundError(hr))
    {
        return S_OK;
    }
    if (FAILED(hr))
    {
        GP_LOG_ERROR("autostart", "failed to delete task '{}\\{}': 0x{:08X}", folderPath, taskName,
                     static_cast<DWORD>(hr));
        return hr;
    }

    GP_LOG_INFO("autostart", "disabled task '{}\\{}'", folderPath, taskName);
    return S_OK;
}
CATCH_RETURN()

gp::Result<bool> IsAutostartEnabled(std::wstring_view expectedExePath, const TaskTarget& target) noexcept
{
    try
    {
        const std::wstring normalizedExpected = NormalizePathForCompare(expectedExePath);
        if (normalizedExpected.empty())
        {
            return gp::Fail(E_INVALIDARG);
        }

        std::wstring userSid;
        if (Trim(target.taskName).empty())
        {
            auto userSidRes = QueryCurrentUserSid();
            GP_RETURN_IF_FAILED_RESULT(userSidRes);
            userSid = std::move(userSidRes).Value();
        }

        const std::wstring folderPath = NormalizeFolderPath(target.folderPath);
        auto taskNameRes = ResolveTaskName(target.taskName, userSid);
        GP_RETURN_IF_FAILED_RESULT(taskNameRes);
        const std::wstring& taskName = taskNameRes.Value();

        ScopedComInit comInit;
        if (const HRESULT hr = comInit.Initialize(); FAILED(hr))
        {
            return gp::Fail(hr);
        }

        auto serviceRes = ConnectTaskService();
        GP_RETURN_IF_FAILED_RESULT(serviceRes);
        auto service = std::move(serviceRes).Value();

        auto folderRes = OpenOrCreateTaskFolder(service.get(), folderPath, false);
        if (folderRes.Failed())
        {
            if (IsNotFoundError(folderRes.Error()))
            {
                return gp::Ok(false);
            }
            return gp::Fail(folderRes.Error());
        }
        auto folder = std::move(folderRes).Value();

        auto taskNameBstr = MakeBstr(taskName);
        GP_RETURN_IF_FAILED_RESULT(taskNameBstr);

        wil::com_ptr_nothrow<IRegisteredTask> registeredTask;
        HRESULT hr = folder->GetTask(taskNameBstr.Value().get(), registeredTask.put());
        if (IsNotFoundError(hr))
        {
            return gp::Ok(false);
        }
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }

        VARIANT_BOOL taskEnabled = VARIANT_FALSE;
        hr = registeredTask->get_Enabled(&taskEnabled);
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }
        if (taskEnabled == VARIANT_FALSE)
        {
            return gp::Ok(false);
        }

        wil::com_ptr_nothrow<ITaskDefinition> taskDef;
        hr = registeredTask->get_Definition(taskDef.put());
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }

        wil::com_ptr_nothrow<ITaskSettings> settings;
        hr = taskDef->get_Settings(settings.put());
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }

        VARIANT_BOOL settingsEnabled = VARIANT_FALSE;
        hr = settings->get_Enabled(&settingsEnabled);
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }
        if (settingsEnabled == VARIANT_FALSE)
        {
            return gp::Ok(false);
        }

        wil::com_ptr_nothrow<IActionCollection> actions;
        hr = taskDef->get_Actions(actions.put());
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }

        LONG actionCount = 0;
        hr = actions->get_Count(&actionCount);
        if (FAILED(hr))
        {
            return gp::Fail(hr);
        }

        // Task Scheduler COM 集合索引从 1 开始。
        for (LONG index = 1; index <= actionCount; ++index)
        {
            wil::com_ptr_nothrow<IAction> action;
            hr = actions->get_Item(index, action.put());
            if (FAILED(hr) || !action)
            {
                continue;
            }

            wil::com_ptr_nothrow<IExecAction> execAction;
            if (FAILED(action.query_to(execAction.put())) || !execAction)
            {
                continue;
            }

            wil::unique_bstr actionPath;
            if (FAILED(execAction->get_Path(actionPath.put())) || !actionPath)
            {
                continue;
            }

            const std::wstring normalizedAction = NormalizePathForCompare(actionPath.get());
            if (!normalizedAction.empty() && EqualsIgnoreCase(normalizedAction, normalizedExpected))
            {
                return gp::Ok(true);
            }
        }

        return gp::Ok(false);
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::services::autostart
