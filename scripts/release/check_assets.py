"""在构建机上核对 ICO 帧和 PE 资源原文，无需启动目标架构的可执行程序。"""

from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
SIZES = (16, 20, 24, 32, 40, 48, 64, 256)


def verify_icon(image, name):
    ico = (ROOT / "resources/icons" / name).read_bytes()
    if struct.unpack_from("<HHH", ico) != (0, 1, len(SIZES)):
        raise ValueError(f"Invalid ICO directory: {name}")
    for i, size in enumerate(SIZES):
        w, h, _, _, planes, bpp, length, start = struct.unpack_from("<BBBBHHII", ico, 6 + i * 16)
        png = ico[start:start + length]
        if ((w or 256, h or 256, planes, bpp) != (size, size, 1, 32)
                or len(png) != length or not png.startswith(b"\x89PNG\r\n\x1a\n")
                or struct.unpack_from(">IIBB", png, 16) != (size, size, 8, 6)
                or png not in image):
            raise ValueError(f"Invalid or missing PNG: {name} @ {size}")


def verify_assets(directory):
    for filename in ("GlassPill.exe", "GlassPillSettings.exe", "GlassPillInstallerActions.dll"):
        image = (directory / filename).read_bytes()
        verify_icon(image, "glasspill.ico")
        if filename == "GlassPill.exe":
            # 只读取资源目录，跨架构检查托盘没有额外图标组。
            import ctypes
            count = ctypes.windll.shell32.ExtractIconExW(str(directory / filename), -1, None, None, 0)
            if count != 1:
                raise ValueError(f"Expected one application icon group, found {count}")
        if filename == "GlassPillSettings.exe":
            for name in ("LICENSE", "THIRD_PARTY_NOTICES.txt"):
                text = (ROOT / name).read_bytes()
                if not text or text not in image:
                    raise ValueError(f"Missing embedded text: {name}")
        print(f"Checked resources: {filename}")


if __name__ == "__main__":
    verify_assets(Path(sys.argv[1]))
