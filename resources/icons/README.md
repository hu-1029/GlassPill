# GlassPill 图标资源

| 文件名 | 来源 | 用途 |
|---|---|---|
| `tray_light.ico` | [白底方标](../../logo/glasspill.svg) | 宿主与设置中心的应用图标、设置窗口、深色任务栏 |
| `tray_dark.ico` | [横版 Logo](../../logo/glasspill-horizontal.svg) 左侧的透明底图形 | 浅色任务栏 |

两个 ICO 均包含 16、20、24、28、32、40、48、64、96、128、256 px 的透明 PNG。常规构建直接使用已提交的 ICO，无需 Node.js。

更换原稿时，在可加载 `sharp`（本次使用 0.35.5）的 Node.js 环境中运行 `node scripts/build-icons.cjs`。脚本按原稿左侧 256 × 256 的画布取图，先以四倍分辨率渲染，再缩小到各目标尺寸。更新方标后还需运行 `scripts/roadmap/render.ps1` 刷新独立版路线图。
