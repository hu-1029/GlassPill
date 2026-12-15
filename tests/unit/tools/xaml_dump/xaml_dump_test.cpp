#include <gp/base/config/value.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/os_info.h>
#include <gp/engine/xaml/inspector.h>

#include "cli_options.h"
#include "dump_format.h"
#include "protocol.h"

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <limits>
#include <objbase.h>
#include <string>
#include <vector>

namespace
{
namespace config = gp::base::config;
namespace os = gp::base::os;
namespace xaml = gp::engine::xaml;
namespace xd = gp::tools::xaml_dump;

std::vector<xaml::ElementSnapshot> MakeSampleTree()
{
    std::vector<xaml::ElementSnapshot> nodes;

    xaml::ElementSnapshot frame;
    frame.handle = 1;
    frame.parent = 0;
    frame.threadId = 1001;
    frame.type = L"Taskbar.TaskbarFrame";
    frame.name = L"TaskbarFrame";
    frame.childCount = 2;
    frame.children = {2, 5};
    frame.inspected = true;
    frame.actualWidth = 1920.0;
    frame.actualHeight = 48.0;
    frame.opacity = 1.0;
    frame.visibility = L"Visible";
    frame.margin = {0.0, 0.0, 0.0, 0.0};
    nodes.push_back(std::move(frame));

    xaml::ElementSnapshot bg;
    bg.handle = 2;
    bg.parent = 1;
    bg.threadId = 1001;
    bg.type = L"Taskbar.TaskbarBackground";
    bg.name = L"Background";
    bg.childCount = 2;
    bg.children = {3, 4};
    bg.inspected = true;
    bg.actualWidth = 1920.0;
    bg.actualHeight = 48.0;
    bg.opacity = 0.9;
    bg.visibility = L"Visible";
    xaml::BrushSnapshot acrylic;
    acrylic.type = L"Windows.UI.Xaml.Media.AcrylicBrush";
    acrylic.color = config::Color{0x20, 0x20, 0x20, 0xFF};
    acrylic.opacity = 1.0;
    acrylic.tintOpacity = 0.8;
    acrylic.tintLuminosityOpacity = 0.85;
    acrylic.backgroundSource = L"HostBackdrop";
    acrylic.fallbackColor = config::Color{0x18, 0x18, 0x18, 0xFF};
    bg.background = std::move(acrylic);
    nodes.push_back(std::move(bg));

    xaml::ElementSnapshot rect;
    rect.handle = 3;
    rect.parent = 2;
    rect.threadId = 1001;
    rect.type = L"Windows.UI.Xaml.Shapes.Rectangle";
    rect.name = L"BackgroundFill";
    rect.childCount = 0;
    rect.inspected = true;
    rect.actualWidth = 1920.0;
    rect.actualHeight = 48.0;
    rect.opacity = 1.0;
    rect.visibility = L"Visible";
    rect.margin = {1.0, 2.0, 3.0, 4.0};
    xaml::BrushSnapshot solid;
    solid.type = L"Windows.UI.Xaml.Media.SolidColorBrush";
    solid.color = config::Color{0x10, 0x20, 0x30, 0xCC};
    solid.opacity = 1.0;
    rect.fill = std::move(solid);
    nodes.push_back(std::move(rect));

    xaml::ElementSnapshot stroke;
    stroke.handle = 4;
    stroke.parent = 2;
    stroke.threadId = 1001;
    stroke.type = L"Windows.UI.Xaml.Shapes.Rectangle";
    stroke.name = L"BackgroundStroke";
    stroke.childCount = 0;
    stroke.inspected = true;
    stroke.actualWidth = 1920.0;
    stroke.actualHeight = 1.0;
    stroke.opacity = 1.0;
    stroke.visibility = L"Visible";
    xaml::BrushSnapshot gradient;
    gradient.type = L"Windows.UI.Xaml.Media.LinearGradientBrush";
    gradient.opacity = 0.5;
    gradient.gradientStops = {{0.0, config::Color{0xFF, 0xFF, 0xFF, 0x40}},
                              {1.0, config::Color{0x00, 0x00, 0x00, 0x00}}};
    stroke.fill = std::move(gradient);
    nodes.push_back(std::move(stroke));

    xaml::ElementSnapshot tray;
    tray.handle = 5;
    tray.parent = 1;
    tray.threadId = 1002;
    tray.type = L"Windows.UI.Xaml.Controls.StackPanel";
    tray.name = L"SystemTray";
    tray.childCount = 0;
    tray.inspected = false;
    tray.actualWidth = std::numeric_limits<double>::quiet_NaN();
    tray.actualHeight = std::numeric_limits<double>::infinity();
    nodes.push_back(std::move(tray));

    return nodes;
}

xd::DumpMetadata MakeMetadata(std::wstring filter = {})
{
    xd::DumpMetadata meta;
    meta.processId = 4812;
    meta.osInfo.major = 10;
    meta.osInfo.minor = 0;
    meta.osInfo.build = 26100;
    meta.osInfo.ubr = 2605;
    meta.osInfo.displayVersion = L"24H2";
    meta.osInfo.editionId = L"Professional";
    meta.osInfo.nativeMachine = IMAGE_FILE_MACHINE_AMD64;
    meta.localTime.wYear = 2026;
    meta.localTime.wMonth = 12;
    meta.localTime.wDay = 15;
    meta.localTime.wHour = 14;
    meta.localTime.wMinute = 5;
    meta.localTime.wSecond = 9;
    meta.filter = std::move(filter);
    return meta;
}

TEST(XamlDumpFormatTest, FormatsColorFileNameAndTimestamp)
{
    EXPECT_EQ("#CC102030", xd::FormatColorArgb(config::Color{0x10, 0x20, 0x30, 0xCC}));
    EXPECT_EQ("#00000000", xd::FormatColorArgb(config::Color{0, 0, 0, 0}));
    EXPECT_EQ("x64", xd::FormatMachineArch(IMAGE_FILE_MACHINE_AMD64));
    EXPECT_EQ("arm64", xd::FormatMachineArch(IMAGE_FILE_MACHINE_ARM64));

    const auto meta = MakeMetadata();
    EXPECT_EQ(L"xaml-26100.2605-20261215-140509.json",
              xd::BuildDefaultDumpFileName(meta.osInfo.build, meta.osInfo.ubr, meta.localTime));
    EXPECT_EQ("2026-12-15T14:05:09", xd::FormatLocalTimestamp(meta.localTime));
}

TEST(XamlDumpFormatTest, ExportsFullTreeWithBrushesAndSanitizesNonFiniteNumbers)
{
    const auto tree = MakeSampleTree();
    const auto doc = xd::BuildDumpDocument(tree, MakeMetadata());

    EXPECT_EQ(1U, doc.json["schemaVersion"].get<uint32_t>());
    EXPECT_EQ("2026-12-15T14:05:09", doc.json["generatedAt"].get<std::string>());
    EXPECT_EQ(4812U, doc.json["processId"].get<uint32_t>());
    EXPECT_TRUE(doc.json["filter"].is_null());
    EXPECT_EQ(26100U, doc.json["os"]["build"].get<uint32_t>());
    EXPECT_EQ(2605U, doc.json["os"]["ubr"].get<uint32_t>());
    EXPECT_EQ("x64", doc.json["os"]["arch"].get<std::string>());

    EXPECT_EQ(5U, doc.stats.totalElements);
    EXPECT_EQ(5U, doc.stats.exportedElements);
    EXPECT_EQ(4U, doc.stats.inspectedElements);
    EXPECT_EQ(1U, doc.stats.rootCount);
    EXPECT_EQ(2U, doc.stats.uiThreadCount);

    ASSERT_EQ(1U, doc.json["roots"].size());
    const auto& root = doc.json["roots"][0];
    EXPECT_EQ("Taskbar.TaskbarFrame", root["type"].get<std::string>());
    EXPECT_EQ(2U, root["childCount"].get<uint32_t>());
    EXPECT_FALSE(root.contains("matched"));
    ASSERT_EQ(2U, root["children"].size());

    const auto& bg = root["children"][0];
    ASSERT_TRUE(bg["background"].is_object());
    EXPECT_EQ("Windows.UI.Xaml.Media.AcrylicBrush", bg["background"]["type"].get<std::string>());
    EXPECT_EQ("#FF202020", bg["background"]["color"].get<std::string>());
    EXPECT_EQ("HostBackdrop", bg["background"]["backgroundSource"].get<std::string>());
    EXPECT_DOUBLE_EQ(0.8, bg["background"]["tintOpacity"].get<double>());
    EXPECT_DOUBLE_EQ(0.85, bg["background"]["tintLuminosityOpacity"].get<double>());

    const auto& rect = bg["children"][0];
    EXPECT_EQ("BackgroundFill", rect["name"].get<std::string>());
    EXPECT_DOUBLE_EQ(1.0, rect["margin"]["left"].get<double>());
    EXPECT_DOUBLE_EQ(4.0, rect["margin"]["bottom"].get<double>());
    ASSERT_TRUE(rect["fill"].is_object());
    EXPECT_EQ("#CC102030", rect["fill"]["color"].get<std::string>());

    const auto& stroke = bg["children"][1];
    ASSERT_TRUE(stroke["fill"].is_object());
    EXPECT_TRUE(stroke["fill"]["color"].is_null());
    ASSERT_EQ(2U, stroke["fill"]["gradientStops"].size());
    EXPECT_EQ("#40FFFFFF", stroke["fill"]["gradientStops"][0]["color"].get<std::string>());

    const auto& tray = root["children"][1];
    EXPECT_FALSE(tray["inspected"].get<bool>());
    EXPECT_DOUBLE_EQ(0.0, tray["actualWidth"].get<double>());
    EXPECT_DOUBLE_EQ(0.0, tray["actualHeight"].get<double>());
}

TEST(XamlDumpFormatTest, FilterKeepsMatchingElementsAndFullAncestorChainOnly)
{
    const auto tree = MakeSampleTree();
    const auto doc = xd::BuildDumpDocument(tree, MakeMetadata(L"backgroundfill"));

    EXPECT_EQ("backgroundfill", doc.json["filter"].get<std::string>());
    EXPECT_EQ(5U, doc.stats.totalElements);
    EXPECT_EQ(3U, doc.stats.exportedElements);
    ASSERT_EQ(1U, doc.json["roots"].size());

    const auto& root = doc.json["roots"][0];
    EXPECT_FALSE(root["matched"].get<bool>());
    EXPECT_EQ(2U, root["childCount"].get<uint32_t>());
    ASSERT_EQ(1U, root["children"].size());

    const auto& bg = root["children"][0];
    EXPECT_FALSE(bg["matched"].get<bool>());
    EXPECT_EQ(2U, bg["childCount"].get<uint32_t>());
    ASSERT_EQ(1U, bg["children"].size());

    const auto& rect = bg["children"][0];
    EXPECT_TRUE(rect["matched"].get<bool>());
    EXPECT_EQ("BackgroundFill", rect["name"].get<std::string>());
}

TEST(XamlDumpFormatTest, FilterNoMatchesProducesEmptyRoots)
{
    const auto tree = MakeSampleTree();
    const auto doc = xd::BuildDumpDocument(tree, MakeMetadata(L"DoesNotExist"));
    EXPECT_EQ(5U, doc.stats.totalElements);
    EXPECT_EQ(0U, doc.stats.exportedElements);
    EXPECT_TRUE(doc.json["roots"].empty());
}

TEST(XamlDumpCliTest, ParsesValidOptionsAndRejectsMalformedArguments)
{
    {
        const std::array<const wchar_t*, 7> argv = {L"xaml_dump.exe", L"--filter",  L"Background", L"--out",
                                                    L"out.json",      L"--timeout", L"45000"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        ASSERT_EQ(xd::CliParseStatus::Ok, res.status);
        EXPECT_EQ(L"Background", res.options.filter);
        EXPECT_EQ(L"out.json", res.options.outPath);
        EXPECT_EQ(45000U, res.options.timeoutMs);
    }

    {
        const std::array<const wchar_t*, 4> argv = {L"xaml_dump.exe", L"--filter=Grid", L"--out=C:\\a.json",
                                                    L"--timeout=1000"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        ASSERT_EQ(xd::CliParseStatus::Ok, res.status);
        EXPECT_EQ(L"Grid", res.options.filter);
        EXPECT_EQ(L"C:\\a.json", res.options.outPath);
        EXPECT_EQ(1000U, res.options.timeoutMs);
    }

    {
        const std::array<const wchar_t*, 2> argv = {L"xaml_dump.exe", L"--help"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(xd::CliParseStatus::Help, res.status);
    }

    {
        const std::array<const wchar_t*, 2> argv = {L"xaml_dump.exe", L"--filter"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(xd::CliParseStatus::Error, res.status);
    }

    {
        const std::array<const wchar_t*, 3> argv = {L"xaml_dump.exe", L"--timeout", L"0"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(xd::CliParseStatus::Error, res.status);
    }

    {
        const std::array<const wchar_t*, 2> argv = {L"xaml_dump.exe", L"--unknown"};
        const auto res = xd::ParseCliOptions(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(xd::CliParseStatus::Error, res.status);
    }
}

TEST(XamlDumpProtocolTest, FixedBufferHelpersEnforceBounds)
{
    wchar_t buffer[5]{};
    EXPECT_TRUE(xd::CopyWideToFixedBuffer(L"abcd", buffer));
    EXPECT_EQ(L"abcd", xd::ReadWideFromFixedBuffer(buffer));
    EXPECT_FALSE(xd::CopyWideToFixedBuffer(L"abcde", buffer));

    const wchar_t unterminated[4] = {L'a', L'b', L'c', L'd'};
    EXPECT_EQ(L"abcd", xd::ReadWideFromFixedBuffer(unterminated));
}

TEST(XamlDumpTapDllTest, ExportsStandardComEntryPointsAndRejectsUnknownClsid)
{
    const std::wstring dllPath = gp::base::core::Utf8ToWide(GP_XAML_DUMP_TAP_PATH);
    ASSERT_FALSE(dllPath.empty());
    wil::unique_hmodule module(::LoadLibraryW(dllPath.c_str()));
    ASSERT_TRUE(module.is_valid()) << "LoadLibraryW failed: " << ::GetLastError();

    using PfnDllGetClassObject = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
    using PfnDllCanUnloadNow = HRESULT(STDAPICALLTYPE*)();
    const auto getClassObject =
        reinterpret_cast<PfnDllGetClassObject>(::GetProcAddress(module.get(), "DllGetClassObject"));
    const auto canUnloadNow = reinterpret_cast<PfnDllCanUnloadNow>(::GetProcAddress(module.get(), "DllCanUnloadNow"));
    ASSERT_NE(nullptr, getClassObject);
    ASSERT_NE(nullptr, canUnloadNow);

    EXPECT_EQ(S_OK, canUnloadNow());
    EXPECT_EQ(E_POINTER, getClassObject(xd::CLSID_GlassXamlDumpTap, IID_IClassFactory, nullptr));

    void* factory = nullptr;
    EXPECT_EQ(CLASS_E_CLASSNOTAVAILABLE, getClassObject(GUID_NULL, IID_IClassFactory, &factory));
    EXPECT_EQ(nullptr, factory);
}
} // namespace
