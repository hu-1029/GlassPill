#include <gp/base/core/win32.h>

#include <cstdint>
#include <cstring>

// 定义独立的只读可执行节（IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE），放置跨架构恒定的已知特征字节序列。
#pragma section(".gptext", read, execute)

// 布局设计（共 48 字节，16 字节对齐）：
// - [0..15]：目标入口点（唯一 16 字节特征序列，供 Resolve::None 与偏移寻址测试）；
// - [16..27]：x64 E8 CALL rel32（rel32 = -21，(16 + 5) - 21 == 0，指向偏移 0）+ 7 字节锚点；
// - [28..35]：ARM64 BL -28（0x97FFFFF9，28 - 28 == 0，指向偏移 0）+ 4 字节锚点；
// - [36..47]：两组故意重复的 6 字节序列（验证特征码命中不唯一时被安全拒绝）。
extern "C" alignas(16) __declspec(allocate(".gptext")) const uint8_t g_gpKnownExecutableBytes[48] = {
    0xB8U, 0x47U, 0x50U, 0x53U, 0x59U, 0xC3U, 0x13U, 0x37U, // [0..7] 目标入口点前半
    0x42U, 0x89U, 0xABU, 0xCDU, 0xEFU, 0x5AU, 0xA5U, 0x7EU, // [8..15] 目标入口点后半
    0xE8U, 0xEBU, 0xFFU, 0xFFU, 0xFFU, 0x9DU, 0xE4U, 0x6BU, // [16..23] x64 E8 rel32
    0x2CU, 0x81U, 0xF3U, 0x3AU,                             // [24..27] x64 锚点尾部
    0xF9U, 0xFFU, 0xFFU, 0x97U, 0x74U, 0xC1U, 0x38U, 0xD2U, // [28..35] ARM64 BL -28
    0xD0U, 0x66U, 0x77U, 0x88U, 0x99U, 0xAAU,               // [36..41] 重复序列 1
    0xD0U, 0x66U, 0x77U, 0x88U, 0x99U, 0xAAU,               // [42..47] 重复序列 2
};

// 未导出的文件作用域 static 函数，供 PdbParser 按未修饰名在完整 PDB 私有符号流中定位。
static __declspec(noinline) int InternalStaticAdd(int lhs, int rhs) noexcept
{
    return (lhs * 11) + rhs + 29;
}

namespace gp::test_fixture
{

// 未导出的 C++ 类与非虚成员函数，供 PdbParser 按修饰名在公共符号表中精确匹配定位。
class SampleCalculator
{
  public:
    explicit SampleCalculator(int bias) noexcept : m_bias(bias) {}

    __declspec(noinline) int MultiplyAndBias(int factor) const;

  private:
    int m_bias = 0;
};

__declspec(noinline) int SampleCalculator::MultiplyAndBias(int factor) const
{
    return (factor * 7) + m_bias + 41;
}

} // namespace gp::test_fixture

namespace
{

// 位于只读数据节（.rdata，无可执行属性）的常量块，用于验证非可执行节缓存 RVA 失效剔除。
alignas(16) constexpr uint8_t kReadOnlyNonExecutableData[16] = {
    0x52U, 0x44U, 0x41U, 0x54U, 0x41U, 0x00U, 0x11U, 0x22U, // [0..7]
    0x33U, 0x44U, 0x55U, 0x66U, 0x77U, 0x88U, 0x99U, 0xAAU, // [8..15]
};

__declspec(noinline) int WINAPI InternalSampleCompute(int input) noexcept
{
    return (input * 3) + 17;
}

} // namespace

extern "C" __declspec(dllexport) const void* WINAPI GpGetPatternTargetAddress() noexcept
{
    return static_cast<const void*>(g_gpKnownExecutableBytes);
}

extern "C" __declspec(dllexport) const void* WINAPI GpGetRealFunctionAddress() noexcept
{
    return reinterpret_cast<const void*>(&InternalSampleCompute);
}

extern "C" __declspec(dllexport) const void* WINAPI GpGetNonExecutableDataAddress() noexcept
{
    return static_cast<const void*>(kReadOnlyNonExecutableData);
}

extern "C" __declspec(dllexport) int WINAPI GpInvokeSampleCompute(int input) noexcept
{
    return InternalSampleCompute(input);
}

extern "C" __declspec(dllexport) const void* WINAPI GpGetStaticAddAddress() noexcept
{
    return reinterpret_cast<const void*>(&InternalStaticAdd);
}

extern "C" __declspec(dllexport) int WINAPI GpInvokeStaticAdd(int lhs, int rhs) noexcept
{
    return InternalStaticAdd(lhs, rhs);
}

extern "C" __declspec(dllexport) const void* WINAPI GpGetMemberFunctionAddress() noexcept
{
    const auto memberFn = &gp::test_fixture::SampleCalculator::MultiplyAndBias;
    static_assert(sizeof(memberFn) == sizeof(const void*));
    const void* rawAddress = nullptr;
    std::memcpy(&rawAddress, &memberFn, sizeof(rawAddress));
    return rawAddress;
}

extern "C" __declspec(dllexport) int WINAPI GpInvokeMemberCompute(int bias, int factor) noexcept
{
    const gp::test_fixture::SampleCalculator calculator(bias);
    return calculator.MultiplyAndBias(factor);
}
