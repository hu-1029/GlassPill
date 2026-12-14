#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pattern.h>
#include <gp/base/pe/pe_image.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>
#include <gp/services/symbol_resolver/pdb_parser.h>
#include <gp/services/symbol_resolver/request_processor.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace
{
namespace core = gp::base::core;
namespace pe = gp::base::pe;
namespace sr = gp::services::symbol_resolver;
using Json = nlohmann::json;
using core::WideToUtf8;

constexpr std::string_view kUsage = R"(Usage: sym_probe.exe <command> [arguments] [--json]
  info    <dll>
  resolve <dll> <symbol> [symbol ...] [--decorated] [--store <dir>]
  search  <dll> <keyword> [--store <dir>]
  pattern <dll> "<hex bytes with ? or ??>"
  cache   <file> [--module <keyword>]
)";

struct Options
{
    std::wstring_view command;
    std::wstring_view path;
    std::wstring_view store;
    std::wstring module;
    std::vector<std::string> args;
    bool decorated = false;
    bool json = false;
};

bool ParseOptions(int argc, wchar_t** argv, Options& opts)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring_view arg(argv[i]);
        if (arg == L"--json" && !opts.json)
        {
            opts.json = true;
        }
        else if (arg == L"--decorated" && opts.command == L"resolve" && !opts.decorated)
        {
            opts.decorated = true;
        }
        else if (arg == L"--store" || arg == L"--module")
        {
            if (++i >= argc)
            {
                return false;
            }
            const std::wstring_view value(argv[i]);
            if (value.empty() || value.starts_with(L"--"))
            {
                return false;
            }
            if (arg == L"--module" && opts.command == L"cache" && opts.module.empty())
            {
                opts.module = core::ToLower(value);
            }
            else if (arg == L"--store" && (opts.command == L"search" || opts.command == L"resolve") &&
                     opts.store.empty())
            {
                opts.store = value;
            }
            else
            {
                return false;
            }
        }
        else if (arg.empty() || arg.starts_with(L"--"))
        {
            return false;
        }
        else if (opts.command.empty())
        {
            opts.command = arg;
        }
        else if (opts.path.empty())
        {
            opts.path = arg;
        }
        else if (opts.args.emplace_back(WideToUtf8(arg)).empty())
        {
            return false;
        }
    }
    return !opts.path.empty() &&
           (((opts.command == L"info" || opts.command == L"cache") && opts.args.empty()) ||
            ((opts.command == L"search" || opts.command == L"pattern") && opts.args.size() == 1U) ||
            (opts.command == L"resolve" && !opts.args.empty()));
}

