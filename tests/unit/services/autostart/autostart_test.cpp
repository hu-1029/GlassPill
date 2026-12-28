#include <gp/base/core/strings.h>
#include <gp/services/autostart/autostart.h>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <objbase.h>
#include <oleauto.h>
#include <string>
#include <string_view>
#include <taskschd.h>

namespace
{

using gp::base::core::EqualsIgnoreCase;
using gp::base::core::FormatGuid;
using gp::services::autostart::AutostartOptions;
using gp::services::autostart::DisableAutostart;
using gp::services::autostart::EnableAutostart;
using gp::services::autostart::IsAutostartEnabled;
using gp::services::autostart::kDefaultTaskFolder;
using gp::services::autostart::TaskTarget;

constexpr wchar_t kPrimaryExePath[] = L"C:\\Program Files\\GlassPill\\GlassPill.exe";
constexpr wchar_t kPrimaryExeAltCase[] = L"c:/program files/glasspill/glasspill.exe";
constexpr wchar_t kUpdatedExePath[] = L"D:\\GlassPill\\Host\\GlassPill.exe";

std::wstring MakeUniqueToken()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    std::wstring formatted = FormatGuid(guid);
    std::erase(formatted, L'{');
    std::erase(formatted, L'}');
    std::erase(formatted, L'-');
    return formatted;
}

VARIANT EmptyVariant() noexcept
{
    VARIANT value;
    ::VariantInit(&value);
    return value;
}

class AutostartTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        m_taskName = L"GlassPill.Test." + MakeUniqueToken();
        ASSERT_FALSE(m_taskName.empty());
    }

    void TearDown() override
    {
        if (!m_taskName.empty())
        {
            (void)DisableAutostart(Target());
        }
    }

    [[nodiscard]] TaskTarget Target() const noexcept
    {
        return TaskTarget{kDefaultTaskFolder, m_taskName};
    }

    std::wstring m_taskName;
};

TEST(AutostartBasicTest, OptionsUseExpectedDefaults)
{
    const AutostartOptions defaults;
    EXPECT_TRUE(defaults.exePath.empty());
    EXPECT_EQ(defaults.arguments, L"/autostart");
    EXPECT_EQ(defaults.delaySeconds, 0U);
}

TEST(AutostartBasicTest, InvalidArgumentsReturnInvalidArg)
{
    const TaskTarget target{kDefaultTaskFolder, L"GlassPill.Test.InvalidArgs"};

    AutostartOptions emptyOptions;
    EXPECT_EQ(EnableAutostart(emptyOptions, target), E_INVALIDARG);

    emptyOptions.exePath = L"   ";
    EXPECT_EQ(EnableAutostart(emptyOptions, target), E_INVALIDARG);

    const auto emptyQuery = IsAutostartEnabled(L"", target);
    ASSERT_TRUE(emptyQuery.Failed());
    EXPECT_EQ(emptyQuery.Error(), E_INVALIDARG);

    const auto blankQuery = IsAutostartEnabled(L"   ", target);
    ASSERT_TRUE(blankQuery.Failed());
    EXPECT_EQ(blankQuery.Error(), E_INVALIDARG);
}

TEST_F(AutostartTest, DisableAndQueryNonExistentFolderAndTaskAreIdempotent)
{
    const std::wstring missingFolder = L"\\GlassPill.Missing." + MakeUniqueToken();
    const TaskTarget missingTarget{missingFolder, m_taskName};

    const auto queryRes = IsAutostartEnabled(kPrimaryExePath, missingTarget);
    ASSERT_TRUE(queryRes.Ok());
    EXPECT_FALSE(queryRes.Value());

    EXPECT_EQ(DisableAutostart(missingTarget), S_OK);
}

