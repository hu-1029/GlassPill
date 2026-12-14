// 保留真实调用和足够长的入口，避免优化构建将加法缩成一条指令和返回。
static __declspec(noinline) int InternalAdd(int lhs, int rhs) noexcept
{
    volatile int sum = lhs + rhs;
    return sum;
}

namespace gp::test_fixture
{
class Calculator
{
  public:
    explicit Calculator(int bias) noexcept : m_bias(bias) {}
    __declspec(noinline) int Compute(int value) const noexcept;

  private:
    int m_bias;
};

int Calculator::Compute(int value) const noexcept
{
    return InternalAdd(value, m_bias);
}
} // namespace gp::test_fixture

extern "C" __declspec(dllexport) int PublicCompute() noexcept
{
    static volatile int input = 19;
    static volatile int bias = 23;
    return gp::test_fixture::Calculator(bias).Compute(input);
}
