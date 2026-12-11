# 桌面终端 UI 设计（v1.0 基线）

> 本文是 `apps/desktop` 的视觉与交互契约，替换 2026-11 的 v0.1 设计基线。
> 判据：实现与本文不一致时，以本文为准；要改设计，先改本文并更新配图。
> 配套图：[主窗口设计稿](figures/ui-main-window.svg)（[PNG 版](figures/ui-main-window.png)）。

## 1. 目标与约束

终端是**本地优先、单人可维护**的桌面工具：一个进程、一份 SQLite/Parquet 数据、一个 CTP 连接，没有账号体系、没有云端、没有协作。

| 约束 | 对 UI 的直接含义 |
| --- | --- |
| 单人维护 | 不引入设计系统依赖、不引入前端框架、不打包大字体与图标库；所有样式集中在一个主题模块里 |
| 本地优先 | 首屏不依赖网络；断网时界面要能说明"哪些数字是旧的" |
| 长期盯盘 | 深色、低饱和、无动画干扰；数字等宽对齐；一屏信息密度接近文华/TT，而不是接近消费级 App |
| 交易安全 | 危险操作有成本；颜色只表达涨跌与状态，不表达装饰 |
| Windows 原生 | 字体用系统字体（Segoe UI / 微软雅黑 / Consolas），DPI 缩放 100%–200% 必须可用 |

现状差距（2026-12 复核）：`apps/desktop/main.cpp:112-146` 是原生 `QMainWindow` + 两个 `QDockWidget`，应用启动后没有设置 style/palette/font，因此走 Windows 原生浅色控件；`main.cpp:307-311` 用三处内联 `setStyleSheet` 改状态色；图表色硬编码在 `candle_widget.cpp:42-51`。本文的目标形态就是把这三处收敛成"一个主题模块 + 一套自绘控件"。

## 2. 设计原则

1. **暗底、低饱和、单一强调色。** 背景只做三级明度（画布 < 面板 < 抬升），强调色只留给"可交互/选中/焦点"，其余靠明度与字号分层。理由：长时段盯盘时高饱和会抬高眼压，且颜色必须留给涨跌语义。
2. **数字是主角。** 价格、数量、盈亏一律等宽字体、右对齐、定点小数位；表格列宽按"最大值 + 一位"预留，避免跳动。理由：交易判断依赖列对齐扫读。
3. **颜色 + 符号双编码。** 涨跌、买卖、状态永远"颜色 + 文字/符号"同时出现（`+0.32%`、`买`、`已成交`），不靠红绿单独承载信息。理由：色觉障碍与截图转灰都不丢信息。
4. **复杂度按需展开。** 默认只给"看盘 + 下单 + 成交"三件事；进阶功能（多周期、指标参数、回放、脚本）收进命令面板与二级面板。参照 Bloomberg 的 "conceal complexity"，但**不做**它的键盘命令堆叠——单人维护不起。
5. **同一信息只有一处权威显示。** 持仓只在持仓表显示，不在下单面板重复；连接状态只在状态栏与顶栏之一出现。理由：冲突时用户不知道该信哪个。
6. **动效只解释状态变化。** 面板展开 160ms、hover 120ms、数字闪烁默认关闭；不做入场动画、不做渐变光晕。

## 3. 对标研究

