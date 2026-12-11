#pragma once

// 模块唯一身份标识（ModuleIdentity）：用于生成跨版本稳定的本地符号缓存键与微软符号服务器下载相对路径。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>
#include <gp/base/pe/pe_image.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace gp::base::pe
{

/// 模块唯一身份信息：聚合小写模块文件名、架构机器码、PE 时间戳、映像大小与 CodeView PDB 签名。
struct ModuleIdentity
{
    std::wstring fileName;
    uint16_t machine = 0U;
    uint32_t timeDateStamp = 0U;
    uint32_t sizeOfImage = 0U;
    GUID pdbGuid = {};
    uint32_t pdbAge = 0U;
    std::string pdbName;

    /// 生成本地符号缓存键，格式：
    /// L"taskbar.view.dll|AA64|5F3A2B1C|00A3C000|<32位无连字符大写GUID><十六进制大写age>"。
    /// 失败行为：内存不足时返回空字符串；永不抛异常。
    [[nodiscard]] std::wstring ToCacheKey() const noexcept;

    /// 生成微软符号服务器（SymSrv）相对查找路径，格式：
    /// L"Taskbar.View.pdb/<32位无连字符大写GUID><十六进制大写age>/Taskbar.View.pdb"。
    /// 失败行为：当模块不含有效 pdbName 或发生内存不足时返回空字符串；永不抛异常。
    [[nodiscard]] std::wstring ToSymbolServerPath() const noexcept;
};

/// 从已解析的 PeImage 与模块文件名（允许传入完整路径，内部自动提取纯文件名并转为区域无关小写）计算模块身份。
/// 若模块包含 RSDS 调试记录则自动填入 pdbName / pdbGuid / pdbAge；若无调试记录则对应字段保持零值/空串。
/// 失败行为：image 无效或提取出的文件名为空时返回 E_INVALIDARG；内存不足返回 E_OUTOFMEMORY；永不抛异常。
[[nodiscard]] gp::Result<ModuleIdentity> ComputeIdentity(const PeImage& image, std::wstring_view fileName) noexcept;

} // namespace gp::base::pe
