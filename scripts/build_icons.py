"""直接渲染品牌 SVG。应用和托盘共用一个多尺寸图标。"""

from io import BytesIO
from pathlib import Path
import struct

from PIL import Image
from resvg_py import svg_to_bytes

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "resources/icons"
SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
MASTER = 1024


def render(svg):
    png = svg_to_bytes(svg_string=svg, width=MASTER, height=MASTER, skip_system_fonts=True)
    return Image.open(BytesIO(png)).convert("RGBA")


def write_icon(master):
    # 独立缩放每帧，不串联缩图。256 在 ICO 的单字节宽高字段中记为 0。
    index = bytearray(struct.pack("<HHH", 0, 1, len(SIZES)))
    data = BytesIO()
    for size in SIZES:
        frame = master.resize((size, size), Image.Resampling.LANCZOS)
        offset = data.tell()
        frame.save(data, "PNG", compress_level=9)
        index.extend(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32,
                                 data.tell() - offset, 6 + 16 * len(SIZES) + offset))
    (OUTPUT / "glasspill.ico").write_bytes(index + data.getvalue())


if __name__ == "__main__":
    original = (ROOT / "logo/glasspill.svg").read_text(encoding="utf-8")
    write_icon(render(original))
