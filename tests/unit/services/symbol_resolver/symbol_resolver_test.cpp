#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>
#include <gp/services/symbol_resolver/pdb_parser.h>
#include <gp/services/symbol_resolver/request_processor.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <mutex>
#include <objbase.h>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <winsock2.h>
#include <ws2tcpip.h>

namespace
{

namespace ids = gp::contracts::ids;
namespace pe = gp::base::pe;
namespace sr = gp::services::symbol_resolver;

using FnGetTargetAddress = const void*(WINAPI*)() noexcept;

constexpr std::string_view kStaticFunctionName = "InternalStaticAdd";
constexpr std::string_view kDecoratedMemberName = "?MultiplyAndBias@SampleCalculator@test_fixture@gp@@QEBAHH@Z";
constexpr char kSyntheticPdbMagic[32] = "Microsoft C/C++ MSF 7.00\r\n\x1A\x44\x53\x00\x00";

std::wstring MakeUniqueToken()
{
    GUID guid{};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    std::wstring formatted = gp::base::core::FormatGuid(guid);
    std::erase(formatted, L'{');
    std::erase(formatted, L'}');
    std::erase(formatted, L'-');
    return formatted;
}

class ScopedTempDirectory
{
  public:
    ScopedTempDirectory()
    {
        wchar_t tempRoot[MAX_PATH] = {};
        const DWORD len = ::GetTempPathW(MAX_PATH, tempRoot);
        EXPECT_GT(len, 0U);
        m_path = gp::base::os::JoinPath(std::wstring_view(tempRoot, len), L"GlassPill.SymTest." + MakeUniqueToken());
        EXPECT_TRUE(gp::base::os::EnsureDirectory(m_path).Ok());
    }

    ~ScopedTempDirectory() noexcept
    {
        if (!m_path.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
        }
    }

    [[nodiscard]] const std::wstring& Path() const noexcept
    {
        return m_path;
    }

