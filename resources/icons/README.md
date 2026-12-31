# GlassPill 图标

宿主、系统托盘、设置中心、安装维护窗口、应用列表和快捷方式共用 [glasspill.ico](glasspill.ico)。深浅色主题、暂停和安全模式保持同一外观。悬停提示和右键菜单显示状态。

[品牌原稿](../../logo/glasspill.svg)保留白底、G 形环、半透明胶囊、阴影和反光。ICO 内含 16、20、24、32、40、48、64、256 px 八帧 RGBA PNG，由 1024 px 母图分别用 Lanczos 滤镜缩小。

常规构建直接使用仓库里的 ICO。需要重新生成时，在含 Pillow 13.0.0 与 resvg-py 0.6.0 的 Python 环境中，于仓库根目录执行 `python scripts/build_icons.py`。