// 管道和文件直接写 UTF-8，控制台走宽字符接口，避免更改调用者的代码页。
bool Write(FILE* stream, std::string_view text)
{
    HANDLE handle = ::GetStdHandle(stream == stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (!::GetConsoleMode(handle, &mode))
    {
        return std::fwrite(text.data(), 1, text.size(), stream) == text.size() && std::fflush(stream) == 0;
    }
    const auto wide = core::Utf8ToWide(text);
    if (wide.empty() && !text.empty())
    {
        return false;
    }
    size_t offset = 0;
    while (offset < wide.size())
    {
        const auto count = static_cast<DWORD>(std::min<size_t>(16384U, wide.size() - offset));
        DWORD written = 0;
        if (!::WriteConsoleW(handle, wide.data() + offset, count, &written, nullptr) || written == 0U)
        {
            return false;
        }
        offset += written;
    }
    return true;
}

int Error(std::string_view message, HRESULT hr = S_OK)
{
    const auto detail = FAILED(hr) ? " - " + WideToUtf8(core::FormatHResult(hr)) : std::string{};
    Write(stderr, std::format("sym_probe: {}{}\n", message, detail));
    return 1;
}

int Print(std::string_view text, int status = 0)
{
    return Write(stdout, text) ? status : Error("cannot write output");
}

int Info(const Options& opts, const pe::ModuleIdentity& id)
{
    const auto key = WideToUtf8(id.ToCacheKey());
    const auto guid = WideToUtf8(core::FormatGuid(id.pdbGuid));
    std::string url;
    if (!id.pdbName.empty())
    {
        const auto result = sr::BuildPdbDownloadUrl(id);
        if (!result)
        {
            return Error("cannot build PDB URL", result.Error());
        }
        url = WideToUtf8(result.Value());
    }
    if (opts.json)
    {
        const Json data = {{"machine", id.machine},
                           {"timeDateStamp", id.timeDateStamp},
                           {"sizeOfImage", id.sizeOfImage},
                           {"pdbName", id.pdbName},
                           {"guid", guid},
                           {"age", id.pdbAge},
                           {"cacheKey", key},
                           {"url", url}};
        return Print(data.dump() + "\n");
    }
    return Print(std::format("Machine: 0x{:04X}\nTimeDateStamp: 0x{:08X}\nSizeOfImage: 0x{:08X}\n"
                             "PDB: {}\nGUID: {}\nAge: {}\ncacheKey: {}\nURL: {}\n",
                             id.machine, id.timeDateStamp, id.sizeOfImage, id.pdbName, guid, id.pdbAge, key, url));
}

int Pattern(const Options& opts, const pe::PeImage& image)
{
    const auto pattern = pe::ParsePattern(opts.args.front());
    if (!pattern)
    {
        return Error("invalid pattern", pattern.Error());
    }
    // 库默认在第 2 个结果处停止；这里需要列举所有匹配，包括重叠匹配。
    const auto hits = pe::ScanImage(image, pattern.Value(), image.SizeOfImage());
    std::string output = opts.json ? "[" : "";
    for (const auto address : hits)
    {
        const auto rva = static_cast<uint32_t>(address - image.BaseAddress());
        if (opts.json)
        {
            if (output.size() > 1U)
            {
                output += ',';
            }
            output += std::to_string(rva);
        }
        else
        {
            output += std::format("0x{:08X}\n", rva);
        }
    }
    if (opts.json)
    {
        output += "]\n";
    }
    return Print(output);
}

int Cache(const Options& opts)
{
    const auto cache = pe::SymbolCache::Load(opts.path);
    if (cache.LastLoadStatus() != pe::CacheLoadStatus::Ok)
    {
        return Error(cache.LastLoadError());
    }
    Json rows = Json::array();
    std::string text;
    const HRESULT hr = cache.ForEachEntry([&](std::wstring_view key, std::string_view symbol, uint32_t rva) {
        if (!opts.module.empty() &&
            core::ToLower(key.substr(0, key.find(L'|'))).find(opts.module) == std::wstring::npos)
        {
            return;
        }
        const bool missing = rva == sr::kSymbolNotFoundRva;
        if (opts.json)
        {
            rows.push_back(
                {{"cacheKey", WideToUtf8(key)}, {"symbol", symbol}, {"rva", missing ? Json(nullptr) : Json(rva)}});
        }
        else
        {
            text += std::format("{}\t{}\t{}\n", WideToUtf8(key), symbol,
                                missing ? "NOT FOUND" : std::format("0x{:08X}", rva));
        }
    });
    if (FAILED(hr))
    {
        return Error("cannot enumerate cache", hr);
    }
    return Print(opts.json ? rows.dump() + "\n" : text);
}

int Search(const Options& opts, const sr::PdbParser& parser)
{
    const auto symbols = parser.EnumerateSymbols(opts.args.front());
    if (!symbols)
    {
        return Error("cannot enumerate PDB", symbols.Error());
    }
    Json rows = Json::array();
    std::string text;
    for (const auto& item : symbols.Value())
    {
        if (opts.json)
        {
            rows.push_back({{"decorated", item.decorated}, {"undecorated", item.undecorated}, {"rva", item.rva}});
        }
        else
        {
            text += std::format("{}\t{}\t0x{:08X}\n", item.decorated, item.undecorated, item.rva);
        }
    }
    return Print(opts.json ? rows.dump() + "\n" : text);
}

int Resolve(const Options& opts, const sr::PdbParser& parser)
{
    Json rows = Json::array();
    std::string text;
    bool missing = false;
    for (const auto& name : opts.args)
    {
        const auto rva = parser.FindRva(name, opts.decorated);
        if (!rva && rva.Error() != HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        {
            return Error("cannot resolve " + name, rva.Error());
        }
        missing = missing || !rva;
        if (opts.json)
        {
            rows.push_back({{"symbol", name}, {"rva", rva ? Json(rva.Value()) : Json(nullptr)}});
        }
        else
        {
            text += std::format("{}\t{}\n", name, rva ? std::format("0x{:08X}", rva.Value()) : "NOT FOUND");
        }
    }
    return Print(opts.json ? rows.dump() + "\n" : text, missing ? 3 : 0);
}

int Probe(const Options& opts)
{
    if (opts.command == L"cache")
    {
        return Cache(opts);
    }
    const auto image = pe::PeImage::FromFile(opts.path);
    if (!image)
    {
        return Error("cannot read PE image", image.Error());
    }
    if (opts.command == L"pattern")
    {
        return Pattern(opts, image.Value());
    }
    const auto identity = pe::ComputeIdentity(image.Value(), opts.path);
    if (!identity)
    {
        return Error("cannot compute module identity", identity.Error());
    }
    const auto& id = identity.Value();
    if (opts.command == L"info")
    {
        return Info(opts, id);
    }
    if (id.pdbName.empty())
    {
        return Error("module has no CodeView PDB identity");
    }

    sr::DownloadOptions download;
    if (opts.store.empty())
    {
        const auto root = gp::base::os::GetKnownFolder(FOLDERID_LocalAppData);
        if (!root)
        {
            return Error("cannot locate LocalAppData", root.Error());
        }
        download.localStore = gp::base::os::JoinPath(root.Value(), L"GlassPill", L"symbols");
    }
    else
    {
        download.localStore = std::filesystem::absolute(opts.store).wstring();
    }
    const auto path = sr::DownloadPdb(id, download);
    if (!path)
    {
        return Error("cannot download " + id.pdbName, path.Error());
    }
    sr::PdbParser parser;
    const HRESULT hr = parser.Open(path.Value(), id);
    if (FAILED(hr))
    {
        return Error("cannot open PDB", hr);
    }
    return opts.command == L"search" ? Search(opts, parser) : Resolve(opts, parser);
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc == 2 && (std::wstring_view(argv[1]) == L"--help" || std::wstring_view(argv[1]) == L"-h"))
        {
            return Print(kUsage);
        }
        Options opts;
        if (!ParseOptions(argc, argv, opts))
        {
            Write(stderr, kUsage);
            return 2;
        }
        return Probe(opts);
    }
    catch (const std::exception& ex)
    {
        return Error(ex.what());
    }
    catch (...)
    {
        return Error("unexpected failure");
    }
}
