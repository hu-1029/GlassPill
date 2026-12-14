#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/safety/guarded_call.h>

#include <gtest/gtest.h>
#include <wil/result.h>

#include <memory>
#include <string>
#include <vector>

namespace
{

using gp::engine::runtime::ServiceRegistry;
using gp::engine::safety::GuardedCall;

struct AlphaService
{
    int value = 42;
};

struct BetaService
{
    std::string name = "beta";
};

struct UnregisteredService
{
    int unused = 0;
};

class TrackedService
{
  public:
    TrackedService(int id, std::vector<int>& destroyOrder) noexcept : m_id(id), m_destroyOrder(destroyOrder) {}

    ~TrackedService() noexcept
    {
        m_destroyOrder.push_back(m_id);
    }

  private:
    int m_id;
    std::vector<int>& m_destroyOrder;
};

struct FirstTracked : TrackedService
{
    using TrackedService::TrackedService;
};

struct SecondTracked : TrackedService
{
    using TrackedService::TrackedService;
};

struct ThirdTracked : TrackedService
{
    using TrackedService::TrackedService;
};

TEST(ServiceRegistryTest, RegistersAndRetrievesServicesByType)
{
    ServiceRegistry registry;
    EXPECT_EQ(0U, registry.Size());

    auto alpha = std::make_shared<AlphaService>();
    alpha->value = 99;
    auto beta = std::make_shared<BetaService>();
    beta->name = "hook_service";

    registry.Register(alpha);
    registry.Register(beta);

    EXPECT_EQ(2U, registry.Size());
    EXPECT_TRUE(registry.Contains<AlphaService>());
    EXPECT_TRUE(registry.Contains<const AlphaService>());
    EXPECT_TRUE(registry.Contains<BetaService>());
    EXPECT_FALSE(registry.Contains<UnregisteredService>());

    const ServiceRegistry& constRef = registry;
    AlphaService* gotAlpha = constRef.Get<AlphaService>();
    ASSERT_NE(nullptr, gotAlpha);
    EXPECT_EQ(99, gotAlpha->value);

    const AlphaService* gotConstAlpha = constRef.Get<const AlphaService>();
    EXPECT_EQ(gotAlpha, gotConstAlpha);

    BetaService& reqBeta = constRef.Require<BetaService>();
    EXPECT_EQ("hook_service", reqBeta.name);
}

TEST(ServiceRegistryTest, ReturnsNullForUnregisteredAndThrowsOnRequire)
{
    ServiceRegistry registry;

    EXPECT_EQ(nullptr, registry.Get<UnregisteredService>());
    EXPECT_THROW((void)registry.Require<UnregisteredService>(), wil::ResultException);

    const HRESULT guardedHr = GuardedCall("test.require", [&] { (void)registry.Require<UnregisteredService>(); });
    EXPECT_EQ(E_NOINTERFACE, guardedHr);
}

TEST(ServiceRegistryTest, RejectsNullServicePointer)
{
    ServiceRegistry registry;
    std::shared_ptr<AlphaService> nullService;

    EXPECT_THROW(registry.Register(nullService), wil::ResultException);
    EXPECT_EQ(0U, registry.Size());
}

TEST(ServiceRegistryTest, ClearsAndDestroysInReverseRegistrationOrder)
{
    std::vector<int> destroyOrder;

    {
        ServiceRegistry registry;
        registry.Register(std::make_shared<FirstTracked>(1, destroyOrder));
        registry.Register(std::make_shared<SecondTracked>(2, destroyOrder));
        registry.Register(std::make_shared<ThirdTracked>(3, destroyOrder));

        // 替换第一个服务：旧实例立即释放，新实例移至最新注册顺位（最终应最先被逆序销毁）
        registry.Register(std::make_shared<FirstTracked>(10, destroyOrder));
        ASSERT_EQ(1U, destroyOrder.size());
        EXPECT_EQ(1, destroyOrder[0]);

        destroyOrder.clear();
        registry.Clear();

        const std::vector<int> expected = {10, 3, 2};
        EXPECT_EQ(expected, destroyOrder);
        EXPECT_EQ(0U, registry.Size());
    }
}

} // namespace
