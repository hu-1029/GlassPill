#include <gp/base/config/package.h>

#include <gtest/gtest.h>

#include <cstring>

namespace
{
using namespace gp::base::config;

PackageAsset Pixel()
{
    return {"icons/a.rgba",
            {0x9c, 0xf1, 0x59, 0x68, 0x03, 0xe3, 0xa3, 0xa5, 0xe1, 0x60, 0x07, 0x64, 0x31, 0x44, 0x47, 0xef,
             0x08, 0x2a, 0xc3, 0x1d, 0x12, 0xa1, 0x58, 0x72, 0x3a, 0xf6, 0x1b, 0x1a, 0x9d, 0xa1, 0x49, 0xec},
            {'R', 'G', 'B', 'A', 1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 3, 4}};
}

DataPackage Sample()
{
    return {"作者", "CC0-1.0", {{true, "", {7}}}, {Pixel()}};
}

TEST(PackageTest, DigestAndEveryTruncation)
{
    const auto package = Sample();
    auto wire = EncodePackage(package);
    ASSERT_TRUE(wire);
    auto& bytes = wire.Value();
    const auto decoded = DecodePackage(bytes);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded.Value(), package);
    for (size_t i = 0; i < bytes.size(); ++i)
        EXPECT_FALSE(DecodePackage(std::span<const uint8_t>(bytes).first(i)));
    bytes.back() ^= 1;
    EXPECT_EQ(DecodePackage(bytes).Error(), HRESULT_FROM_WIN32(ERROR_CRC));
    bytes.back() ^= 1;
    bytes.push_back(0);
    EXPECT_EQ(DecodePackage(bytes).Error(), kBadPackage);
    bytes[4]++;
    EXPECT_EQ(DecodePackage(bytes).Error(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}

TEST(PackageTest, NoPathAliasesExecutablesOrDuplicateAssets)
{
    for (auto path :
         {"../a.rgba",     "x/../a.rgba", "a\\b.rgba",   "/a.rgba",   "//host/a.rgba", "C:/a.rgba", "x:a.rgba",
          "icons//a.rgba", "aux.rgba",    "com1/x.rgba", "x./a.rgba", "X.rgba",        "a .rgba",   "a~1.rgba",
          "a.exe.rgba",    "a.lnk",       "a.cmd",       "a.ps1",     "a.svg",         "a.url"})
    {
        auto p = Sample();
        p.assets[0].path = path;
        EXPECT_EQ(EncodePackage(p).Error(), kBadPackage) << path;
    }
    auto p = Sample();
    p.assets.push_back(Pixel());
    p.assets.back().path = "other.rgba";
    EXPECT_EQ(EncodePackage(p).Error(), kBadPackage);
    p.assets.back().path = p.assets.front().path;
    p.assets.back().rgba.back() = 7;
    p.assets.back().digest = ImageDigest(p.assets.back().rgba).Value();
    EXPECT_EQ(EncodePackage(p).Error(), kBadPackage);
    auto wire = EncodePackage(Sample()).Value();
    wire[wire.size() - 16] = 'M';
    wire[wire.size() - 15] = 'Z';
    EXPECT_EQ(DecodePackage(wire).Error(), kBadPackage);
    auto rgba = Pixel().rgba;
    rgba.push_back(0);
    EXPECT_EQ(ImageDigest(rgba).Error(), kBadPackage);
    rgba[7] = 255;
    EXPECT_EQ(ImageDigest(rgba).Error(), kBadPackage);
}

TEST(PackageTest, MetadataAndCountBounds)
{
    auto p = Sample();
    p.license.clear();
    EXPECT_FALSE(EncodePackage(p));
    p.license = "MIT";
    p.author = std::string("a\0b", 3);
    EXPECT_FALSE(EncodePackage(p));
    p.author = "\xff";
    EXPECT_FALSE(EncodePackage(p));
    p.author = "A";
    p.records.resize(kRecordLimit, PackageRecord{false, "", {1}});
    auto wire = EncodePackage(p).Value();
    EXPECT_TRUE(DecodePackage(wire));
    ++wire[8];
    EXPECT_EQ(DecodePackage(wire).Error(), kPackageTooLarge);
    wire[8] = 1;
    wire[12] = 255;
    EXPECT_EQ(DecodePackage(wire).Error(), kPackageTooLarge);
    EXPECT_EQ(DecodePackage(PackageBytes(kPackageLimit + 1U)).Error(), kPackageTooLarge);
}

TEST(PackageTest, CombinedRecordAndPixelBudgetOnBothPaths)
{
    DataPackage p{"a", "b", {{false, "", {1}}}, {}};
    for (const auto* path : {"a.rgba", "b.rgba"})
    {
        PackageBytes image{'R', 'G', 'B', 'A', 0, 4, 0, 0, 255, 3, 0, 0};
        image.resize(12 + 1024 * 1023 * 4, static_cast<uint8_t>(*path));
        p.assets.push_back({path, ImageDigest(image).Value(), std::move(image)});
    }
    auto& body = p.records.front().body;
    body.resize(kPayloadLimit - 2 * p.assets[0].rgba.size());
    auto wire = EncodePackage(p).Value();
    EXPECT_TRUE(DecodePackage(wire));
    body.push_back(1);
    EXPECT_EQ(EncodePackage(p).Error(), kPackageTooLarge);
    // 16 字节包头、两个单字节标签和标志、空字体之后是正文长度。
    const auto length = static_cast<uint32_t>(body.size());
    std::memcpy(wire.data() + 34, &length, sizeof(length));
    wire.insert(wire.begin() + 38, 1);
    EXPECT_EQ(DecodePackage(wire).Error(), kPackageTooLarge);
}
} // namespace
