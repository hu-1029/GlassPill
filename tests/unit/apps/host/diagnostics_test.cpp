#include "diagnostic_archive.h"

#include <gtest/gtest.h>

#include <array>
#include <utility>

namespace
{
using gp::apps::host::DiagnosticArchive;
using gp::apps::host::PrivacyNames;

TEST(DiagnosticsPrivacy, MasksChineseSpacesMixedCaseAndUnc)
{
    const PrivacyNames names{L"李 明", L"WORK-PC", L"李 明.001", L"work-pc"};
    EXPECT_EQ(R"(C:\Users\<USER>\app \\<PC>\Users\<USER>\logs)",
              names.Redact(R"(C:\Users\李 明\app \\wOrK-Pc\Users\李 明.001\logs)"));
    const PrivacyNames other{L"Ann Lee", L"Desk-01", L"ann.lee", L"desk-01-long"};
    EXPECT_EQ(R"(D:/USERS/<USER>/x C:\\Users\\<USER>\\y <PC> <PC>)",
              other.Redact(R"(D:/USERS/aNN lEe/x C:\\Users\\ANN.LEE\\y DESK-01-long Desk-01)"));
    EXPECT_EQ("unchanged", other.Redact("unchanged"));
    EXPECT_THROW((void)other.Redact("\xff"), std::exception);
}

TEST(DiagnosticsPrivacy, NeverRescansPlaceholders)
{
    const PrivacyNames names{L"user", L"pc", {}, {}};
    EXPECT_EQ("<USER>@<PC> <USER>", names.Redact("USER@pC user"));
}

uint32_t Read(const std::string& data, size_t offset, size_t width = 4)
{
    uint32_t result = 0;
    for (size_t i = 0; i < width; ++i)
        result |= static_cast<uint32_t>(static_cast<uint8_t>(data.at(offset + i))) << (8 * i);
    return result;
}

TEST(DiagnosticsZip, ThreeFilesRoundTripViaCentralDirectory)
{
    const std::array<std::string, 3> names = {"a.log", "logs/中文.log", "crashes/c.txt"};
    const std::array<std::string, 3> data = {"123456789", "hello", ""};
    const std::array<uint32_t, 3> crc = {0xcbf43926U, 0x3610a686U, 0U};
    DiagnosticArchive archive;
    for (size_t i = 0; i < names.size(); ++i)
        archive.Add(names[i], data[i]);
    const auto zip = std::move(archive).Finish();
    ASSERT_GE(zip.size(), 22U);
    const auto end = zip.size() - 22;
    ASSERT_EQ(0x06054b50U, Read(zip, end));
    EXPECT_EQ(3U, Read(zip, end + 8, 2));
    EXPECT_EQ(3U, Read(zip, end + 10, 2));
    size_t directory = Read(zip, end + 16);
    const size_t directoryStart = directory;
    EXPECT_EQ(end, directory + Read(zip, end + 12));
    size_t local = 0;
    for (size_t i = 0; i < names.size(); ++i)
    {
        ASSERT_EQ(0x02014b50U, Read(zip, directory));
        ASSERT_EQ(local, Read(zip, directory + 42));
        ASSERT_EQ(0x04034b50U, Read(zip, local));
        EXPECT_EQ(0x800U, Read(zip, local + 6, 2));
        EXPECT_EQ(0U, Read(zip, local + 8, 2));
        EXPECT_EQ(crc[i], Read(zip, local + 14));
        EXPECT_EQ(data[i].size(), Read(zip, local + 18));
        EXPECT_EQ(data[i].size(), Read(zip, local + 22));
        EXPECT_EQ(zip.substr(local + 4, 26), zip.substr(directory + 6, 26));
        const auto length = Read(zip, directory + 28, 2);
        EXPECT_EQ(names[i], zip.substr(directory + 46, length));
        EXPECT_EQ(names[i], zip.substr(local + 30, length));
        local += 30 + length + Read(zip, local + 28, 2);
        EXPECT_EQ(data[i], zip.substr(local, data[i].size()));
        local += data[i].size();
        directory += 46 + length + Read(zip, directory + 30, 2) + Read(zip, directory + 32, 2);
    }
    EXPECT_EQ(directoryStart, local);
    EXPECT_EQ(end, directory);
}

TEST(DiagnosticsZip, RejectsTraversalAndAbsoluteNames)
{
    DiagnosticArchive archive;
    EXPECT_THROW(archive.Add("../private.txt", ""), std::exception);
    EXPECT_THROW(archive.Add("C:/private.txt", ""), std::exception);
}
} // namespace
