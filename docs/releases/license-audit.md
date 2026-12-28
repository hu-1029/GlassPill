# GlassPill 依赖与再分发核对

本次核对以 [vcpkg 清单](../../vcpkg.json)、[注册表基线](../../vcpkg-configuration.json)、[静态构建预设](../../CMakePresets.json) 和实际链接目标为准。基线为 `9eec002df1cd109f8f104cd966a763daf9751489`，版本后的 # 表示端口修订号。项目的 [README](../../README.md) 与清单均为 `GPL-3.0-only`。MSI 原样安装根目录的 [LICENSE](../../LICENSE) 和 [THIRD_PARTY_NOTICES.txt](../../THIRD_PARTY_NOTICES.txt)，设置中心“关于”页内嵌同一份内容。

## 随程序使用的代码

下列四项均为 MIT 许可，逐份核对了授权、保留版权与许可的要求及免责声明。按 [GNU 的 Expat 许可兼容性说明](https://www.gnu.org/licenses/license-list.en.html#Expat)，这些条款允许与 GPLv3 组合。项目按 GPL-3.0-only 分发组合程序，第三方代码保留原声明。头文件编译进二进制也纳入核对。

| 组件与版本 | 使用与分发方式 | 声明及源码 |
| --- | --- | --- |
| WIL 1.0.260126.7 | Windows 错误处理与资源管理，头文件编译到使用它的目标 | [Microsoft/wil 的 LICENSE](https://github.com/microsoft/wil/blob/v1.0.260126.7/LICENSE) |
| Microsoft Detours 2025-06-20#2 | 由 engine/hook 静态链接进加载器。仓库覆盖端口修改了线程预检、提交和延迟回收 | [固定提交的 LICENSE.md](https://github.com/microsoft/Detours/blob/9764cebcb1a75940e68fa83d6730ffaf0f669401/LICENSE.md)，对应源码须含[端口和补丁](../../src/engine/hook/src/ports/detours/) |
| C++/WinRT 3.0.260818.1#1 | Windows SDK 元数据生成的投影头用于 XAML 代码。MSI 不含生成器 | [Microsoft.Windows.CppWinRT 包](https://www.nuget.org/packages/Microsoft.Windows.CppWinRT/3.0.260818.1)内的 LICENSE。保留生成输入、工具版本和构建脚本 |
| nlohmann-json 3.12.0#2 | JSON 解析和序列化，头文件实现 | [LICENSE.MIT](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT) 和[头文件](https://github.com/nlohmann/json/blob/v3.12.0/single_include/nlohmann/json.hpp)中另外四项 MIT 版权标注 |

## 测试、工具和平台

- [GoogleTest 1.18.0](https://github.com/google/googletest/blob/v1.18.0/LICENSE) 使用 BSD-3-Clause，见 [GNU 的兼容性说明](https://www.gnu.org/licenses/license-list.en.html#ModifiedBSD)。vcpkg 会安装它，只有 [gp_add_test](../../cmake/GpModule.cmake) 链接 `GTest::gtest_main`。MSI 的三个应用文件和安装操作 DLL 都不链接它。声明中特别标注仅测试使用，随单独测试包保留版权、三项条件和免责条款，不得借作者名义背书。
- vcpkg-cmake 2025-08-07、vcpkg-cmake-config 2026-07-21 是宿主构建辅助端口。WiX 5.0.2、CMake、Ninja、Python、Pillow、resvg-py 和签名工具均不随 MSI 安装。图标从仓库品牌原稿生成。安装包使用项目自写的维护操作和嵌入式界面。
- Windows 系统 DLL 由系统提供。构建使用 MSVC 静态 CRT，发布时须按所用 Visual Studio 版本核对[可再分发清单](https://learn.microsoft.com/en-us/visualstudio/releases/2026/redistribution)及其许可。只发布零售运行库构建，Debug 供测试。平台与编译器相关代码适用范围按 GPLv3 第 1 条的系统库定义判断，不能把一般第三方库一并排除。

## 更新依赖时

1. 核对新版本、上下游许可文件、头文件中附带的第三方版权和本地补丁，更新生成脚本的组件记录。构建后在仓库根目录运行下列命令。脚本读取目标架构的安装记录和各端口的 `share/<port>/copyright`，仅统一行尾和行末空格。
2. 复核生成差异，确认“关于”页两处展开项完整。Build 和 Release 会在实际构建目录运行 `--check`，版本、目标依赖集合或许可正文变化时阻止分发。

```powershell
python scripts/release/third_party_notices.py build/x64-release/vcpkg_installed/x64-windows-static
python scripts/release/third_party_notices.py build/x64-release/vcpkg_installed/x64-windows-static --check
```

3. 向公众分发二进制前，按 [GPLv3 第 6 条](../../LICENSE)在下载位置提供等价且无需额外费用的完整对应源码获取方式，覆盖实际提交、所需依赖源码、修改、构建和安装脚本。核对上游链接可用性并保留可提供的副本。仅附许可证、上游项目首页或调试符号不满足源码交付要求。
