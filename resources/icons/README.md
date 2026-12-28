# GlassPill 图标

主标的唯一原稿是 [logo/glasspill.svg](../../logo/glasspill.svg)。构建脚本直接渲染整个 SVG，保留白底、G 形环、半透明胶囊、阴影和反光。应用图标不添加角标。

| 文件 | 用途 |
|---|---|
| `glasspill.ico` | 宿主、设置中心及其标题栏、安装维护窗口、MSI 的应用列表和快捷方式 |
| `tray_light.ico`、`tray_dark.ico` | 正常状态，右下为圆点。light 是深色任务栏上的白色前景，dark 是浅色任务栏上的深色前景 |
| `tray_*_paused.ico` | 暂停状态，双竖线 |
| `tray_*_safe.ico` | 安全模式，盾牌，优先于暂停 |

托盘只提取原稿中的环和胶囊轮廓。每个 ICO 都内含 16、20、24、32、40、48、64、256 px 八帧 RGBA PNG，由 1024 px 母图分别用 Lanczos 滤镜缩小。常规构建直接使用仓库里的 ICO。

需要重新生成时，在含 Pillow 13.0.0 与 resvg-py 0.6.0 的 Python 环境中，于仓库根目录执行 `python scripts/build_icons.py`。修改 SVG 的裁剪路径标识时，需同步检查脚本的托盘取形逻辑。
