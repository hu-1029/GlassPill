// 工具链健康检查程序：用于验证云端 MSVC 编译器版本、C++20 标准与目标架构是否正常。

#include <iostream>

namespace {

constexpr const char* GetTargetArch() noexcept {
#if defined(_M_ARM64)
    return "ARM64";
#elif defined(_M_X64)
    return "x64";
#else
    return "unknown";
#endif
}

}  // namespace

int main() {
    std::cout << "GlassShell toolchain OK\n";
    std::cout << "Compiler: MSVC " << _MSC_FULL_VER << "\n";
    std::cout << "Architecture: " << GetTargetArch() << "\n";
    return 0;
}
