# UI 图标资源（v1.0 设计基线）

按 `docs/subsystems/ui.md` §4.6 / §9.9 准备的 12 个必需线性图标。

- 来源：[Lucide](https://lucide.dev) 图标库 `lucide-static` **v1.89.0**，**ISC License**（见 `LICENSE-lucide.txt`）。
- 规范：24×24 viewBox、`stroke="currentColor"`（继承 `text2`，激活时 `text`）、圆角端点；
  按 §4.6「stroke 1.5」要求，已把 `stroke-width` 从 Lucide 默认的 2 改为 **1.5**。
- 显示尺寸 16×16，由加载端按 `devicePixelRatio` 生成 1x/1.5x/2x 位图缓存（§4.6 / §9.5）；
  因此 SVG 保留 24 viewBox、不带死宽高缩放，不建议改成 16 viewBox。
- 不用 emoji、不用字形符号（§4.6）。

## 语义名 ↔ Lucide 源名

设计文档 §9.9 列的 12 项 → 下载时的 Lucide 图标名：

| 语义文件名 | 用途（§9.9） | Lucide 源名 |
| --- | --- | --- |
| `search.svg` | 搜索 | `search` |
| `collapse.svg` | 折叠 | `chevron-down` |
| `refresh.svg` | 刷新 | `refresh-cw` |
| `cancel.svg` | 撤单 | `ban` |
| `settings.svg` | 设置 | `settings-2` |
| `expand.svg` | 展开 | `chevron-up` |
| `float.svg` | 浮动 | `picture-in-picture` |
| `close.svg` | 关闭 | `x` |
| `warning.svg` | 警告 | `triangle-alert` |
| `success.svg` | 成功 | `circle-check` |
| `failure.svg` | 失败 | `circle-x` |
| `connection.svg` | 连接 | `plug-zap` |

> 注：Lucide 新版本把 `alert-triangle` / `check-circle` / `x-circle` 分别改名为
> `triangle-alert` / `circle-check` / `circle-x`，旧名在该版本已 404。

如需重新生成：从 `https://cdn.jsdelivr.net/npm/lucide-static@1.89.0/icons/<源名>.svg`
下载后，把 `stroke-width="2"` 改为 `1.5` 即可（每个文件首行自带 ISC 许可注释，勿删）。