| 产品 | 值得借鉴 | 不借鉴 |
| --- | --- | --- |
| Bloomberg Terminal | 面板模型从"固定四格"演进为任意 tab/面板、可自由缩放行列（[设计访谈](https://www.bloomberg.com/company/stories/how-bloomberg-terminal-ux-designers-conceal-complexity/)） | 键盘命令堆叠、橙色满屏、信息无层级地堆在同一面板 |
| Trading Technologies TT | 每个 widget 独立配色、每个 workspace 独立背景（[TT 文档](https://library-staging.tradingtechnologies.com/trade/overview/preferences/description-preferences/general-preferences/)）；下单模板与订单票联动 | 过度可配置导致的"每个人界面都不一样"，单人维护时反而增加心智负担 |
| Interactive Brokers TWS | 用颜色把窗口绑成一组、组内联动（[TWS 指南](https://www.interactivebrokers.hk/download/TWSGuide.pdf)） | 密集弹窗与层层确认；表格行内塞满小图标 |
| TradingView | token 化的深色配色（底 `#0f0f0f`、容器 `#131722`、抬升 `#1f1f2e`、强调 `#544afd`）、0.218s 过渡、等宽数字（[配色分析](https://www.sokosumi.com/tools/design-md/analysis/tradingview)） | 营销化的圆角卡片、大面积留白、渐变按钮 |
| fintech-dark 规范 | 绿涨红跌（国际）要配符号；AA 对比度；单一强调色（[KIT](https://github.com/wrongstack/wrongstack/blob/e98dbba6b9c5188258efc68a650aa6b7ffe6ce34/packages/core/design-kits/fintech-dark/KIT.md)） | 国际红绿方向（本项目面向国内期货，红涨绿跌） |
| 文华财经 / 快期（国内同类） | 一屏塞满、表格行高小、快捷键优先；下单面板固定在右 | 默认浅色、控件老旧、DPI 下图元糊 |

落地取舍：

- **面板模型**：主窗口固定五区（顶栏 / 自选 / 图表 / 下单 / 底部），底部四页 tab 切换；不做任意拖拽网格（Bloomberg 式）——单人维护成本过高。允许拖动分隔条、允许底部面板收起。
- **配色**：深色单主题 + 可选的"高对比"与"色觉友好"两套变体，都从同一套 token 派生。
- **密度**：提供紧凑 / 标准 / 宽松三档，默认标准（行高 28）。

## 4. 视觉系统

### 4.1 色彩 token

所有颜色只在 `ui/theme/tokens.hpp` 定义一次，控件一律取 token，禁止字面量。

| token | 值 | 用途 | 对比度（对 `panel` #0E131B） |
| --- | --- | --- | --- |
| `bg` | `#0B0E13` | 窗口最底层 | — |
| `canvas` | `#0E1117` | 图表画布 | — |
| `chrome` | `#0F141B` | 顶栏、tab 条 | — |
| `panel` | `#0E131B` | 面板底色 | — |
| `raised` | `#171E27` | 输入框、按钮、表头 | — |
| `hover` | `#1A2430` | hover / 选中行 | — |
| `border` | `#1B222C` | 1px 分隔线 | — |
| `border2` | `#232C38` | 控件描边 | — |
| `grid` | `#1A2029` | 图表网格线 | — |
| `text` | `#E6EDF3` | 主文本、价格 | 13.9:1 |
| `text2` | `#A7B4C2` | 次级文本、名称 | 8.6:1 |
| `muted` | `#7D8B9A` | 标签、表头、辅助说明 | 5.4:1 |
| `accent` | `#4C8DFF` | 选中、焦点、链接、当前 tab | 5.1:1 |
| `up` | `#E5484D` | 涨、买、超限 | 4.8:1 |
| `down` | `#2E9E5B` | 跌、卖 | 4.8:1 |
| `warn` | `#D29922` | 降级、延迟、待确认 | 7.1:1 |
| `danger` | `#F85149` | 错误、断开、危险按钮描边 | 5.3:1 |

数值来自 WCAG 2.1 相对亮度计算（正文 ≥ 4.5:1，辅助小字 ≥ 3:1）；新增 token 必须同时给出对比度。

### 4.2 色彩使用规则

- 红涨绿跌（国内惯例），且**必须**带符号：`+0.32%` / `-0.86%`；零值用 `muted`。
- 买卖按钮：买入用 `up` 实心，卖出用 `raised` + `border2` 描边。只有当前方向实心，另一侧永远是描边——避免"两个红色按钮"。
- `accent` 只用于：焦点圈、选中行左侧 2px 指示条、当前 tab 下划线、可点击链接。禁止用于图表均线（均线用固定 3 色：`#F3C45E` / `#7EB0F6` / `#CB8AE2`）。
- 状态色到语义唯一映射：`已成交`/`已撤` 用 `muted`，`挂单` 用 `accent`，`部分成交` 用 `warn`，失败/拒单用 `danger`。
- 全屏同时出现的饱和色不超过 3 种（通常 = 涨 + 跌 + 强调）。

### 4.3 字体与数字

| 用途 | 字体 | 字号 | 字重 |
| --- | --- | --- | --- |
| UI 正文（菜单、标签、按钮） | Segoe UI / Microsoft YaHei | 12.5 | 400 |
| 面板标题、表头 | 同上 | 12 | 600 / 500 |
| 表格主值（价格、数量、订单号） | Cascadia Mono / Consolas | 11.5 | 400 |
| 大数字（下单面板金额、状态栏指标） | 同上 | 12.5 | 500 |
| 辅助说明（10px 以下小字） | 同上 UI 字体 | 9.5–10.5 | 400，仅 `muted` |

规则：不打包字体，只用系统字体（Consolas 在 Windows 上恒在，作为等宽兜底）；数字列一律等宽并右对齐；中文与数字混排时数字不参与"中文字体回退"，避免数字被拉宽。

### 4.4 间距与尺寸

- 4px 基准：4 / 6 / 8 / 12 / 16 / 20 / 24。
- 控件高度：紧凑 24、标准 28、宽松 32；主操作按钮 38。
- 表格行高：紧凑 24、标准 28、宽松 32；表头高 26。
- 内边距：面板 12；表格单元格左右 8；顶栏控件上下 6。
- 最小主窗口 1100×700；推荐 1440×900 起。

### 4.5 圆角、描边、阴影

- 圆角：输入/按钮 4，面板与分组 6，模态 8；表格与图表 0。
- 描边：常规 1px `border`；hover 1px `border2`；焦点 2px `accent`（透明度 60%，用 `QColor` alpha 而不是改色值）。
- 阴影：仅用于浮动面板与模态（`QGraphicsDropShadowEffect`，blur 24，alpha 0.35）；主界面分区不用阴影，用 1px 线分隔。

### 4.6 图标

- 16×16 线性图标，stroke 1.5，圆角端点，单色（继承 `text2`，激活时 `text`）。
- 自带 SVG 放在 `apps/desktop/assets/icons/`，通过 `Qt6::Svg` 加载并按 DPI 生成 1x/1.5x/2x 位图缓存。
- 资源由 `qt_add_resources(... PREFIX "/icons" ...)` 打进 exe，代码里统一用 `:/icons/<语义名>.svg` 引用，不依赖运行时文件路径。
- 位图缓存键是 `name|tint|px|dpr`（`QPixmapCache`）：四维缺一不可，少 tint 会串色，少 dpr 会让高 DPI 拿到低清图。
- `QSvgRenderer` 不解析 `currentColor`，加载前把 `stroke="currentColor"` 替换成实际 `tint.name()` 再渲染，否则一律画黑。
- 不用 emoji、不用字形符号（▲▼⚙ 在中文回退字体里尺寸不一致）。

### 4.7 动效

| 场景 | 时长 | 曲线 |
| --- | --- | --- |
| hover / 按下 | 120ms | ease-out |
| 面板展开收起 | 160ms | ease-in-out |
| 主题切换 | 0（直接替换） | — |
| 数字变化闪烁 | 90ms，默认关闭 | linear |

引擎能力之外的动画（K 线、十字光标）由 `CandleWidget` 自绘，遵循同一时长常量。

## 5. 布局

### 5.1 主窗口

![主窗口](figures/ui-main-window.svg)

五区固定：顶栏（含命令栏）/ 左侧自选 / 中央图表 / 右侧下单 / 底部面板 + 状态栏。

### 5.2 分区尺寸

| 分区 | 默认 | 可调范围 | 说明 |
| --- | --- | --- | --- |
| 顶栏 | 82（42 标题 + 40 命令） | 固定 | 左侧工作区切换 + 搜索；右侧连接/延迟/窗口控制 |
| 左自选 | 236 | 200–360 | 列表 + 分组 tab + 底部账户摘要 |
| 右下单 | 300 | 260–380 | 下单 + 持仓 + 风控，可整列收起 |
| 底部面板 | 172（含 32 tab 条） | 120–400，可收到 32 | 委托/成交/持仓/日志 四页 |
| 状态栏 | 28 | 固定 | 连接、队列、丢包、帧率、内存、时钟 |

图表占剩余全部空间，价格轴固定在 1068–1140 区域（右侧 72px），时间轴 26px。

### 5.3 缩放与断点

| 宽度 | 行为 |
| --- | --- |
| ≥ 1440 | 完整五区 |
| 1200–1440 | 右下单收窄到 280，左自选 220 |
| 1100–1200 | 底部面板默认收起；右下单 260 |
| < 1100 | 禁止；窗口最小尺寸锁 1100×700 |

DPI：100%–200% 全程可用；缩放在 125%/150% 时必须无截断（正文最小 9.5px ≈ 12px@150%，不再缩小）。

### 5.4 面板与停靠

- 用 `QDockWidget` 承载左/右/底三块，但**标题栏自绘**（28px：标题 + 折叠/浮动/关闭），读 `QDockWidget::customTitleBar` 样式位。
- 允许浮动与重新停靠；布局（`saveState`）与几何（`saveGeometry`）一起持久化。
- 预置布局：`日内`（默认）、`研究`（底部展开、右下单收起）、`回放`（左自选换成时段选择器，P2）。
- 收起态显示一个 2px 的 `accent` 提示条 + 悬停展开按钮，避免"面板消失后找不到"。

## 6. 组件规范

### 6.1 顶栏

```
[qfterm]  [工作区 ▾]   [搜索合约 / 命令        Ctrl K]        [● CTP 已连接] [◔ 行情 12ms] [— □ ✕]
```

- 左：产品标识（16px 图标 + 名称）与工作区下拉（日内/研究/回放）。
- 中：命令输入框（可输入合约代码、`/` 命令、拼音首字母），回车执行第一条，`Ctrl K` 聚焦。
- 右：两个状态胶囊——连接（`已连接`/`重连中`/`断开`）与行情延迟（<100ms 绿、<500ms 黄、其余红，且带文本）。
- 窗口控制：默认用系统标题栏；P2 可切自绘无边框（图 1 为自绘版本），届时需补齐拖动区、双击最大化、Win+方向键。

### 6.2 命令面板

- 输入即过滤，分三组：合约 / 命令 / 最近；上下选择、回车执行、`Esc` 关闭。
- 命令清单从注册表生成（`CommandRegistry`），快捷键在命令项右侧显示，与 `QShortcut` 同源，避免文档与实现漂移。
- 空输入时显示最近 8 条与 4 条最常用命令。

### 6.3 自选列表

| 元素 | 规格 |
| --- | --- |
| 分组 tab | 20px 高，选中底部 2px `accent`；`10` 计数用 `muted` 徽标 |
| 表头 | 24px，`muted` 9.5px：代码 / 名称 / 最新 / 涨跌% |
| 行 | 28px；悬停 `hover`；选中 `hover` + 左侧 2px `accent` |
| 列 | 代码 90（等宽 11.5）、名称 flex（省略号）、最新 84（右对齐）、涨跌% 84（右对齐） |
| 空态 | 居中 `muted`："按 + 添加合约，或 `Ctrl K` 搜索" |

- 价格变动用整格 `background` 闪烁（90ms，默认关闭）。
- 拖拽排序写回 `watchlist.json`；分组用 `QTabBar`，不做多级树。

### 6.4 图表

见第 7 节。工具栏（周期 / 指标 / 复权）在图表区顶部 32px，右端放截图与设置。

### 6.5 下单面板

| 区块 | 内容 |
| --- | --- |
| 合约头 | 代码 + 名称 + 交易所标签 + 最新价（涨跌着色） |
| 方向 | 买入 / 卖出 分段控件（38px），当前方向实心 |
| 开平 | 开仓 / 平今 / 平昨（28px 分段），不可用项禁用并给出原因 tooltip |
| 价格 | 输入框 + 步进按钮；默认对手价；`↑↓` 按最小变动价位步进 |
| 数量 | 输入框 + 快捷比例（25/50/75/100%）；显示"手"单位 |
| 预估 | 保证金 / 手续费 / 可用资金 / 下单后仓位，右对齐等宽 |
| 主按钮 | 38px，文字包含方向与数量：`买入开仓 · 3 手`；下方 9.5px 提示快捷键与二次确认要求 |
| 持仓 | 合约 / 方向数量 / 均价 / 浮盈，超 3 行滚动 |
| 风控 | 保证金占用进度条 + 日内盈亏 + `停止开仓` 描边按钮 |

交互：`Ctrl Enter` 提交；数量与价格用 `QLineEdit` + `QDoubleValidator`，非法输入边框 `danger`；提交后按钮进入 800ms "已提交" 状态并禁止重复点击。

### 6.6 底部面板

- tab 条 32px：委托 `12` / 成交 `8` / 持仓 / 日志；右侧 `筛选` 与 `全部撤单`（描边，`up` 文字）。
- 表格：26px 表头 + 28px 行；无网格线，仅横向 1px `border`；整行选中。
- 委托表列：时间 / 合约 / 方向 / 开平 / 价格 / 数量 / 已成 / 状态 / 订单号 / 操作。
- `撤单` 只在可撤状态出现，作为一个 4px 文字链接，不做每行按钮。
- 日志页：等宽 11px，级别色（INFO `text2`、WARN `warn`、ERROR `danger`），支持过滤与"复制选中"。
- 空态：`muted` 单行说明 + 一个次级操作链接。

### 6.7 状态栏

左：`行情正常`、`CTP 已连接`、`队列 0`、`缺口 0`、`录制中`（不用 `●` 字形）；右：`FPS 60`、`内存 412 MB`、时钟（等宽）。所有字段只在异常时变色（`warn`/`danger`），正常态一律 `muted`。

字段表固定为上述五项，不引入“异常 0”等替代字段。**正常态不显示图标，只留文字**——状态栏里“勾”本身不携带信息，没有消息就是好消息；异常时才出现 `warn`/`danger` 图标（行情异常 `warning`、CTP 断开 `failure`、队列 > 0 `warning`、缺口 > 0 `failure`）。这样 0 值不会挂告警色，用户能分清“真有事”和“常态”。

### 6.8 提示、确认与错误

- Toast：右下角，宽 320，3s 自动消失，最多堆叠 3 条；成功不弹（用状态栏变化代替），只有失败与需要用户决策的才弹。
- 危险确认：模态 420px，标题 + 一句话后果 + 需要重敲数量确认（实盘开仓与全部撤单）。
- 错误态：面板级错误在面板内显示（不弹窗），带"重试"与"查看日志"。

## 7. 图表视觉规范

（保留 v0.1 的引擎实现，仅调整视觉令牌与交互细节。）

- 渲染：`QPainter` 直绘 + LOD（缩放 < 30 根切换为线图）；数据 `deque` 常驻，内存上限 160 MB。
- 网格：横向 5 条 = 价格轴刻度，纵向对齐时间轴；颜色 `grid`，1px；不画外框，右侧价格轴与图表之间用 `border` 分隔。
- 蜡烛：实体宽 = 间距 × 0.72（最小 1px），影线 1px；涨 `up`、跌 `down`；十字光标为 1px 虚线 `#C4CCDA`。
- 均线：3 条固定色（`#F3C45E` / `#7EB0F6` / `#CB8AE2`），1.2px，图例在标题下一行，格式 `MA5 3494.2`。
- 标题区：`rb2610 · 螺纹钢2610` + `SHFE` 标签 + OHLC 行 + 涨跌行（红绿 + 符号）。
- 十字光标信息条：跟随鼠标，显示时间/价格/涨跌；`Esc` 取消。
- 成交量：图表下方 24% 高度，与蜡烛同色，透明度 0.55；`VOL 128.4k` 标注在左上。
- 性能预算沿用 v0.1：5000 根可见蜡烛重绘 ≤ 16ms，缩放/平移 60fps；新增主题后不得退化，P0 需复测记录。

## 8. 交互规范

### 8.1 键盘

| 键 | 行为 |
| --- | --- |
| `Ctrl K` | 命令面板 |
| `Alt 1..5` | 切换底部 tab / 聚焦分区 |
| `F5` / `Shift F5` | 刷新 / 强制重连 |
| `Ctrl Enter` | 提交下单 |
| `Esc` | 关闭浮层 / 取消十字光标 / 清空搜索 |
| `↑ ↓` | 列表与表格移动，图表内为缩放 |
| `+ / -` | 图表缩放 |
| `F1` | 快捷键帮助（由 `CommandRegistry` 生成） |

快捷键不硬编码在控件里，统一注册，冲突在启动时检测并打印。

### 8.2 焦点与可达性

- 焦点圈 2px `accent`（alpha 0.6），不用 `outline: none`。
- Tab 顺序：顶栏 → 自选 → 图表工具栏 → 下单 → 底部 → 状态栏。
- 所有仅颜色承载的信息必须有文本或符号兜底。

### 8.3 危险操作

实盘开仓、全部撤单、停止开仓需要二次确认；模拟盘只记录日志不拦截。确认弹窗必须写明"后果 + 数量 + 合约"，禁止"确定/取消"式空确认。

### 8.4 反馈时序

操作 → 100ms 内给"已接收"（按钮态）→ 1s 内给"已受理"（表格新行/状态）→ 超时 3s 给"仍在等待 + 原因"。所有等待过程可取消。

## 9. 实现方案

### 9.1 技术选型

继续用 Qt Widgets（不是 QML）：现有图表与表格都是 `QPainter`/`QTableView`，QML 会引入第二套渲染与绑定，且单人维护成本更高。视觉统一靠 **Fusion style + QPalette + 生成式 QSS** 三件套，而不是换框架。

```cpp
// apps/desktop/ui/theme/apply_theme.cpp（示意）
void applyTheme(QApplication& app, const ThemeTokens& t) {
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, t.bg);
    p.setColor(QPalette::Base, t.panel);
    p.setColor(QPalette::Text, t.text);
    p.setColor(QPalette::Highlight, t.accent);
    // …其余角色逐个映射
    app.setPalette(p);
    app.setStyleSheet(qss::render(t));   // 从 tokens 生成，见 9.3
}
```

### 9.2 目录结构

```
apps/desktop/
  main.cpp                 # 入口：解析参数、装配窗口、数据加载（不含样式）
  candle_widget.*          # 图表绘制（K 线/MA/成交量/缺口/十字光标/最新价线）
  live_feed_bridge.*       # 实时行情桥（BinancePort + 缺口日志）
  ui/
    theme/theme.hpp|.cpp   # ThemeTokens + QSS 生成 + Fusion/Palette 应用（唯一写选择器处）
    icons.hpp|.cpp         # SVG 图标加载器（currentColor 替换 + DPR 缓存）
    widgets/common.*       # makeLabel/makeIconLabel/makeDivider/makeChip/repolish/priceColor
    widgets/top_bar.*      # 顶栏：logo、工作区、搜索、数据源胶囊、连接态、刷新/设置
    widgets/watchlist_panel.*  # 自选（QAbstractTableModel，分组 + 搜索过滤）
    widgets/chart_panel.*  # 图表容器：头栏（OHLC/MA）+ 工具栏（周期/MA/VOL）+ CandleWidget
    widgets/trade_panel.*  # 下单/持仓/数据；交易未接入时整区禁用
    widgets/bottom_dock.*  # 委托/成交/持仓/日志四页
    widgets/audit_models.* # 四页的 model/delegate + 审计库只读投影
    widgets/status_bar.*   # 状态栏：行情态、队列、缺口、录制、信息、时钟
  assets/icons/*.svg
  prototype/                 # 本规格的可运行验证（见 9.8），不进发布产物
    proto_main.cpp           # 复用 ui/theme 与 ui/icons，不自带主题副本
```

### 9.3 主题与 QSS 生成

- QSS 不落盘成 `.qss` 文件让设计师改，而是由 `tokens.hpp` 模板化生成（`QString::replace("@accent@", t.accent.name())`）。理由：两处维护必然漂移。
- 禁止在业务代码里 `setStyleSheet`；需要状态样式时用 `setProperty("state", "error")` + `QStyle::polish/unpolish`。
- 自定义控件（图表、表格）直接读 `ThemeTokens`，不经过 QSS。

示例（生成结果）：

```css
QTableView { background: @panel@; alternate-background-color: @panel@;
             border: none; selection-background-color: @hover@;
             selection-color: @text@; }
QHeaderView::section { background: @raised@; color: @muted@;
             border: none; border-bottom: 1px solid @border@;
             padding: 0 8px; height: 26px; font-weight: 500; }
QLineEdit { background: @raised@; border: 1px solid @border2@;
             border-radius: 4px; padding: 0 8px; selection-background-color: @accent@; }
QPushButton#primary { background: @up@; color: #FFFFFF; border-radius: 4px; }
QPushButton[state="error"] { border-color: @danger@; }
```

### 9.4 表格

- 统一 `QTableView` + 自定义 model，禁用 `setShowGrid(true)`，行高固定（`verticalHeader()->setDefaultSectionSize(28)`）。
- 表头 `QHeaderView::Fixed`，排序在 model 内做（`sort()`），不在 view 里做。
- 数字列用 `Qt::AlignRight | Qt::AlignVCenter`，delegate 负责格式化与颜色；不在 `data()` 里返回 HTML。
- 1000 行以内保持全量模型；超过时用 `QAbstractTableModel` + 分页（现有 `order_events` 重放不受影响）。

### 9.5 字体、DPI、图标

- 启动时 `QFont::insertSubstitution` 兜底；基础字体 `QFont("Segoe UI", 12)`，等宽 `QFont("Cascadia Mono", 11)` 失败回退 Consolas。
- `QGuiApplication::setHighDpiScaleFactorRoundingPolicy(PassThrough)`；图标按 `devicePixelRatio` 生成位图。
- 资源用 `qt_add_resources` 打进可执行文件（PNG/SVG 一共 < 200 KB），避免运行时找路径。

### 9.6 持久化

`QSettings`（注册表 HKCU 下 `qfterm`）：`geometry`、`windowState`、`density`、`theme`、`watchlist.groups`、`order.defaultType`、`chart.period`。启动时校验（窗口必须在某块屏幕内），非法则回默认布局。

### 9.7 视觉回归

- 提供 `qfterm --shot out.png [--scene main|ticket|blotter]`：`QWidget::grab()` 在离屏渲染，配合固定数据夹具（现有 `tests/fixtures`）产出基准图。
- CI 只在 `release` 预设跑"能截图且尺寸正确"的冒烟；像素比对留在本地（阈值 SSIM ≥ 0.995），避免 CI 字体差异误报。

### 9.8 可运行原型（qfterm_proto）

`apps/desktop/prototype/` 是上面这套规格的最小可运行验证，不是产品代码：不连行情、不连 CTP、不写数据库，数据全部进程内合成，坏了大不了删掉重来。

- 结构：`proto_main.cpp` 里是 `TopBar` / `WatchlistPanel` / `ChartWidget` / `OrderTicket` / `BottomDock` / `StatusBar` 六个控件加 `ProtoWindow` 装配；`theme.hpp|.cpp` 提供 `ThemeTokens`、模板化 QSS 与 Fusion + Palette 应用。
- 交互：点自选切换图表与下单面板；买/卖、开仓/平今/平昨、数量联动主按钮文案与保证金预估；主按钮点击给 800ms 的"已提交"反馈。
- 两个自检入口，都不需要人工点：
  - `qfterm_proto --selftest`：断言默认主按钮文案、切换合约、切换后状态保持、卖出/平今/5 手联动、越界点击保护，共 5 条，退出码 0 为通过。
  - `qfterm_proto --shot out.png`：在 `QApplication` 之前设 `QT_QPA_PLATFORM=offscreen`，600ms 后 `window.grab()` 出图。离屏平台不读系统字体，必须先设 `QT_QPA_FONTDIR=C:/Windows/Fonts`，否则整窗是豆腐块（这是本项目最容易踩的坑之一）。
- 一条命令重新出图：`scripts/ui-shot.ps1`（构建 release 预设 → selftest → 截图到 `docs/subsystems/figures/ui-prototype.png`）。

![原型截图](figures/ui-prototype.png)

- 原型已经验证的规格：五区尺寸（左 248 / 右 300 / 底 172 / 顶 44 / 状态 28）、表格行高 28px 与表头 26px、字号 12/11/10/9 四档、等宽数字、红涨绿跌 + 符号双编码、状态胶囊、主按钮随方向换色、图表现价虚线 + 轴内价格标签、十字光标与时间标签。
- 原型不覆盖：命令面板、Toast、危险操作二次确认、多主题切换、DPI 缩放适配、1000 行滚动性能、真实数据接入。这些按 §10 的 P1–P3 落地，落地时以本原型为视觉基准。

### 9.9 与现状的迁移映射

| 现状 | 迁移动作 |
| --- | --- |
| `main.cpp:112-146` 手工建 dock + QLabel | 拆成 `TopBar`/`Watchlist`/`OrderTicket`/`BottomDock`/`StatusBar` 五个 widget，main 只负责装配 |
| `main.cpp:307-311` 内联 `setStyleSheet` 改状态色 | 改为 `live_status_->setProperty("state", ...)` + repolish |
| `candle_widget.cpp:42-51` 硬编码色 | 改为构造时注入 `ThemeTokens`，并提供 `setTheme()` |
| 无图标资源 | 新建 `assets/icons/`，先做 12 个必需图标（搜索、折叠、刷新、撤单、设置、展开、浮动、关闭、警告、成功、失败、连接） |
| 状态栏 `feed=offline` 文本 | 改为三态胶囊 + 迟到计数 |

### 9.10 已落地状态（v1.1）

![正式版主窗口（1453×936 逻辑像素，192 DPI 截图）](figures/ui-implemented.png)

P0（主题地基）与 UI 装配层已按本规格重写完成，`main.cpp` 只剩参数解析、数据加载与信号接线：

- **装配**：`TopBar` → `QSplitter`（自选 | 图表 | 下单）→ `BottomDock` → `StatusBar`，全部由 `ui/widgets/` 的部件组成；`main.cpp` 不再有 `setStyleSheet`、不再有 dock 内联布局。
- **样式**：色值只在 `theme.cpp` 的 token 定义处出现；绘制用 `ThemeTokens`，控件用 `objectName`/`role` 动态属性。所有带背景的容器都设了 `Qt::WA_StyledBackground`（纯 `QWidget` 不加这条 QSS 背景不生效）。
- **图表**：头栏显示 OHLC 与 MA5/10/20 数值后，画布内图例关闭（`setLegendVisible(false)`），避免同一组数字出现两次；新增最新价虚线 + 价格轴标签（`drawLastPrice`）。
- **交易诚实性**：桌面端只连行情，下单面板整区 `setEnabled(false)` 并标「未接入」，主按钮为禁用态灰，不做成假可点。底部四页已于 2026-12-10 接真账：委托读 `orders` 快照，成交读 `order_events` 的 FillEvent 增量投影，持仓读日报里的柜台快照，日志 = 运行期消息 + 审计事件。老库没有方向/开平/数量/限价时显示「未记录」，不拿 0 冒充价格或方向；撤单行标「撤单（P2）」，不做假可点。
- **底部四表（P1）**：`QTableView` + `QAbstractTableModel` + 统一 delegate，行高 28/表头 26、数字列等宽右对齐、方向用红涨绿跌且状态色从 token 取；空态按“未找到审计库 / 还没有成交 / 柜台持仓未落库”分别说明。合约列显示交易所代码（`instrument_refs` 映射，老库显示 `#<id>`），状态列显示中文映射（已成/已撤/已拒…，域层英文字符串不动），时间列 `HH:mm:ss`。`--audit-db <path>` 指向 `qft-trade --db` 的同一本 SQLite（默认 `data_dir/orders.db`，与 Bars 同源，不依赖 cwd）。刷新在线程池里用只读连接按 `MAX(event_seq)` + 日报时间戳做水位判断，水位不动就不重建 model；UI 线程只接快照。`--audit-dump` 把投影打到 stdout，`DesktopUi.AuditDumpReadsSimLedger` 做端到端判据。
- **自选**：`QTableView` + `QAbstractTableModel`，行高 28、数字列等宽、涨跌用 `priceColor`；分组页签来自合约元数据的交易所，只有一组时隐藏。
- **回归**：`release` 229/229、`release-ctp` 279/279、`release-ctp-real` 229/229（各 1 项 kline 夹具跳过，串行实测）；变异 16/16 CAUGHT；`--bench`（含 `--bench-cycle`）仍走 GUI 真实绘制路径，`--symbol` 在 bench 中也生效（先 `set_bench_symbol()` 再 `run_bench()`）。`--shot` 现在也支持正式版 `qfterm`（离屏需调用方设置插件路径与字体目录）。

## 10. 实施计划

| 阶段 | 内容 | 产出 | 验收 |
| --- | --- | --- | --- |
| P0 主题地基（3–4 天） | `ThemeTokens`、Fusion+Palette+QSS 生成、字体与 DPI、顶栏与状态栏重绘、自选列表换 model/delegate | 应用启动即深色、无内联样式 | 三档密度可切；`--shot` 能出图；release/release-ctp 测试仍全绿 |
| P1 表格与底部（2–3 天） | 委托/成交/持仓/日志四页、行高与 delegate、撤单链接、空态 | 底部面板替换现有"视图"dock | 1000 行滚动 60fps；状态色全部走 token |
| P2 下单与命令（3–4 天） | 下单面板、命令面板、快捷键注册表、危险确认、Toast | 右侧完整交易票 | `Ctrl K` 可搜合约并切换；`Ctrl Enter` 提交受二次确认约束 |
| P3 打磨（2 天） | 高对比/色觉主题、图表注入 token、截图基线、文档与配图定稿 | 三套主题 + 基准图 | 主题切换 < 150ms；对比度逐项达标 |

P1 于 2026-12-10 落地、2026-12-11 按 review 返工：四张表全部替换为 model/delegate，数据源是 `qft-trade` 写的同一本审计库（委托/成交/持仓/日志各自注明来源）。返工解决六项口径问题：合约列显示真实代码、状态列中文化、刷新签名取最新行、只读连接 + LIMIT 下推 + 后台水位刷新、方向色回归、时间去掉毫秒。变异清单新增 `trade_fill_delta` / `refresh_signature` / `audit_watermark` 三条，分别守住成交增量、刷新签名与增量水位。命令面板与行内撤单按约定放到 **M6 之后**的 P2，不在本轮伪装成可用。

不做（本版本）：任意拖拽网格、插件化面板、脚本化 UI、远程主题、浅色主题（列为 P4，若真需要再给 token 表）。

## 11. 验收清单

- [ ] 全应用无内联 `setStyleSheet`（grep 可证），颜色字面量只存在于 `ui/theme/`。
- [ ] 100% / 125% / 150% / 200% 四档 DPI 下无截断、无重叠（截图留档）。
- [ ] 三档密度下表格行高、字号、内边距一致。
- [ ] 所有红绿信息带符号；灰度截图仍可读。
- [ ] 键盘可达：Tab 顺序完整，焦点可见，`F1` 帮助与命令注册表一致。
- [ ] 图表重绘性能不低于 v0.1 基线（同数据集对比数据留档）。
- [ ] release / release-ctp / release-ctp-real 三链测试与 invariants 门禁仍全绿。
- [ ] 12 个语义名全部可加载，16px pixmap 非空非全黑，`currentColor` tint 替换生效（`--selftest` 覆盖）。
- [ ] 图标资源目录与 `iconNames()` 登记表双向一致；业务代码无内联 `setStyleSheet`（grep 可证）。
- [ ] 原型 `qfterm_proto --selftest` 通过，`scripts/ui-shot.ps1` 出的图与文档 token 一致。
- [ ] 文档与配图同步（本文件 + `figures/ui-main-window.svg` + `figures/ui-prototype.png`）。

P1 的四张表按 §9.4 上限保留最近 1000 行，端到端读数由 `DesktopUi.AuditDumpReadsSimLedger` 守住；**1000 行滚动的 60fps 尚未单独量化**，因此该条仍留空，不把“模型能装 1000 行”写成“帧率达标”。

## 12. 可访问性与国际化

- 对比度：正文 ≥ 4.5:1，小字 ≥ 3:1，焦点圈 ≥ 3:1（对相邻色）。
- 色觉友好主题把涨跌换成蓝/橙（`#3B82F6` / `#F59E0B`），并保留符号。
- 文案全部走 `tr()`；数字格式化按 `QLocale` 但交易数值强制 `C` 本地化（千分位可选，默认关闭，避免与手数混淆）。
- 中文优先，英文文案保持短标签（`Buy`/`Sell`），不做完整 i18n 切换（P4）。

## 13. 参考资料

- Bloomberg：How Bloomberg Terminal UX Designers Conceal Complexity — <https://www.bloomberg.com/company/stories/how-bloomberg-terminal-ux-designers-conceal-complexity/>
- Trading Technologies：General Preferences（按 widget 主题） — <https://library-staging.tradingtechnologies.com/trade/overview/preferences/description-preferences/general-preferences/>
- Interactive Brokers：TWS Guide（窗口颜色分组） — <https://www.interactivebrokers.hk/download/TWSGuide.pdf>
- TradingView 设计分析（配色 token 与过渡） — <https://www.sokosumi.com/tools/design-md/analysis/tradingview>
- fintech-dark 设计规范 — <https://github.com/wrongstack/wrongstack/blob/e98dbba6b9c5188258efc68a650aa6b7ffe6ce34/packages/core/design-kits/fintech-dark/KIT.md>
- WCAG 2.1 对比度 — <https://www.w3.org/TR/WCAG21/#contrast-minimum>