  private:
    std::wstring m_path;
};

pe::ModuleIdentity MakeSampleIdentity()
{
    pe::ModuleIdentity id;
    id.fileName = L"taskbar.view.dll";
    id.machine = IMAGE_FILE_MACHINE_AMD64;
    id.timeDateStamp = 0x5F3A2B1CU;
    id.sizeOfImage = 0x00A3C000U;
    id.pdbGuid = {
        0x11223344UL,
        0x5566U,
        0x7788U,
        {0x99U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU, 0x01U},
    };
    id.pdbAge = 0x1BU;
    id.pdbName = "D:\\agent\\_work\\out\\Taskbar.View.pdb";
    return id;
}

std::vector<std::byte> MakeSyntheticPdbBytes(size_t totalSize = 256U)
{
    std::vector<std::byte> bytes(totalSize, std::byte{0x42});
    const size_t copyLen = (totalSize < sizeof(kSyntheticPdbMagic)) ? totalSize : sizeof(kSyntheticPdbMagic);
    std::memcpy(bytes.data(), kSyntheticPdbMagic, copyLen);
    return bytes;
}

std::vector<std::byte> ReadBinaryFile(const std::wstring& path)
{
    wil::unique_hfile file(::CreateFileW(path.c_str(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
    {
        return {};
    }

    LARGE_INTEGER fileSize{};
    if (::GetFileSizeEx(file.get(), &fileSize) == FALSE || fileSize.QuadPart <= 0)
    {
        return {};
    }

    std::vector<std::byte> buffer(static_cast<size_t>(fileSize.QuadPart));
    DWORD totalRead = 0U;
    if (::ReadFile(file.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &totalRead, nullptr) == FALSE ||
        totalRead != buffer.size())
    {
        return {};
    }
    return buffer;
}

bool WriteBinaryFile(const std::wstring& path, std::span<const std::byte> data)
{
    const size_t slashPos = path.find_last_of(L"\\/");
    if (slashPos != std::wstring::npos)
    {
        if (gp::base::os::EnsureDirectory(std::wstring_view(path).substr(0U, slashPos)).Failed())
        {
            return false;
        }
    }

    wil::unique_hfile file(
        ::CreateFileW(path.c_str(), GENERIC_WRITE, 0U, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
    {
        return false;
    }

    DWORD written = 0U;
    return ::WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr) != FALSE &&
           written == data.size();
}

uint32_t ComputeModuleRva(HMODULE moduleHandle, const void* address)
{
    const auto baseAddr = reinterpret_cast<uintptr_t>(moduleHandle);
    const auto fnAddr = reinterpret_cast<uintptr_t>(address);
    EXPECT_GT(fnAddr, baseAddr);
    return static_cast<uint32_t>(fnAddr - baseAddr);
}

struct HttpResponseSpec
{
    int statusCode = 200;
    std::string statusText = "OK";
    std::string extraHeaders;
    std::vector<std::byte> body;
    bool stallUntilServerStop = false;
};

// 轻量本地 127.0.0.1 回环 HTTP 测试桩服务器，无需任何外部网络即可覆盖 WinHTTP 重定向、404、签名校验与中途取消。
class LoopbackHttpServer
{
  public:
    using HandlerFn = std::function<HttpResponseSpec(std::string_view path, std::string_view rawRequest)>;

    explicit LoopbackHttpServer(HandlerFn handler) : m_handler(std::move(handler))
    {
        WSADATA wsaData{};
        EXPECT_EQ(::WSAStartup(MAKEWORD(2, 2), &wsaData), 0);
        m_wsaInitialized = true;

        m_stopEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        m_acceptedEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        EXPECT_NE(m_stopEvent.get(), nullptr);
        EXPECT_NE(m_acceptedEvent.get(), nullptr);

        m_listenSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        EXPECT_NE(m_listenSocket, INVALID_SOCKET);

        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bindAddr.sin_port = 0U;
        EXPECT_EQ(::bind(m_listenSocket, reinterpret_cast<const sockaddr*>(&bindAddr), sizeof(bindAddr)), 0);
        EXPECT_EQ(::listen(m_listenSocket, SOMAXCONN), 0);

        sockaddr_in actualAddr{};
        int addrLen = sizeof(actualAddr);
        EXPECT_EQ(::getsockname(m_listenSocket, reinterpret_cast<sockaddr*>(&actualAddr), &addrLen), 0);
        m_port = ntohs(actualAddr.sin_port);
        EXPECT_GT(m_port, 0U);

        m_thread = std::thread([this]() { ServeLoop(); });
    }

    ~LoopbackHttpServer() noexcept
    {
        Stop();
        if (m_wsaInitialized)
        {
            (void)::WSACleanup();
        }
    }

    void Stop() noexcept
    {
        m_stopping.store(true, std::memory_order_release);
        if (m_stopEvent)
        {
            ::SetEvent(m_stopEvent.get());
        }
        SOCKET toClose = INVALID_SOCKET;
        {
            const std::lock_guard lock(m_mutex);
            toClose = std::exchange(m_listenSocket, INVALID_SOCKET);
        }
        if (toClose != INVALID_SOCKET)
        {
            ::closesocket(toClose);
        }
        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

    [[nodiscard]] uint16_t Port() const noexcept
    {
        return m_port;
    }

    [[nodiscard]] std::wstring BaseUrl() const
    {
        return std::format(L"http://127.0.0.1:{}", m_port);
    }

    [[nodiscard]] uint32_t RequestCount() const noexcept
    {
        return m_requestCount.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool WaitForFirstConnection(DWORD timeoutMs = 5000U) const noexcept
    {
        return ::WaitForSingleObject(m_acceptedEvent.get(), timeoutMs) == WAIT_OBJECT_0;
    }

    [[nodiscard]] std::string LastRawRequest() const
    {
        const std::lock_guard lock(m_mutex);
        return m_lastRawRequest;
    }

  private:
    static bool SendAll(SOCKET sock, const char* data, size_t len) noexcept
    {
        size_t offset = 0U;
        while (offset < len)
        {
            const int chunk = static_cast<int>((len - offset) > 65536U ? 65536U : (len - offset));
            const int sent = ::send(sock, data + offset, chunk, 0);
            if (sent <= 0)
            {
                return false;
            }
            offset += static_cast<size_t>(sent);
        }
        return true;
    }

    void ServeLoop()
    {
        while (!m_stopping.load(std::memory_order_acquire))
        {
            SOCKET listenSnap = INVALID_SOCKET;
            {
                const std::lock_guard lock(m_mutex);
                listenSnap = m_listenSocket;
            }
            if (listenSnap == INVALID_SOCKET)
            {
                break;
            }

            SOCKET client = ::accept(listenSnap, nullptr, nullptr);
            if (client == INVALID_SOCKET)
            {
                if (m_stopping.load(std::memory_order_acquire))
                {
                    break;
                }
                continue;
            }

            const auto closeClient = gp::base::core::MakeScopeExit([&]() noexcept { ::closesocket(client); });

            std::string reqBuf;
            std::array<char, 2048> chunk{};
            while (reqBuf.find("\r\n\r\n") == std::string::npos && reqBuf.size() < 32768U)
            {
                const int received = ::recv(client, chunk.data(), static_cast<int>(chunk.size()), 0);
                if (received <= 0)
                {
                    break;
                }
                reqBuf.append(chunk.data(), static_cast<size_t>(received));
            }

            if (reqBuf.empty())
            {
                continue;
            }

            std::string path = "/";
            const size_t firstLineEnd = reqBuf.find("\r\n");
            if (firstLineEnd != std::string::npos)
            {
                const std::string_view reqLine(reqBuf.data(), firstLineEnd);
                const size_t sp1 = reqLine.find(' ');
                size_t sp2 = std::string_view::npos;
                if (sp1 != std::string_view::npos)
                {
                    sp2 = reqLine.find(' ', sp1 + 1U);
                }
                if (sp1 != std::string_view::npos && sp2 != std::string_view::npos && sp2 > (sp1 + 1U))
                {
                    path.assign(reqLine.substr(sp1 + 1U, sp2 - sp1 - 1U));
                }
            }

            {
                const std::lock_guard lock(m_mutex);
                m_lastRawRequest = reqBuf;
            }
            m_requestCount.fetch_add(1U, std::memory_order_release);
            ::SetEvent(m_acceptedEvent.get());

            HttpResponseSpec spec{};
            if (m_handler)
            {
                spec = m_handler(path, reqBuf);
            }

            if (spec.stallUntilServerStop)
            {
                constexpr std::string_view kStallHdr =
                    "HTTP/1.1 200 OK\r\nContent-Length: 1048576\r\nConnection: close\r\n\r\n";
                (void)SendAll(client, kStallHdr.data(), kStallHdr.size());
                (void)::WaitForSingleObject(m_stopEvent.get(), 10000U);
                continue;
            }

            const std::string header =
                std::format("HTTP/1.1 {} {}\r\nContent-Length: {}\r\nConnection: close\r\n{}\r\n", spec.statusCode,
                            spec.statusText, spec.body.size(), spec.extraHeaders);
            if (SendAll(client, header.data(), header.size()) && !spec.body.empty())
            {
                (void)SendAll(client, reinterpret_cast<const char*>(spec.body.data()), spec.body.size());
            }
        }
    }

    HandlerFn m_handler;
    bool m_wsaInitialized = false;
    mutable std::mutex m_mutex;
    SOCKET m_listenSocket = INVALID_SOCKET;
    uint16_t m_port = 0U;
    std::atomic<bool> m_stopping{false};
    std::atomic<uint32_t> m_requestCount{0U};
    wil::unique_handle m_stopEvent;
    wil::unique_handle m_acceptedEvent;
    std::string m_lastRawRequest;
    std::thread m_thread;
};

struct FixtureModuleInfo
{
    wil::unique_hmodule moduleHandle;
    std::wstring dllPath;
    std::wstring pdbPath;
    pe::ModuleIdentity identity;
    uint32_t expectedStaticRva = 0U;
    uint32_t expectedMemberRva = 0U;
};

FixtureModuleInfo LoadSymbolTargetFixture()
{
    FixtureModuleInfo info;
    const auto binDirRes = gp::base::os::GetModuleDirectory(nullptr);
    EXPECT_TRUE(binDirRes.Ok());
    if (binDirRes.Failed())
    {
        return info;
    }

    info.dllPath = gp::base::os::JoinPath(binDirRes.Value(), L"gp_symbol_target.dll");
    info.pdbPath = gp::base::os::JoinPath(binDirRes.Value(), L"gp_symbol_target.pdb");

    info.moduleHandle.reset(::LoadLibraryW(info.dllPath.c_str()));
    EXPECT_NE(info.moduleHandle.get(), nullptr);
    if (!info.moduleHandle)
    {
        return info;
    }

    const auto peRes = pe::PeImage::FromModule(info.moduleHandle.get());
    EXPECT_TRUE(peRes.Ok());
    if (peRes.Failed())
    {
        return info;
    }

    // 确认两个被测目标函数确实均未出现在 PE 导出表中，证明只能经由 PDB 解析定位
    EXPECT_FALSE(peRes.Value().FindExport(kStaticFunctionName).has_value());
    EXPECT_FALSE(peRes.Value().FindExport(kDecoratedMemberName).has_value());

    const auto idRes = pe::ComputeIdentity(peRes.Value(), info.dllPath);
    EXPECT_TRUE(idRes.Ok());
    if (idRes.Ok())
    {
        info.identity = idRes.Value();
    }

    const FARPROC rawStaticProc = ::GetProcAddress(info.moduleHandle.get(), "GpGetStaticAddAddress");
    const FARPROC rawMemberProc = ::GetProcAddress(info.moduleHandle.get(), "GpGetMemberFunctionAddress");
    const auto getStaticAddr = reinterpret_cast<FnGetTargetAddress>(rawStaticProc);
    const auto getMemberAddr = reinterpret_cast<FnGetTargetAddress>(rawMemberProc);
    EXPECT_NE(getStaticAddr, nullptr);
    EXPECT_NE(getMemberAddr, nullptr);

    if (getStaticAddr != nullptr)
    {
        info.expectedStaticRva = ComputeModuleRva(info.moduleHandle.get(), getStaticAddr());
    }
    if (getMemberAddr != nullptr)
    {
        info.expectedMemberRva = ComputeModuleRva(info.moduleHandle.get(), getMemberAddr());
    }
    return info;
}

} // namespace

TEST(PdbDownloaderPureTest, BuildsStandardUrlAndLocalStorePath)
{
    const pe::ModuleIdentity id = MakeSampleIdentity();
    const std::wstring expectedSig = L"112233445566778899AABBCCDDEEFF011B";

    const auto urlRes = sr::BuildPdbDownloadUrl(id, L"https://msdl.microsoft.com/download/symbols/");
    ASSERT_TRUE(urlRes.Ok());
    EXPECT_EQ(urlRes.Value(),
              L"https://msdl.microsoft.com/download/symbols/Taskbar.View.pdb/" + expectedSig + L"/Taskbar.View.pdb");

    const auto pathRes = sr::BuildLocalPdbPath(id, L"D:/Temp/Symbols\\");
    ASSERT_TRUE(pathRes.Ok());
    EXPECT_EQ(pathRes.Value(), L"D:\\Temp\\Symbols\\Taskbar.View.pdb\\" + expectedSig + L"\\Taskbar.View.pdb");
}

TEST(PdbDownloaderPureTest, PercentEncodesSpecialCharsInUrlAndRejectsInvalidInputs)
{
    pe::ModuleIdentity spaced = MakeSampleIdentity();
    spaced.pdbName = "My App.pdb";

    const auto urlRes = sr::BuildPdbDownloadUrl(spaced, L"http://127.0.0.1:8080/symbols");
    ASSERT_TRUE(urlRes.Ok());
    EXPECT_NE(urlRes.Value().find(L"/My%20App.pdb/"), std::wstring::npos);

    const auto localRes = sr::BuildLocalPdbPath(spaced, L"C:\\SymCache");
    ASSERT_TRUE(localRes.Ok());
    EXPECT_NE(localRes.Value().find(L"\\My App.pdb\\"), std::wstring::npos);

    pe::ModuleIdentity noPdb = MakeSampleIdentity();
    noPdb.pdbName.clear();
    EXPECT_EQ(sr::BuildPdbDownloadUrl(noPdb).Error(), E_INVALIDARG);
    EXPECT_EQ(sr::BuildLocalPdbPath(noPdb, L"C:\\SymCache").Error(), E_INVALIDARG);

    pe::ModuleIdentity dotDot = MakeSampleIdentity();
    dotDot.pdbName = "..";
    EXPECT_EQ(sr::BuildPdbDownloadUrl(dotDot).Error(), E_INVALIDARG);
    EXPECT_EQ(sr::BuildLocalPdbPath(dotDot, L"C:\\SymCache").Error(), E_INVALIDARG);

    EXPECT_EQ(sr::BuildPdbDownloadUrl(spaced, L"   ").Error(), E_INVALIDARG);
    EXPECT_EQ(sr::BuildLocalPdbPath(spaced, L"").Error(), E_INVALIDARG);
}

TEST(PdbDownloaderPureTest, ValidatesMsf7SignatureHeader)
{
    const auto validBytes = MakeSyntheticPdbBytes(64U);
    EXPECT_TRUE(sr::IsValidPdbHeader(validBytes));

    const std::string_view htmlBody = "<!DOCTYPE html><html><body>404 Not Found</body></html>";
    const std::span<const std::byte> htmlSpan(reinterpret_cast<const std::byte*>(htmlBody.data()), htmlBody.size());
    EXPECT_FALSE(sr::IsValidPdbHeader(htmlSpan));

    const std::span<const std::byte> truncatedSpan(validBytes.data(), 12U);
    EXPECT_FALSE(sr::IsValidPdbHeader(truncatedSpan));
}

TEST(PdbDownloaderHttpTest, ReturnsExistingLocalPdbWithoutNetworkRequest)
{
    ScopedTempDirectory tempDir;
    const pe::ModuleIdentity id = MakeSampleIdentity();

    const auto expectedLocalRes = sr::BuildLocalPdbPath(id, tempDir.Path());
    ASSERT_TRUE(expectedLocalRes.Ok());
    ASSERT_TRUE(WriteBinaryFile(expectedLocalRes.Value(), MakeSyntheticPdbBytes()));

    LoopbackHttpServer server([](std::string_view, std::string_view) {
        return HttpResponseSpec{500, "Internal Server Error", {}, {}, false};
    });

    sr::DownloadOptions opts{};
    opts.symbolServer = server.BaseUrl();
    opts.localStore = tempDir.Path();
    opts.timeoutMs = 5000U;

    const auto dlRes = sr::DownloadPdb(id, opts);
    ASSERT_TRUE(dlRes.Ok());
    EXPECT_EQ(dlRes.Value(), expectedLocalRes.Value());
    EXPECT_EQ(server.RequestCount(), 0U);
}

TEST(PdbDownloaderHttpTest, FollowsRedirectVerifiesUserAgentAndAtomicallyRenamesPartial)
{
    ScopedTempDirectory tempDir;
    const pe::ModuleIdentity id = MakeSampleIdentity();
    const auto payload = MakeSyntheticPdbBytes(4096U);

    uint16_t boundPort = 0U;
    LoopbackHttpServer server([&](std::string_view path, std::string_view) {
        if (path.starts_with("/symbols/"))
        {
            HttpResponseSpec redirect{};
            redirect.statusCode = 302;
            redirect.statusText = "Found";
            redirect.extraHeaders = std::format("Location: http://127.0.0.1:{}/cdn/final.pdb\r\n", boundPort);
            return redirect;
        }
        HttpResponseSpec ok{};
        ok.statusCode = 200;
        ok.statusText = "OK";
        ok.body = payload;
        return ok;
    });
    boundPort = server.Port();

    sr::DownloadOptions opts{};
    opts.symbolServer = server.BaseUrl() + L"/symbols";
    opts.localStore = tempDir.Path();
    opts.timeoutMs = 10000U;

    const auto dlRes = sr::DownloadPdb(id, opts);
    ASSERT_TRUE(dlRes.Ok());
    EXPECT_GE(server.RequestCount(), 2U);

    const std::string lastHeaders = server.LastRawRequest();
    EXPECT_NE(lastHeaders.find("Microsoft-Symbol-Server/10.0.0.0"), std::string::npos);

    const auto savedBytes = ReadBinaryFile(dlRes.Value());
    EXPECT_EQ(savedBytes, payload);

    // 确认下载目录中无残留的 .partial 临时文件
    const std::filesystem::path parentPath = std::filesystem::path(dlRes.Value()).parent_path();
    for (const auto& entry : std::filesystem::directory_iterator(parentPath))
    {
        EXPECT_NE(entry.path().extension().wstring(), L".partial");
    }
}

TEST(PdbDownloaderHttpTest, Http404MapsToErrorFileNotFoundAndInvalidBodyIsRejected)
{
    ScopedTempDirectory tempDir;
    const pe::ModuleIdentity id = MakeSampleIdentity();

    {
        LoopbackHttpServer server404(
            [](std::string_view, std::string_view) { return HttpResponseSpec{404, "Not Found", {}, {}, false}; });

        sr::DownloadOptions opts{};
        opts.symbolServer = server404.BaseUrl();
        opts.localStore = gp::base::os::JoinPath(tempDir.Path(), L"store404");
        opts.timeoutMs = 5000U;

        const auto dlRes = sr::DownloadPdb(id, opts);
        ASSERT_TRUE(dlRes.Failed());
        EXPECT_EQ(dlRes.Error(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    }

    {
        LoopbackHttpServer serverBadBody([](std::string_view, std::string_view) {
            const std::string_view badHtml = "<html><body>Not a PDB file</body></html>";
            HttpResponseSpec resp{};
            resp.statusCode = 200;
            resp.statusText = "OK";
            resp.body.assign(reinterpret_cast<const std::byte*>(badHtml.data()),
                             reinterpret_cast<const std::byte*>(badHtml.data()) + badHtml.size());
            return resp;
        });

        const std::wstring badStore = gp::base::os::JoinPath(tempDir.Path(), L"storeBad");
        sr::DownloadOptions opts{};
        opts.symbolServer = serverBadBody.BaseUrl();
        opts.localStore = badStore;
        opts.timeoutMs = 5000U;

        const auto dlRes = sr::DownloadPdb(id, opts);
        ASSERT_TRUE(dlRes.Failed());
        EXPECT_EQ(dlRes.Error(), HRESULT_FROM_WIN32(ERROR_INVALID_DATA));

        const auto expectedPath = sr::BuildLocalPdbPath(id, badStore);
        ASSERT_TRUE(expectedPath.Ok());
        EXPECT_EQ(::GetFileAttributesW(expectedPath.Value().c_str()), INVALID_FILE_ATTRIBUTES);
    }
}

TEST(PdbDownloaderHttpTest, StopTokenCancelsStalledDownloadMidFlight)
{
    ScopedTempDirectory tempDir;
    const pe::ModuleIdentity id = MakeSampleIdentity();

    LoopbackHttpServer stalledServer([](std::string_view, std::string_view) {
        HttpResponseSpec stall{};
        stall.stallUntilServerStop = true;
        return stall;
    });

    std::stop_source stopSource;
    std::thread cancelThread([&]() {
        if (stalledServer.WaitForFirstConnection(5000U))
        {
            ::Sleep(30U);
            (void)stopSource.request_stop();
        }
    });

    sr::DownloadOptions opts{};
    opts.symbolServer = stalledServer.BaseUrl();
    opts.localStore = tempDir.Path();
    opts.timeoutMs = 30000U;

    const auto startTick = std::chrono::steady_clock::now();
    const auto dlRes = sr::DownloadPdb(id, opts, stopSource.get_token());
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTick).count();

    if (cancelThread.joinable())
    {
        cancelThread.join();
    }

    ASSERT_TRUE(dlRes.Failed());
    EXPECT_EQ(dlRes.Error(), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    EXPECT_LT(elapsedMs, 5000);
}

TEST(PdbParserTest, FindsUnexportedStaticFunctionAndDecoratedMemberFunction)
{
    const FixtureModuleInfo fixture = LoadSymbolTargetFixture();
    ASSERT_NE(fixture.moduleHandle.get(), nullptr);
    ASSERT_GT(fixture.expectedStaticRva, 0U);
    ASSERT_GT(fixture.expectedMemberRva, 0U);

    sr::PdbParser parser;
    ASSERT_FALSE(parser.IsOpen());
    ASSERT_EQ(parser.Open(fixture.pdbPath, fixture.identity), S_OK);
    ASSERT_TRUE(parser.IsOpen());

    const auto staticRvaRes = parser.FindRva(kStaticFunctionName, false);
    ASSERT_TRUE(staticRvaRes.Ok()) << "hr=0x" << std::hex << staticRvaRes.Error();
    EXPECT_EQ(staticRvaRes.Value(), fixture.expectedStaticRva);

    const auto memberRvaRes = parser.FindRva(kDecoratedMemberName, true);
    ASSERT_TRUE(memberRvaRes.Ok()) << "hr=0x" << std::hex << memberRvaRes.Error();
    EXPECT_EQ(memberRvaRes.Value(), fixture.expectedMemberRva);

    const auto missingUndecorated = parser.FindRva("NonExistentInternalFunction_GP", false);
    EXPECT_EQ(missingUndecorated.Error(), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));

    const auto missingDecorated = parser.FindRva("?NonExistentMethod@SampleCalculator@test_fixture@gp@@QEBAHH@Z", true);
    EXPECT_EQ(missingDecorated.Error(), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));

    parser.Close();
    EXPECT_FALSE(parser.IsOpen());
}

TEST(PdbParserTest, EnumeratesBothNameFormsAndPrivateFunctions)
{
    const auto fixture = LoadSymbolTargetFixture();
    sr::PdbParser parser;
    EXPECT_EQ(parser.EnumerateSymbols().Error(), E_HANDLE);
    ASSERT_EQ(parser.Open(fixture.pdbPath, fixture.identity), S_OK);
    EXPECT_EQ(parser.EnumerateSymbols(std::string_view("x\0y", 3)).Error(), E_INVALIDARG);
    const auto member = parser.EnumerateSymbols("SampleCalculator::MultiplyAndBias");
    ASSERT_TRUE(member.Ok()) << std::hex << member.Error();
    EXPECT_TRUE(std::any_of(member.Value().begin(), member.Value().end(), [&](const auto& item) {
        return item.decorated == kDecoratedMemberName && item.rva == fixture.expectedMemberRva &&
               item.undecorated.find("SampleCalculator::MultiplyAndBias") != std::string::npos;
    }));
    const auto local = parser.EnumerateSymbols(kStaticFunctionName);
    ASSERT_TRUE(local.Ok());
    EXPECT_TRUE(std::any_of(local.Value().begin(), local.Value().end(), [&](const auto& item) {
        return item.undecorated == kStaticFunctionName && item.rva == fixture.expectedStaticRva;
    }));
    const auto missing = parser.EnumerateSymbols("NonExistentInternalFunction_GP");
    ASSERT_TRUE(missing.Ok());
    EXPECT_TRUE(missing.Value().empty());
    const auto exact = parser.FindRva(kDecoratedMemberName, true);
    ASSERT_TRUE(exact.Ok());
    EXPECT_EQ(exact.Value(), fixture.expectedMemberRva);
}

TEST(PdbParserTest, SerializesConcurrentDbghelpQueriesAcrossThreads)
{
    const FixtureModuleInfo fixture = LoadSymbolTargetFixture();
    ASSERT_NE(fixture.moduleHandle.get(), nullptr);

    std::atomic<bool> allMatched{true};
    std::vector<std::thread> workers;
    workers.reserve(4U);
    for (size_t t = 0U; t < 4U; ++t)
    {
        workers.emplace_back([&]() {
            sr::PdbParser localParser;
            if (FAILED(localParser.Open(fixture.pdbPath, fixture.identity)))
            {
                allMatched.store(false, std::memory_order_relaxed);
                return;
            }
            for (int iter = 0; iter < 25; ++iter)
            {
                const auto r1 = localParser.FindRva(kStaticFunctionName, false);
                const auto r2 = localParser.FindRva(kDecoratedMemberName, true);
                if (r1.Failed() || r2.Failed() || r1.Value() != fixture.expectedStaticRva ||
                    r2.Value() != fixture.expectedMemberRva)
                {
                    allMatched.store(false, std::memory_order_relaxed);
                    return;
                }
            }
        });
    }

    for (auto& th : workers)
    {
        th.join();
    }
    EXPECT_TRUE(allMatched.load());
}

TEST(RequestProcessorTest, ProcessesRequestsViaPrepopulatedLocalStoreAndWritesNegativeCache)
{
    ScopedTempDirectory tempDir;
    const FixtureModuleInfo fixture = LoadSymbolTargetFixture();
    ASSERT_NE(fixture.moduleHandle.get(), nullptr);

    const std::wstring cacheDir = gp::base::os::JoinPath(tempDir.Path(), L"cache");
    const std::wstring localStore = gp::base::os::JoinPath(tempDir.Path(), L"symbols");
    const std::wstring requestFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolRequestFile);
    const std::wstring cacheFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolCacheFile);

    // 预置符号服务器目录层级结构 <localStore>\<pdbName>\<GUID><age>\<pdbName>，跳过网络下载
    const auto stagedPdbRes = sr::BuildLocalPdbPath(fixture.identity, localStore);
    ASSERT_TRUE(stagedPdbRes.Ok());
    const auto rawPdbBytes = ReadBinaryFile(fixture.pdbPath);
    ASSERT_FALSE(rawPdbBytes.empty());
    ASSERT_TRUE(WriteBinaryFile(stagedPdbRes.Value(), rawPdbBytes));

    const std::wstring prefix = L"Test." + MakeUniqueToken() + L".";
    const sr::ProcessorEventNames eventNames = sr::ProcessorEventNames::WithPrefix(prefix);

    auto reqEventRes = gp::base::ipc::NamedEvent::Create(eventNames.requestEventName, false, false);
    auto respEventRes = gp::base::ipc::NamedEvent::Create(eventNames.responseEventName, false, false);
    ASSERT_TRUE(reqEventRes.Ok());
    ASSERT_TRUE(respEventRes.Ok());

    sr::ProcessorPaths paths{};
    paths.requestFilePath = requestFile;
    paths.cacheFilePath = cacheFile;
    paths.localSymbolStore = localStore;
    paths.symbolServer = L"http://127.0.0.1:1"; // 预置 localStore 命中，不会发起任何网络访问

    sr::RequestProcessor processor;
    ASSERT_EQ(processor.Start(paths, eventNames), S_OK);
    ASSERT_TRUE(processor.IsRunning());

    const std::wstring validCacheKey = fixture.identity.ToCacheKey();
    const std::wstring tamperedKey = L"tampered.dll|0000|00000000|00001000|DEADBEEF1";
    ASSERT_FALSE(validCacheKey.empty());

    const std::array<pe::SymbolRequest, 4> requests = {{
        {fixture.dllPath, validCacheKey, std::string(kStaticFunctionName)},
        {fixture.dllPath, validCacheKey, std::string(kDecoratedMemberName)},
        {fixture.dllPath, validCacheKey, "MissingSymbol_ShouldBeNegativeCached"},
        {fixture.dllPath, tamperedKey, std::string(kStaticFunctionName)},
    }};

    ASSERT_EQ(pe::AppendRequests(requestFile, requests, eventNames.requestMutexName), S_OK);
    ASSERT_EQ(reqEventRes.Value().Set(), S_OK);

    EXPECT_EQ(respEventRes.Value().Wait(10000U), gp::base::ipc::WaitResult::Signaled);

    processor.Stop();
    EXPECT_FALSE(processor.IsRunning());

    // 验证请求队列已被清空
    const auto remainingReqs = pe::ReadRequests(requestFile, eventNames.requestMutexName);
    ASSERT_TRUE(remainingReqs.Ok());
    EXPECT_TRUE(remainingReqs.Value().empty());

    // 验证偏移缓存：命中符号写入真实 RVA、不存在符号写入负缓存标记、cacheKey 不匹配项被安全跳过
    pe::CacheLoadStatus loadStatus = pe::CacheLoadStatus::IoError;
    const pe::SymbolCache cache = pe::SymbolCache::Load(cacheFile, &loadStatus);
    EXPECT_EQ(loadStatus, pe::CacheLoadStatus::Ok);

    const auto cachedStatic = cache.Lookup(validCacheKey, kStaticFunctionName);
    ASSERT_TRUE(cachedStatic.has_value());
    EXPECT_EQ(*cachedStatic, fixture.expectedStaticRva);

    const auto cachedMember = cache.Lookup(validCacheKey, kDecoratedMemberName);
    ASSERT_TRUE(cachedMember.has_value());
    EXPECT_EQ(*cachedMember, fixture.expectedMemberRva);

    const auto cachedMissing = cache.Lookup(validCacheKey, "MissingSymbol_ShouldBeNegativeCached");
    ASSERT_TRUE(cachedMissing.has_value());
    EXPECT_EQ(*cachedMissing, sr::kSymbolNotFoundRva);

    const auto skippedTampered = cache.Lookup(tamperedKey, kStaticFunctionName);
    EXPECT_FALSE(skippedTampered.has_value());
}

TEST(RequestProcessorTest, DownloadsFromLocalHttpSymbolServerAndStopCancelsMidDownload)
{
    ScopedTempDirectory tempDir;
    const FixtureModuleInfo fixture = LoadSymbolTargetFixture();
    ASSERT_NE(fixture.moduleHandle.get(), nullptr);

    const auto rawPdbBytes = ReadBinaryFile(fixture.pdbPath);
    ASSERT_FALSE(rawPdbBytes.empty());

    // 1. 完整 HTTP 下载 -> 解析 -> 缓存 -> 响应闭环
    {
        LoopbackHttpServer httpSymSrv([&](std::string_view path, std::string_view) {
            if (path.ends_with(".pdb"))
            {
                return HttpResponseSpec{200, "OK", {}, rawPdbBytes, false};
            }
            return HttpResponseSpec{404, "Not Found", {}, {}, false};
        });

        const std::wstring cacheDir = gp::base::os::JoinPath(tempDir.Path(), L"http_cache");
        const std::wstring localStore = gp::base::os::JoinPath(tempDir.Path(), L"http_symbols");
        const std::wstring requestFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolRequestFile);
        const std::wstring cacheFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolCacheFile);
        const std::wstring prefix = L"HttpTest." + MakeUniqueToken() + L".";
        const sr::ProcessorEventNames eventNames = sr::ProcessorEventNames::WithPrefix(prefix);

        auto reqEventRes = gp::base::ipc::NamedEvent::Create(eventNames.requestEventName, false, false);
        auto respEventRes = gp::base::ipc::NamedEvent::Create(eventNames.responseEventName, false, false);
        ASSERT_TRUE(reqEventRes.Ok());
        ASSERT_TRUE(respEventRes.Ok());

        sr::ProcessorPaths paths{};
        paths.requestFilePath = requestFile;
        paths.cacheFilePath = cacheFile;
        paths.localSymbolStore = localStore;
        paths.symbolServer = httpSymSrv.BaseUrl();
        paths.downloadTimeoutMs = 10000U;

        sr::RequestProcessor processor;
        ASSERT_EQ(processor.Start(paths, eventNames), S_OK);

        const std::wstring cacheKey = fixture.identity.ToCacheKey();
        const std::array<pe::SymbolRequest, 1> reqs = {{
            {fixture.dllPath, cacheKey, std::string(kStaticFunctionName)},
        }};
        ASSERT_EQ(pe::AppendRequests(requestFile, reqs, eventNames.requestMutexName), S_OK);
        ASSERT_EQ(reqEventRes.Value().Set(), S_OK);

        EXPECT_EQ(respEventRes.Value().Wait(10000U), gp::base::ipc::WaitResult::Signaled);
        processor.Stop();

        EXPECT_EQ(httpSymSrv.RequestCount(), 1U);
        const pe::SymbolCache cache = pe::SymbolCache::Load(cacheFile);
        const auto cachedRva = cache.Lookup(cacheKey, kStaticFunctionName);
        ASSERT_TRUE(cachedRva.has_value());
        EXPECT_EQ(*cachedRva, fixture.expectedStaticRva);
    }

    // 2. 下载中途挂起时调用 Stop() 立即通过 stop_token 取消并退出
    {
        LoopbackHttpServer stalledSymSrv([](std::string_view, std::string_view) {
            HttpResponseSpec stall{};
            stall.stallUntilServerStop = true;
            return stall;
        });

        const std::wstring cacheDir = gp::base::os::JoinPath(tempDir.Path(), L"cancel_cache");
        const std::wstring localStore = gp::base::os::JoinPath(tempDir.Path(), L"cancel_symbols");
        const std::wstring requestFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolRequestFile);
        const std::wstring cacheFile = gp::base::os::JoinPath(cacheDir, ids::kSymbolCacheFile);
        const std::wstring prefix = L"CancelTest." + MakeUniqueToken() + L".";
        const sr::ProcessorEventNames eventNames = sr::ProcessorEventNames::WithPrefix(prefix);

        const std::wstring cacheKey = fixture.identity.ToCacheKey();
        const std::array<pe::SymbolRequest, 1> reqs = {{
            {fixture.dllPath, cacheKey, std::string(kStaticFunctionName)},
        }};
        ASSERT_TRUE(gp::base::os::EnsureDirectory(cacheDir).Ok());
        ASSERT_EQ(pe::AppendRequests(requestFile, reqs, eventNames.requestMutexName), S_OK);

        sr::ProcessorPaths paths{};
        paths.requestFilePath = requestFile;
        paths.cacheFilePath = cacheFile;
        paths.localSymbolStore = localStore;
        paths.symbolServer = stalledSymSrv.BaseUrl();
        paths.downloadTimeoutMs = 30000U;

        sr::RequestProcessor processor;
        ASSERT_EQ(processor.Start(paths, eventNames), S_OK);
        ASSERT_TRUE(stalledSymSrv.WaitForFirstConnection(5000U));

        const auto stopBegin = std::chrono::steady_clock::now();
        processor.Stop();
        const auto stopElapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stopBegin).count();

        EXPECT_FALSE(processor.IsRunning());
        EXPECT_LT(stopElapsedMs, 5000);
    }
}
