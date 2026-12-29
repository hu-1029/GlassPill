#include <gp/contracts/ipc/catalog.h>

#include <gtest/gtest.h>

namespace
{
using namespace gp::contracts::ipc;
TEST(CatalogProtocol, RejectsMalformedCrossSessionAndStaleOpen)
{
    CatalogOpen message;
    message.requestId = 42;
    message.revision = 5;
    message.item = {7, 1, 3, CatalogKind::Desktop};
    const auto check = [&] { return ValidateCatalogOpen(message, sizeof(message), 7, 5); };
    EXPECT_EQ(check(), S_OK);
    EXPECT_EQ(ValidateCatalogOpen(message, sizeof(message) - 1, 7, 5), E_INVALIDARG);
    EXPECT_EQ(ValidateCatalogOpen(message, sizeof(message), 8, 5), E_ACCESSDENIED);
    EXPECT_EQ(ValidateCatalogOpen(message, sizeof(message), 7, 6), kStaleCatalog);
    ++message.version;
    EXPECT_EQ(check(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    --message.version;
    ++message.item.version;
    EXPECT_EQ(check(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    --message.item.version;
    message.item.kind = static_cast<CatalogKind>(0);
    EXPECT_EQ(check(), E_INVALIDARG);
    message.item.kind = CatalogKind::Applications;
    message.requestId = 0;
    EXPECT_EQ(check(), E_INVALIDARG);
    message.requestId = 43;
    ++message.length;
    EXPECT_EQ(check(), E_INVALIDARG);
}
} // namespace
