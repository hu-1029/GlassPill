"""使用真实 DLL/PDB 和独立临时目录检查 sym_probe 命令行。"""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zlib


BIN = Path(sys.argv[1]).resolve()
DLL = BIN / "gp_symbol_target.dll"
PROBE = BIN / "sym_probe.exe"


def run(*args, status=0):
    result = subprocess.run([PROBE, *args], capture_output=True, timeout=90)
    assert result.returncode == status, (args, result.returncode, result.stderr)
    if status in (1, 2):
        assert result.stderr and not result.stdout
    return result.stdout.decode("utf-8")


def query(*args, **kwargs):
    return json.loads(run(*args, "--json", **kwargs))


def check_cli(root):
    info = query("info", DLL)
    assert info["machine"] == 0x8664 and info["sizeOfImage"] > 0
    assert info["pdbName"] == "gp_symbol_target.pdb"
    assert info["guid"] and info["age"] and info["timeDateStamp"]
    signature = info["cacheKey"].split("|")[-1]
    pdb = info["pdbName"]
    assert info["url"].endswith(f"/{pdb}/{signature}/{pdb}")
    target = root / pdb / signature / pdb
    target.parent.mkdir(parents=True)
    shutil.copyfile(BIN / pdb, target)
    store = ["--store", root]

    names = ["InternalStaticAdd", "MissingSymbol_GP", "GpInvokeStaticAdd"]
    results = query("resolve", DLL, *names, *store, status=3)
    assert [item["symbol"] for item in results] == names
    assert results[0]["rva"] > 0 and results[1]["rva"] is None and results[2]["rva"] > 0
    assert "NOT FOUND" in run("resolve", DLL, names[1], *store, status=3)
    raw = "?MultiplyAndBias@SampleCalculator@test_fixture@gp@@QEBAHH@Z"
    member = query("resolve", DLL, raw, "--decorated", *store)[0]
    matches = query("search", DLL, "?MultiplyAndBias@", *store)
    assert any(m["decorated"] == raw and "SampleCalculator::MultiplyAndBias" in m["undecorated"]
               and m["rva"] == member["rva"] for m in matches)
    assert query("search", DLL, names[1], *store) == []

    hits = query("pattern", DLL, "D0 66 ?? 88 99 AA")
    assert len(hits) == 2 and hits[1] - hits[0] == 6
    assert 0 < hits[0] < hits[1] < info["sizeOfImage"]
    assert len(query("pattern", DLL, "FF")) > 2
    run("pattern", DLL, "GG", "--json", status=1)
    run("resolve", DLL, names[0], "--store", "--json", status=2)
    run("info", DLL, "--decorated", status=2)

    cache = root / "symbols.cache"
    name = '测试"符号\\A'
    body = (f'GPSYMCACHE 1\n{info["cacheKey"]}\t{name}\t1AB\n'
            'other.dll|8664|00000000|00001000|0\tMissing\tFFFFFFFF\n').encode("utf-8")
    cache.write_bytes(body + f"#crc32 {zlib.crc32(body):08X}\n".encode())
    assert query("cache", cache, "--module", "SYMBOL_target") == [
        {"cacheKey": info["cacheKey"], "symbol": name, "rva": 0x1AB}
    ]
    assert query("cache", cache, "--module", "other")[0]["rva"] is None
    assert query("cache", cache, "--module", "8664") == []
    assert "NOT FOUND" in run("cache", cache)
    cache.write_bytes(cache.read_bytes().replace(b"1AB", b"1AC"))
    run("cache", cache, "--json", status=1)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="GP 符号 ") as directory:
        check_cli(Path(directory))