TEST_F(AutostartTest, EnableQueryUpdateVerifyPropertiesAndDisableLifecycle)
{
    // 1. 初始未启用状态
    const auto beforeRes = IsAutostartEnabled(kPrimaryExePath, Target());
    ASSERT_TRUE(beforeRes.Ok());
    EXPECT_FALSE(beforeRes.Value());

    // 2. 启用计划任务并查询
    AutostartOptions options;
    options.exePath = kPrimaryExePath;
    ASSERT_EQ(EnableAutostart(options, Target()), S_OK);

    const auto enabledRes = IsAutostartEnabled(kPrimaryExePath, Target());
    ASSERT_TRUE(enabledRes.Ok());
    EXPECT_TRUE(enabledRes.Value());

    // 路径大小写与斜杠差异仍应判定匹配
    const auto altCaseRes = IsAutostartEnabled(kPrimaryExeAltCase, Target());
    ASSERT_TRUE(altCaseRes.Ok());
    EXPECT_TRUE(altCaseRes.Value());

    // 不同路径应返回 false
    const auto mismatchRes = IsAutostartEnabled(kUpdatedExePath, Target());
    ASSERT_TRUE(mismatchRes.Ok());
    EXPECT_FALSE(mismatchRes.Value());

    // 3. 原位更新为新路径与 5 秒登录延迟
    options.exePath = kUpdatedExePath;
    options.arguments = L"/autostart /silent";
    options.delaySeconds = 5U;
    ASSERT_EQ(EnableAutostart(options, Target()), S_OK);

    const auto oldAfterUpdate = IsAutostartEnabled(kPrimaryExePath, Target());
    ASSERT_TRUE(oldAfterUpdate.Ok());
    EXPECT_FALSE(oldAfterUpdate.Value());

    const auto newAfterUpdate = IsAutostartEnabled(kUpdatedExePath, Target());
    ASSERT_TRUE(newAfterUpdate.Ok());
    EXPECT_TRUE(newAfterUpdate.Value());

    // 4. 通过 Task Scheduler 2.0 COM 回读并校验关键任务配置
    {
        struct ScopedTestComInit
        {
            bool shouldUninit = false;
            ~ScopedTestComInit() noexcept
            {
                if (shouldUninit)
                {
                    ::CoUninitialize();
                }
            }
        } comGuard;

        const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comGuard.shouldUninit = (comHr == S_OK || comHr == S_FALSE);
        ASSERT_TRUE(comGuard.shouldUninit || comHr == RPC_E_CHANGED_MODE);

        wil::com_ptr_nothrow<ITaskService> service;
        ASSERT_EQ(::CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(service.put())),
                  S_OK);
        ASSERT_EQ(service->Connect(EmptyVariant(), EmptyVariant(), EmptyVariant(), EmptyVariant()), S_OK);

        wil::unique_bstr folderBstr(::SysAllocString(kDefaultTaskFolder));
        wil::unique_bstr taskBstr(::SysAllocString(m_taskName.c_str()));
        ASSERT_NE(folderBstr.get(), nullptr);
        ASSERT_NE(taskBstr.get(), nullptr);

        wil::com_ptr_nothrow<ITaskFolder> folder;
        ASSERT_EQ(service->GetFolder(folderBstr.get(), folder.put()), S_OK);

        wil::com_ptr_nothrow<IRegisteredTask> registeredTask;
        ASSERT_EQ(folder->GetTask(taskBstr.get(), registeredTask.put()), S_OK);

        wil::com_ptr_nothrow<ITaskDefinition> taskDef;
        ASSERT_EQ(registeredTask->get_Definition(taskDef.put()), S_OK);

        // 主体：交互式令牌 + 不提权（LUA）
        wil::com_ptr_nothrow<IPrincipal> principal;
        ASSERT_EQ(taskDef->get_Principal(principal.put()), S_OK);
        TASK_LOGON_TYPE logonType = TASK_LOGON_NONE;
        ASSERT_EQ(principal->get_LogonType(&logonType), S_OK);
        EXPECT_EQ(logonType, TASK_LOGON_INTERACTIVE_TOKEN);
        TASK_RUNLEVEL_TYPE runLevel = TASK_RUNLEVEL_HIGHEST;
        ASSERT_EQ(principal->get_RunLevel(&runLevel), S_OK);
        EXPECT_EQ(runLevel, TASK_RUNLEVEL_LUA);

        // 设置：电池允许、不因空闲停止、无限执行时间、忽略重复实例
        wil::com_ptr_nothrow<ITaskSettings> settings;
        ASSERT_EQ(taskDef->get_Settings(settings.put()), S_OK);
        int priority = 0;
        ASSERT_EQ(settings->get_Priority(&priority), S_OK);
        EXPECT_EQ(priority, 4);
        VARIANT_BOOL disallowBattery = VARIANT_TRUE;
        ASSERT_EQ(settings->get_DisallowStartIfOnBatteries(&disallowBattery), S_OK);
        EXPECT_EQ(disallowBattery, VARIANT_FALSE);
        VARIANT_BOOL stopBattery = VARIANT_TRUE;
        ASSERT_EQ(settings->get_StopIfGoingOnBatteries(&stopBattery), S_OK);
        EXPECT_EQ(stopBattery, VARIANT_FALSE);
        VARIANT_BOOL runOnlyIfIdle = VARIANT_TRUE;
        ASSERT_EQ(settings->get_RunOnlyIfIdle(&runOnlyIfIdle), S_OK);
        EXPECT_EQ(runOnlyIfIdle, VARIANT_FALSE);

        wil::com_ptr_nothrow<IIdleSettings> idleSettings;
        ASSERT_EQ(settings->get_IdleSettings(idleSettings.put()), S_OK);
        VARIANT_BOOL stopOnIdleEnd = VARIANT_TRUE;
        ASSERT_EQ(idleSettings->get_StopOnIdleEnd(&stopOnIdleEnd), S_OK);
        EXPECT_EQ(stopOnIdleEnd, VARIANT_FALSE);

        wil::unique_bstr timeLimit;
        ASSERT_EQ(settings->get_ExecutionTimeLimit(timeLimit.put()), S_OK);
        ASSERT_NE(timeLimit.get(), nullptr);
        EXPECT_TRUE(EqualsIgnoreCase(timeLimit.get(), L"PT0S"));

        TASK_INSTANCES_POLICY instancePolicy = TASK_INSTANCES_PARALLEL;
        ASSERT_EQ(settings->get_MultipleInstances(&instancePolicy), S_OK);
        EXPECT_EQ(instancePolicy, TASK_INSTANCES_IGNORE_NEW);

        // 触发器：ILogonTrigger，UserId 非空且 Delay 为 PT5S
        wil::com_ptr_nothrow<ITriggerCollection> triggers;
        ASSERT_EQ(taskDef->get_Triggers(triggers.put()), S_OK);
        LONG triggerCount = 0;
        ASSERT_EQ(triggers->get_Count(&triggerCount), S_OK);
        ASSERT_EQ(triggerCount, 1L);

        wil::com_ptr_nothrow<ITrigger> trigger;
        ASSERT_EQ(triggers->get_Item(1L, trigger.put()), S_OK);
        wil::com_ptr_nothrow<ILogonTrigger> logonTrigger;
        ASSERT_EQ(trigger.query_to(logonTrigger.put()), S_OK);

        wil::unique_bstr triggerUserId;
        ASSERT_EQ(logonTrigger->get_UserId(triggerUserId.put()), S_OK);
        ASSERT_NE(triggerUserId.get(), nullptr);
        EXPECT_FALSE(std::wstring_view(triggerUserId.get()).empty());

        wil::unique_bstr delayBstr;
        ASSERT_EQ(logonTrigger->get_Delay(delayBstr.put()), S_OK);
        ASSERT_NE(delayBstr.get(), nullptr);
        EXPECT_TRUE(EqualsIgnoreCase(delayBstr.get(), L"PT5S"));

        // 操作：IExecAction 参数匹配
        wil::com_ptr_nothrow<IActionCollection> actions;
        ASSERT_EQ(taskDef->get_Actions(actions.put()), S_OK);
        LONG actionCount = 0;
        ASSERT_EQ(actions->get_Count(&actionCount), S_OK);
        ASSERT_EQ(actionCount, 1L);

        wil::com_ptr_nothrow<IAction> action;
        ASSERT_EQ(actions->get_Item(1L, action.put()), S_OK);
        wil::com_ptr_nothrow<IExecAction> execAction;
        ASSERT_EQ(action.query_to(execAction.put()), S_OK);

        wil::unique_bstr argsBstr;
        ASSERT_EQ(execAction->get_Arguments(argsBstr.put()), S_OK);
        ASSERT_NE(argsBstr.get(), nullptr);
        EXPECT_EQ(std::wstring_view(argsBstr.get()), L"/autostart /silent");
    }

    // 5. 禁用计划任务并确认删除
    ASSERT_EQ(DisableAutostart(Target()), S_OK);

    const auto afterDisableRes = IsAutostartEnabled(kUpdatedExePath, Target());
    ASSERT_TRUE(afterDisableRes.Ok());
    EXPECT_FALSE(afterDisableRes.Value());

    // 再次禁用应幂等返回 S_OK
    EXPECT_EQ(DisableAutostart(Target()), S_OK);
}

} // namespace
