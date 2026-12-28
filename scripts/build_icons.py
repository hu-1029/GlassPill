"""直接渲染品牌 SVG。仅托盘使用单色轮廓与状态角标。"""

from io import BytesIO
from pathlib import Path
import struct
from xml.etree import ElementTree

from PIL import Image
from resvg_py import svg_to_bytes

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "resources/icons"
SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
MASTER = 1024


def render(svg):
    png = svg_to_bytes(svg_string=svg, width=MASTER, height=MASTER, skip_system_fonts=True)
    return Image.open(BytesIO(png)).convert("RGBA")


def tray_masks(svg):
    # 使用原稿中的环与胶囊裁剪路径，避免手工重画品牌轮廓。
    root = ElementTree.fromstring(svg)
    shapes = []
    for part in ("ring", "pill"):
        clip = root.find(f".//{{*}}clipPath[@id='glf-{part}-clip']")
        if clip is None or not len(clip):
            raise ValueError(f"Missing SVG clip for {part}")
        shapes.extend(ElementTree.tostring(node, encoding="unicode") for node in clip)

    # 16 单位网格便于对齐托盘小尺寸像素。透明隔离线不依赖任务栏背景色。
    badges = {
        "": '<circle cx="13.7" cy="13.6" r="1.9"/>',
        "_paused": '<path d="M11 11h2v5h-2z M14 11h2v5h-2z"/>',
        "_safe": '<path fill-rule="evenodd" d="M13 9.5l3 1v1.4Q16 14.5 13 16Q10 14.5 10 11.9v-1.4z'
                 ' M13 11v3.4Q14.8 13.2 14.8 11.6z"/>',
    }
    for suffix, badge in badges.items():
        symbol = f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
          <mask id="keep" maskUnits="userSpaceOnUse" x="0" y="0" width="256" height="256">
            <rect width="256" height="256" fill="white"/>
            <g transform="scale(16)" stroke="black" stroke-width="2" stroke-linejoin="round">{badge}</g>
          </mask>
          <g mask="url(#keep)">{''.join(shapes)}</g>
          <g transform="scale(16)">{badge}</g>
        </svg>"""
        yield suffix, render(symbol).getchannel("A")


def write_icon(name, master, ink=None):
    # 独立缩放每帧，不串联缩图。256 在 ICO 的单字节宽高字段中记为 0。
    index = bytearray(struct.pack("<HHH", 0, 1, len(SIZES)))
    data = BytesIO()
    for size in SIZES:
        frame = master.resize((size, size), Image.Resampling.LANCZOS)
        if ink is not None:
            alpha = frame
            frame = Image.new("RGB", alpha.size, ink)
            frame.putalpha(alpha)
        offset = data.tell()
        frame.save(data, "PNG", compress_level=9)
        index.extend(struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32,
                                 data.tell() - offset, 6 + 16 * len(SIZES) + offset))
    (OUTPUT / f"{name}.ico").write_bytes(index + data.getvalue())


if __name__ == "__main__":
    original = (ROOT / "logo/glasspill.svg").read_text(encoding="utf-8")
    write_icon("glasspill", render(original))
    for state, mask in tray_masks(original):
        write_icon("tray_dark" + state, mask, (21, 26, 36))
        write_icon("tray_light" + state, mask, (255, 255, 255))
