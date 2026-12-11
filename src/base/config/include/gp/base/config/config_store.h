#pragma once

// 类型化设置存储门面 ConfigStore：支持 Get / Set / Reset、clamp/validate 回退日志与 Revision 版本号。

#include <gp/base/config/backend.h>
#include <gp/base/config/setting.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/log/log.h>

#include <cstdint>
#include <memory>
#include <utility>

namespace gp::base::config
{

/// 类型安全的设置读写门面，封装具体后端并统一处理类型解码、clamp、validate、默认值回退与 Revision 递增。
class ConfigStore : private gp::base::core::NonCopyable
{
  public:
    /// 以指定存储后端构造 ConfigStore；允许传入 nullptr（后续 Get 返回默认值，Set/Reset 返回 E_POINTER）。
    explicit ConfigStore(std::unique_ptr<IConfigBackend> backend) noexcept : m_backend(std::move(backend)) {}

    ConfigStore(ConfigStore&&) noexcept = default;
    ConfigStore& operator=(ConfigStore&&) noexcept = default;

    /// 读取类型化设置值：先解码，若配置了 clamp 则先限幅，再执行 validate 校验。
    /// 失败行为：后端为空、读取失败、类型不符或校验失败时记录一次 Debug 日志并返回 setting.defaultValue；永不抛异常。
    template <SupportedSettingType T> [[nodiscard]] T Get(const Setting<T>& setting) const noexcept
    {
        if (!m_backend)
        {
            GP_LOG_DEBUG("config", "get '{}.{}' fallback: null backend", setting.section, setting.key);
            return setting.defaultValue;
        }

        const auto readRes = m_backend->Read(setting.section, setting.key);
        if (readRes.Failed())
        {
            GP_LOG_DEBUG("config", "get '{}.{}' fallback: read failed hr=0x{:08X}", setting.section, setting.key,
                         static_cast<uint32_t>(readRes.Error()));
            return setting.defaultValue;
        }

        auto decoded = detail::DecodeSettingValue<T>(readRes.Value());
        if (!decoded.has_value())
        {
            GP_LOG_DEBUG("config", "get '{}.{}' fallback: type mismatch", setting.section, setting.key);
            return setting.defaultValue;
        }

        T value = std::move(*decoded);
        if (setting.clamp != nullptr)
        {
            value = setting.clamp(value);
        }

        if (setting.validate != nullptr && !setting.validate(value))
        {
            GP_LOG_DEBUG("config", "get '{}.{}' fallback: validation failed", setting.section, setting.key);
            return setting.defaultValue;
        }

        return value;
    }

    /// 写入类型化设置值：若配置了 clamp 则先限幅，再执行 validate 校验，最后编码写入后端。
    /// 失败行为：后端为空返回 E_POINTER；校验失败或编码超限返回 E_INVALIDARG；后端错误原样透传；永不抛异常。
    template <SupportedSettingType T> [[nodiscard]] HRESULT Set(const Setting<T>& setting, const T& rawValue) noexcept
    {
        if (!m_backend)
        {
            return E_POINTER;
        }

        try
        {
            T value = (setting.clamp != nullptr) ? setting.clamp(rawValue) : rawValue;
            if (setting.validate != nullptr && !setting.validate(value))
            {
                return E_INVALIDARG;
            }

            const auto encoded = detail::EncodeSettingValue<T>(value);
            if (!encoded.has_value())
            {
                return E_INVALIDARG;
            }

            return m_backend->Write(setting.section, setting.key, *encoded);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    /// 删除指定设置项使其恢复为默认值。
    /// 失败行为：后端为空返回 E_POINTER；项原本不存在时视作成功返回 S_OK；其余错误透传后端 HRESULT；永不抛异常。
    template <SupportedSettingType T> [[nodiscard]] HRESULT Reset(const Setting<T>& setting) noexcept
    {
        if (!m_backend)
        {
            return E_POINTER;
        }
        const HRESULT hr = m_backend->Delete(setting.section, setting.key);
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            return S_OK;
        }
        return hr;
    }

    /// 读取根键下的 "Revision" DWORD 修订号，供订阅方判断配置是否发生变化。
    /// 失败行为：未写入或读取失败时返回 0；永不抛异常。
    [[nodiscard]] uint32_t Revision() const noexcept;

    /// 将根键下的 "Revision" DWORD 修订号加一并写回后端。
    /// 失败行为：后端为空返回 E_POINTER，写入失败返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT BumpRevision() noexcept;

    /// 返回底层只读后端指针（仅供内部诊断或特殊检查）；永不失败。
    [[nodiscard]] const IConfigBackend* Backend() const noexcept
    {
        return m_backend.get();
    }

  private:
    std::unique_ptr<IConfigBackend> m_backend;
};

} // namespace gp::base::config
