# 架构决策记录（ADR）

> 状态：设计基线 v0.1 · 只记录"有一次真实取舍"的决策。每条 ADR 不删，被取代时标注 `Superseded by ADR-0xx`。

格式：背景 → 决策 → 后果（正面/负面）→ 替代方案 → 复查条件。

---

## ADR-001 · 语言标准采用 C++23

- 日期：2026-12-03
- 状态：Accepted

**背景**：需要现代 C++ 的表达力（`std::expected`、`std::format`、`std::ranges`、`std::print`），但工具链必须在本机可用。

**决策**：C++23，MSVC `/std:c++latest` + GCC 15 `-std=c++23`；对编译器尚未实现的特性（如部分 ranges 适配器）降级使用 C++20 等价写法，并在 `docs/` 记录差异。

**后果**：正面——代码更短、错误处理更清晰；负面——MSVC 对 23 的支持是渐进的，某些特性不可用；第三方库可能只支持 20。

**替代**：C++20（更稳，但少 `expected`/`format` 的便利）；C++17（太旧，放弃）。

**复查**：MSVC 完整支持 C++23 后，移除降级写法。

---

## ADR-002 · GUI 采用 Qt 6 Widgets，而非 QML

- 日期：2026-12-03
- 状态：Accepted

**背景**：需要高性能表格、停靠面板、多窗口、原生菜单；团队只有一人，学习预算有限。

**决策**：Qt 6.12 LTS Widgets（LGPLv3 动态链接）。图表、部分表格自绘；不使用 Qt Quick。

**后果**：正面——桌面观感原生、`QAbstractItemModel` 生态成熟、调试直观；负面——样式系统老旧（QSS 能力有限）、动画弱、需要自己实现现代视觉。

**替代**：QML（视觉现代、动画好，但表格/停靠/多屏生态弱，交互控件要重写）；Dear ImGui（即时模式适合工具，不适合复杂表格与中文排版）；Web 前端（引入进程间通信与打包复杂度）。

**复查**：若 UI 开发占用了 > 40% 总工时，考虑 QML 混合（图表用 QML，主框架仍 Widgets）。

---

## ADR-003 · 许可策略：LGPL 动态链接，排除 GPL 模块

- 日期：2026-12-03
- 状态：Accepted

**背景**：Qt 6 部分模块（Qt Charts、Qt Graphs、Qt Data Visualization）是 GPLv3 或商业许可，不是 LGPL。

**决策**：只使用 LGPLv3 模块（Core、Gui、Widgets、Network、OpenGLWidgets、Sql、Concurrent）；动态链接，随包分发 Qt DLL 与许可文本；**不使用** Qt Charts/Graphs。若未来需要，购买商业许可或改用自绘。

**后果**：正面——可自由分发、无授权费；负面——图表必须自绘（见 ADR-015），工作量增加。

**替代**：商业许可（一次性费用，个人项目不划算）；GPLv3 开源（要求整个项目 GPL，不接受）。

**复查**：若项目转为闭源商业产品且收入覆盖成本，评估商业许可。

---

## ADR-004 · 构建：CMake + Ninja + vcpkg manifest，Qt 用官方安装器

- 日期：2026-12-03
- 状态：Accepted

**背景**：Windows 上 C++ 依赖管理混乱；Qt 体积大，vcpkg 从源码构建 Qt 需要数小时。

**决策**：CMake ≥ 3.28 + Ninja + vcpkg manifest（锁定 baseline）；Qt 用官方在线安装器，通过 `CMAKE_PREFIX_PATH` 引入；CI 用 aqtinstall 缓存。

**后果**：正面——依赖可复现、增量构建快；负面——两套依赖来源（vcpkg + Qt 安装器），新人需按 README 操作；vcpkg 首次编译 DuckDB 较慢。

**替代**：Conan 2（可行，但生态与文档不如 vcpkg 直观）；全部源码 vendoring（维护成本高）；MSYS2（Windows 上体验一般）。

**复查**：若 vcpkg 的 DuckDB 构建时间 > 30 分钟成为瓶颈，改用预编译二进制或 Conan。

---

## ADR-005 · 数据湖：Parquet 文件 + DuckDB 查询

- 日期：2026-12-03
- 状态：Accepted

**背景**：需要存 tick/bar/回测结果，支持列裁剪、压缩、按分区扫描；单机、无运维。

**决策**：Parquet（zstd）按 Hive 分区存储；DuckDB 以视图方式查询，不导入；写入用 DuckDB `COPY` + 原子 rename。

**后果**：正面——压缩比高、DuckDB 查询快、文件可直接被 Python/R 读；负面——小文件多时元数据开销大（需合并）、不支持行级更新（只追加）、并发写需锁。

**替代**：SQLite 存全部（tick 量大时膨胀、列裁剪差）；ClickHouse（重、需服务）；Arrow IPC（无压缩优势、生态弱）；自研二进制（重复造轮子）。

**复查**：数据 > 2 TB 或需要多人共享时，评估对象存储 + DuckDB / ClickHouse（见 [存储 §11](../subsystems/storage.md)）。

---

## ADR-006 · 工作区用 SQLite

- 日期：2026-12-03
- 状态：Accepted

**背景**：布局、自选、设置、运行索引是小规模、事务性、可读写的结构化数据。

**决策**：SQLite（WAL），单文件 `workspace.db`；schema 迁移用 `user_version` + 顺序脚本。

**后果**：正面——零运维、事务安全、可用 DB 工具查看；负面——不适合大表（所以行情不放这里）。

**替代**：JSON 文件（无事务、并发写易损坏）；DuckDB（OLAP 引擎，不适合频繁小写）。

**复查**：无。

---

## ADR-007 · 架构：六边形 + 事件驱动

- 日期：2026-12-03
- 状态：Accepted

**背景**：回测、模拟、实盘要共用核心；UI、数据源、券商都会变。

**决策**：domain ← engine ← app 的依赖方向；端口（`MarketDataPort`/`BrokerPort`/`Clock`/`DatasetReader`）由适配器实现；引擎通过事件队列驱动，UI 只读快照。

**后果**：正面——可测试（mock 端口）、可替换（新市场只加适配器）、回测/实盘同构；负面——间接层多、调试链路长、简单功能也要走端口。

**替代**：分层 MVC（耦合高）；微服务（单人项目过度设计）。

**复查**：若端口抽象导致 > 20% 的样板代码，合并部分端口。

---

## ADR-008 · 引擎单线程确定性执行

- 日期：2026-12-03
- 状态：Accepted

**背景**：回测必须可复现；多线程撮合会引入调度不确定性。

**决策**：策略、撮合、组合、风控全部在**一个引擎线程**；IO/UI/存储各自线程，通过有界队列通信；UI 30 Hz 快照。

**后果**：正面——无锁、确定性、易调试；负面——单核上限（约 10 万事件/秒，足够）；一个策略阻塞会拖慢全部。

**替代**：每策略一线程（锁与顺序问题）；actor 模型（C++ 生态不成熟）。

**复查**：若单线程吞吐成为瓶颈（> 50 万事件/秒），按合约分片多引擎，但需保证跨片顺序。

---

## ADR-009 · 价格/数量/金额用定点数

- 日期：2026-12-03
- 状态：Accepted

**背景**：浮点累加误差会导致回测与实盘对账不平；不同市场精度不同（股票 0.01、期货 0.1/1、加密 1e-8）。

**决策**：`int64_t` 定点，标度 1e-8；`Price`/`Qty`/`Money` 强类型，禁止隐式转换；显示时按 `Instrument.price_precision` 格式化。

**后果**：正面——精确、可哈希、跨平台一致；负面——乘除需要显式标度处理、与第三方 API 转换要小心溢出。

**替代**：`double`（简单但有误差）；`boost::multiprecision`（慢、重）；十进制库（依赖大）。

**复查**：若某市场需要 > 1e-8 精度（如某些币对 1e-10），提升标度到 1e-10 并做 schema 迁移。

---

## ADR-010 · 图表自绘（初版选 QOpenGLWidget），不用 Qt Charts

- 日期：2026-12-03
- 状态：Superseded by ADR-015

**背景**：Qt Charts 是 GPL/商业许可（ADR-003 排除）；且 100 万根 K 线的性能需求超出 Qt Charts 设计目标。

**原始决策**：`QOpenGLWidget` + 实例化渲染 + LOD 金字塔；`QPainter` 叠加文字；保留 `QPainter` 回退路径。

**原始后果**：正面——性能可控、无许可问题、交互完全自定义；负面——开发量大（约 3–4 周）、需要处理驱动兼容、文字/坐标细节多。

**替代**：Qt Charts（许可不允许）；QCustomPlot（GPL）；Web 图表库（引入 WebEngine，重）；ImPlot（与 Widgets 集成差）。

**为何被取代**：M2 实测证明 QPainter + LOD 已满足全部硬指标，无需引入 OpenGL 的驱动兼容与文字叠加复杂度（见 ADR-015）。**不要再按本条去写 `QOpenGLWidget`。**

---

## ADR-011 · 市场接入：CTP + Binance 双源

- 日期：2026-12-03
- 状态：Accepted

**背景**：目标市场是中国期货与加密合约；需要一条"无需开户即可验证"的链路。

**决策**：先接 Binance USDⓈ-M（WS + REST，测试网可用），再接 CTP（行情 + 交易，仿真环境）；两者实现同一组端口。

**后果**：正面——Binance 让全链路在无账户情况下跑通；CTP 覆盖真实目标市场；负面——两套协议、两套错误码、两套测试。

**替代**：只做 CTP（开户门槛阻塞前期进度）；只做加密（不满足目标）；IB（外盘，非目标）。

**复查**：若 CTP 仿真环境长期不可用，v1 只发 Binance 版本。

---

## ADR-012 · 策略层 C++ 优先，v1 不引入脚本

- 日期：2026-12-03
- 状态：Accepted

**背景**：脚本层能降低策略编写门槛，但会引入跨语言边界、GIL/线程模型冲突、部署复杂度。

**决策**：v1 只支持 C++ 策略，静态注册后编译进主程序；参数用 schema 描述；DLL 热加载与声明式 YAML 策略作为可选补充（M7 后）。

**后果**：正面——零跨语言开销、调试一致、部署简单；负面——改策略要重新编译（增量构建 < 5 秒可接受）、非程序员无法写策略。

**替代**：嵌入 Python（pybind11，部署与线程复杂）；Lua（生态小）；自研 DSL（维护成本高）。

**复查**：若策略迭代频率成为瓶颈，评估 Python 子进程 + IPC（而非嵌入）。

---

## ADR-013 · 回测/模拟/实盘共用同一 Engine

- 日期：2026-12-03
- 状态：Accepted

**背景**：三套代码必然产生"回测能跑、实盘不一样"的偏差。

**决策**：同一个 `Engine`，只替换 `Clock`、`MarketDataPort`、`BrokerPort` 三个端口；策略、风控、组合、OMS 代码完全共用（[回测 §14](../subsystems/backtest.md)）。

**后果**：正面——行为一致、测试复用、bug 只修一处；负面——引擎必须同时满足回测的确定性与实盘的实时性，抽象要足够小心。

**替代**：回测单独实现（快，但会漂移）；用第三方回测框架 + 自研实盘（两套语义）。

**复查**：无。

---

## ADR-014 · 数据 Schema 与文档版本化

- 日期：2026-12-03
- 状态：Accepted

**背景**：Parquet 文件长期存在，字段会演进；设计文档是开发标准，必须与代码同步。

**决策**：所有持久化结构带 `schema_version`；升级只做**加列/加表**（向后兼容），破坏性变更写迁移脚本并保留旧版本读取路径；`docs/` 与代码同 PR 更新，文档中的类型/字段是契约。

**后果**：正面——旧数据可读、回测可复现、文档可信；负面——不能随意改字段名、迁移脚本要维护。

**替代**：不版本化（升级即破坏旧数据）；只靠代码（文档腐烂）。

**复查**：无。

---

## ADR-015 · 图表采用 QPainter + LOD 金字塔（取代 ADR-010）

- 日期：2026-12-04
- 状态：Accepted

**背景**：ADR-010 初版选择 `QOpenGLWidget` + 实例化渲染。M2 用 QPainter 实现了蜡烛图、成交量、MA、十字光标与 LOD 金字塔后，在 100 万根真实数据上实测已达标，引入 OpenGL 反而增加驱动兼容与文字叠加复杂度。

**决策**：图表用 `QPainter` 自绘；可视根数超过像素预算时按 `1,2,4,…,4096` 的桶宽走 LOD 金字塔；`Home/End`、双击复位、缩放到全部均基于索引视窗实现。**当前不使用 `QOpenGLWidget`**，OpenGL/QRhi 留作未来性能不足时的可选升级路径。

**后果**：正面——零驱动依赖、文字与坐标细节简单、单文件易于调试；负面——每帧绘制成本随可见根数线性增长（实测 240 根约 35 ms），超高倍缩放依赖 LOD  correctness。

**实测（100 万根）**：首屏 70–96 ms 且可见 240 根；缩放 58.5–65.3 FPS；切 5m/15m/1h 51–61 ms；连续翻页 199 页：Release prepend p50=1 ms / p95=2 ms / max=9 ms、整帧 max=16 ms；Debug prepend p50=8 ms、整帧 max=48 ms（无 >50 ms 卡顿）。

**替代**：`QOpenGLWidget` + 实例化（ADR-010，暂缓）；QRhi；降低数据上限到 20 万根（放弃百万根目标）。

**复查**：若整帧 p95 持续 > 50 ms 或 Fps < 50，评估 QRhi / OpenGL 路径。

---

## ADR-016 · 回测最小闭环采用同根收盘价成交

- 日期：2026-12-04
- 状态：Superseded by ADR-017

**背景**：M3 起步要先用现有 Parquet bar 跑通"Feed + 双均线 → equity 曲线"的最小闭环。完整撮合目标（`docs/subsystems/backtest.md` §2/§4.3）要求"信号在 ts 收口、订单下一根 open ± 滑点成交"，需要事件队列与 `SimBroker` 状态机；但当时 `libs/engine` 只有逐 bar 同步循环，没有订单生命周期。

**决策**：最小闭环采用**信号同根 `bar.close` 立即成交、无滑点、不建模成交量**；不支持挂单，策略只输出目标仓位（空仓/满仓），引擎按整数手数撮合。明确记录这一口径与完整目标的差异，**收益不可外推**，仅用于验证流程闭环。定点溢出时显式 `break` 并写入 `ended_reason/termination_bar`，不静默跳过。

**后果**：正面——实现最小、可快速跑通并产出可核对的 metrics/equity；负面——存在轻微 look-ahead（用收盘价信号同根收盘价成交），高频策略在真实数据上会被成本放大（实测 BTCUSDT 1m 双均线 `fee_ratio≈0.65`、收益 -62%），合成数据上满仓复利会撞 `int64` 上限。任何基于本闭环的策略评估都无效。

**转换条件**：引入 `SimBroker` + 事件队列后，改为"下一根 open + 滑点"，补 §8 防未来函数断言与 §13 黄金测试，届时本 ADR 标记为 Superseded。

**替代**：一开始就直接实现完整 `SimBroker`（工作量更大，推迟最小闭环跑通）；用 Python 回测（与 C++ 策略 API 不统一，违背 ADR-013）。

**为何被取代**：ADR-016 的转换条件已满足——`SimBroker` 事件队列、下一根 open ± 滑点、§8 防未来函数断言与 §13 黄金测试均已落地，见 ADR-017。**不要再按本条写同根 close 撮合。**

---

## ADR-017 · SimBroker 事件队列消除回测 look-ahead

- 日期：2026-12-04
- 状态：Accepted

**背景**：ADR-016 的最小闭环在 bar 收口用 `close` 产生信号并同根成交，违反回测最重要的不变量"策略在 `ts` 看到的行情最多到 `ts`，订单在 `ts` 之后才可能成交"（[回测 §2](../subsystems/backtest.md)）。这是典型 look-ahead，任何收益数字都不可外推。

**决策**：引入 `SimBroker` + 单事件队列：`Strategy::on_bar` 只在 bar 收口后调用并输出目标仓位，信号带 `signal_ts/signal_bar` 进入队列；下一根 bar 的 `open` 按保守滑点成交（买 `open×(1+bps/10000)`，卖 `open×(1-bps/10000)`），成交记录同时保留 `signal_ts` 与 `fill_ts`。`fill_is_causal()` 要求 `fill_ts > signal_ts`，违规时以独立原因 `EndReason::LookaheadViolation` 显式终止（不用 `assert` 中止进程，Debug/Release 行为一致），与定点溢出 `ArithmeticSaturated` 分开报告。挂单默认 GTC-1：只在下一根 open 尝试一次，失败即撤销并计入 `expired_orders`，不永久挂起。费用按成交额单边收取，经 `Decimal::mul_ratio` 的 128 位定点乘法计算。

**后果**：正面——消除同根收盘价信号同根成交的 look-ahead，滑点/费用可复现（同一输入两次运行 trades/metrics 哈希一致），交易明细可审计信号与成交时间；负面——实现复杂度上升，且 bar 内路径未知仍使"下一根 open 必成交"是保守近似，不建模成交量/排队。真实 BTCUSDT 1m 双均线（`--fee 0.0005 --slippage 2`）实测 `lookahead_violations=0`，成交价相对当根 open 偏差恰为 2 bps；小数量化手数修复后 14530 条成交全部满足 `fill_ts > signal_ts`。**早期"2 bps 与 0 滑点同量级（-0.621 vs -0.620）"的实测数字已被证伪**：那是整数手在 4 月买不起 1 枚 BTC、后续 8 个月无交易造成的假象；修复 sizing 后策略真的被高频手续费亏穿（`insufficient_cash`），详见 ADR-019。此前 bug `Decimal::mul_ratio` 大数溢出导致虚假亏到 -99.5%，已由 ADR-018 修复。

**替代**：继续用同根 close（ADR-016，已被取代）；用 tick 级订单簿重建（超出 v1 范围，见回测 §4.4）。

**复查**：若接入 tick 数据，再评估 `SpreadBased` 滑点与逐档成交；若性能不足，再评估多进程参数扫描（当前 737 组合 × 2 折 walk-forward）。

---

## ADR-018 · 金额乘比率改用 128 位中间量

- 日期：2026-12-04
- 状态：Accepted

**背景**：`Decimal::mul_ratio(ratio)` 旧实现为 `saturated_mul(raw_, llround(ratio*1e8)) / 1e8`。raw 本身已带 1e-8 标度，再乘 `ratio*1e8` 的定点因子把乘积放大了 1e16 倍，一旦 `raw > 9.2e10`（即价格 > 922 元）即饱和到 `INT64_MAX`，除以 1e8 后错成 `922.33720369`。`Money × double`（费用/滑点）走的正是此函数：BTCUSDT 开盘价 93796.35 在 2 bps 滑点下成交价错成 922.34，数量从 2 手暴涨到 216 手，`total_return` 虚假亏到 -99.5%。旧单测只测了 100.00×0.1、10.00×0.015 等小额，未覆盖大数。

**决策**：MSVC 无 `__int128`，用 32 位 limbs 手写 64×64→128 乘法与 128/64 长除法，先算 `raw × ratio` 的 128 位中间量、四舍五入后再判 int64 饱和。补回归用例：`93796.35×1.0002=93815.10927`、`100×0.0005=0.05`、`100×0.01=1.00`，以及引擎集成用例"价格 > 1000 且带滑点"。

**后果**：正面——所有 >922 元的金额乘比率（滑点、手续费）恢复正确；负面——`mul_ratio` 从一次乘法变为 limbs 循环，但该路径不在 UI 热路径，实测无影响。饱和语义保留（极端 ratio 仍裁剪到 int64 边界）。同一套 128 位中间量后来抽成 `mul_fixed8(a_raw,b_raw)`，供小数手数 × 价格使用。

---

## ADR-019 · 小数手 sizing 与资金不足显式终态

- 日期：2026-12-04
- 状态：Accepted

**背景**：ADR-017 的撮合器沿用整数手 `quantity = floor(cash/(price*(1+fee))) * lot_size`。BTC 约 9.3 万元时，权益跌到 7.5 万后再也买不起 1 枚，目标仓位策略于是每根 bar "提交→无法成交→GTC-1 撤销"，525600 根里刷出 498076 张无效订单；按月份统计成交只到 2025-04-09，之后 8.5 个月为零，但 `bars=525600` 仍显示"跑满一年"年化/回撤/胜率。更严重的是 walk-forward 两折差异都落在 4 月之后，导致两折 `train_ret` 完全相同（`-0.618426`），参数寻优在拿同一段交易自我比较。

**决策**：`quantity`/`position` 一律改为 1e-8 定点小数，默认最小变动 `--step 0.0001`、现金预留 1%、`--min-notional 10` 元。`fill_on_open` 全程整数计算：`cost_per_step = mul_fixed8(price*(1+fee), step)`、`steps = budget / cost_per_step`、`quantity = steps*step`，再逐 step 回退保证 `notional+fee <= cash`。若 `cash < min_notional` 或 `steps == 0`，返回 `ExpiredReason::InsufficientCash`，引擎写入新终止原因 `EndReason::InsufficientCash` 并 `break`，不再逐根空转。`expired_orders` 按资金不足/价格非法/已持仓拆分计数，CLI 与 `metrics.json` 均输出分类；optimize 每行附 `train_window/oos_window` 起止日期。

**后果**：正面——成交不再因整手门槛静默停摆；零成本溶剂样本 `bars=525600 closed_trades=16651`，交易覆盖 2025 年 1~12 月全部 12 个月、`expired_orders=0`；两折 walk-forward `train_ret=-0.9099/-0.9920` 不再相同。带真实成本时策略在 6 月亏到资金下限而 `insufficient_cash` 终止（`expired_orders=1`），这是**经济现实**而非引擎空转，CAGR 写 `null`。负面——小数手让交易笔数放大 ~10 倍，万五双边费率下手续费成为主导（`fee_ratio≈0.696`），早期"-0.62 收益"被证伪；想跑满全年必须降低换手/费率，调小 `step`/`min_notional` 只能把终止推迟到权益接近 0，不构成有效样本。

**复查**：若引入最小名义额随品种配置化（不同 tick/contract size），应把 `--step`/`--min-notional` 下沉到参考数据；做组合层时需多合约共享现金，届时 `InsufficientCash` 判定要基于总权益而非单合约现金。

---

## ADR-020 · 用 QSslSocket 自实现最小 WebSocket 客户端

- 日期：2026-12-04
- 状态：Accepted

**背景**：M4 要接 Binance USDⓈ-M 公共行情。本机 Qt 6.12.1 只装了 `QtNetwork`，没有 `QtWebSockets` 模块；新增 Qt 模块会破坏"纯 vcpkg + 现有 Qt 安装"的可复现构建。

**决策**：行情适配器在独立 `QThread` 中用 `QSslSocket` 做 TLS + RFC6455 握手（`Sec-WebSocket-Key`/`101` 校验），自己解析文本帧（长度 7/16/64 位、分片续帧、ping→pong、close），不申请 permessage-deflate。`MarketDataPort` 只暴露 `start/stop/state/set_sink/subscribe/unsubscribe/stats/snapshot`；tick 经有界队列送录制线程，快照经 30Hz `QTimer` 推给 sink。重连用 1s→2s→…→30s 指数退避，连上即重新订阅（该 URL 本身已带订阅路径）。`StringView` 不得指向临时字符串——曾因 `unwrap_combined(text.toStdString())` 产生悬垂视图，解析出满屏 `0xdd`。

**后果**：正面——零新增依赖，清 PATH 且 TLS 插件部署后的真实 Binance 8 秒探针 `msgs=2621 decode_errors=0 timestamp_regressions=0`，录制经 `qft-cli verify --dataset ticks` 通过。负面——只覆盖公共文本行情，不处理私有 listenKey 与二进制/压缩帧；CTP 仍另做适配器。30 分钟长稳与杀网重连补齐的验收尚未执行，不能宣称已达路线图 4 小时指标。

---

## ADR-021 · 连接失败与静默流的一等状态

- 日期：2026-12-04
- 状态：Accepted

**背景**：ADR-020 的重连只挂在 `WsClient::disconnected` 上。连接被拒、DNS 失败、
TLS 失败或非 101 响应时 socket 从未进入 Connected，`disconnected` 不会发出，
`qft-live --ws-base wss://127.0.0.1:9/ws --duration 6` 实测停在 `state=failed`、
`reconnects=0`——恰好覆盖不了"杀网 30 秒"场景。另外 `--streams btcusdt@bookTicker`
被拼成 `btcusdt@btcusdt@bookTicker`，握手成功却 `msgs=0`，界面停在
`subscribed`，用户以为在收数；`FeedState::Stale` 定义了却从未被置位。

**决策**：把重连触发统一到 `Worker::schedule_reconnect()`，`socketError` 与
`disconnected` 都调用；用 `reconnect_timer_.isActive()` 去重（两个信号常成对出现），
`shutdown()` 置 `stopping_` 阻止主动关闭后的重试。5s 无有效 tick 置
`FeedState::Stale` 并在 stderr 给出流名检查提示，收到数据后回 `Subscribed`；
`stop()` 收敛到 `Disconnected`。`websocket_url` 剥掉纯字母数字的 `symbol@` 前缀。
Qt 依赖拆到 `libs/market_ws`，`libs/market` 保持 Qt-free；部署函数抽到
`cmake/qft_deploy.cmake`，桌面与实时程序共用。部署函数还必须同时拷贝
`tls` 与 `networkinformation` 插件：Qt DLL 放到 exe 旁后插件前缀变为 exe 目录，
只拷 Core/Network 会让 `QSslSocket` 找不到 TLS 后端。CI 用
`scripts/smoke_live.ps1` 在清 PATH 下断言 `tls` 插件存在并经本地假 WS 收到 tick。
握手 key 改用 16 字节随机数据（RFC6455 要求），不再用 `QUuid` 的 28 字节 base64。

**后果**：正面——拒连 6 秒内重试 3 次；本地假 WS 服务的自动化测试覆盖
"拒连重试 / 断线重连后续收 / 静默 5s 置 Stale / 持续静默 20s 强制重连"；清 PATH 的
8 秒真实探针 `msgs=2621 decode_errors=0`，录制 2621 行 verify 通过。负面——5s 阈值
是全局常量，低流动性品种可能产生误报，后续应下沉到 `BinanceConfig`；
真实验证仍缺杀网 30 秒补齐，`reconnect_count` 计的是"排定重试次数"
而非"成功重连次数"（代码注释与 UI 文案都必须写清），CI 冒烟用 `ws://` 所以只能
通过插件存在性间接覆盖 TLS 部署。

**长稳暴露的后续修复**：首轮 30 分钟真实录制暴露两个问题——① `Stale` 只报警不重连，
TCP 半开静默约 17 分钟没有数据，`socketError`/`disconnected` 均不触发；
现在持续 Stale 到 20s 主动 `abort()` 并排重连。② `TickRecorder` 分片用
`VALUES` 推断 schema，`bid_qty` 在早期分片为 `INTEGER`、后期为 `BIGINT`，
`finish()` 合并失败；现在所有数值列显式 `CAST(... AS BIGINT)`，并补跨数量级
分片回归测试。③ `verify_ticks` 原先只接受单个文件，进程被强杀后 `finish()` 没跑、
只剩分片时整段录制无法验收；现在接受 `part-*.parquet` 通配符（DuckDB
`read_parquet` 原生支持），并用中断录制用例覆盖。

**第二轮 30 分钟（2026-12-04）**：修复后重跑，日志全程 `subscribed`、无
`stale`/`failed`，分片持续写入约 29 分钟；进程在会话边界被外部终止，
`finish()` 未执行、最后约 90 秒未满批次丢失。分片 glob 校验结果：
1081344 行、时间覆盖 27m16s、回退/乱序 ts 0、空值 0。**数据连续性通过，
但自然收口与真实杀网 30 秒重连补齐仍未验证**，不得据本地假服务用例宣称达成。

---

## ADR-022 · 实时面板的 UI 线程批量桥接

- 日期：2026-12-05
- 状态：Accepted

**背景**：`MarketDataSink` 的 `on_tick`/`on_snapshot`/`on_state` 都在行情 IO 线程
调用，而 Qt 控件只能在 UI 线程改。若 sink 直接调 `CandleWidget::updateLastBar`，
会同时踩线程亲和性与数据竞争；若每个 tick 都发一次 `update()`，30Hz 快照与
每秒数百 tick 又会把绘制压垮。缺口同样需要判定口径：连接之初并非缺口，
连续 `Stale` 不能重复记。

**决策**：`LiveFeedBridge` 是 UI 线程上的 `QObject`，持有 `BinancePort`。
`on_tick` 只做一次有界队列的 `try_push`（满即丢并计数），`on_snapshot` 只写
原子延迟，`on_state` 只发带 `int` 的 queued signal。UI 线程 33ms 定时器批量
排空队列、喂 `BarAggregator`，把闭合根与当前 forming 根发给 `CandleWidget`：
同 ts 替换末根、新 ts 追加，只重算末尾 `period-1` 个 MA，不 invalidate LOD。
状态栏用第二个 500ms 定时器读 stats，延迟取最近 100 个样本的 p99 并按
1s/5s 阈值着色；丢弃数同时汇总端口队列与桥接队列。仅在"曾经健康 → 不健康
→ 重新健康"时记一次缺口，起点为最后一条有效行情的交易所时间，图上画灰带，
并落 `data/gaps/binance/<UTC 日期>.jsonl`。`BarAggregator::current()` 返回
未闭合根副本，不改变 `feed()`/`finish()` 语义。

**后果**：正面——离线假端口测试可以不连真 WS 验证末根顺序、缺口去重与 Jsonl
落盘；UI 刷新率与 tick 速率解耦，百万根图上末根更新仍是 O(period)。负面——
桥接队列与端口队列各有一份容量，丢弃统计必须相加才准确；缺口起止使用交易所
时间与本地墙上时钟，跨时钟源会有秒级偏差，Jsonl 已标 `estimated:true`。
桌面面板尚未做真实网络长稳验证，只用离线测试覆盖了 UI 侧逻辑。

---

## ADR-023 · 实时 bar 只采交易所 kline，与官方分区物理隔离

**状态**：Accepted（2026-12-05）

**背景**：M4 第二步用 bookTicker 的 bid/ask 中点当价格、`bid_qty + ask_qty`
挂单量之和当成交量，把自算的 1m bar 写进 `bars/tf=1m`。这与 §6.1/§6.3 定义的
交易所 kline 语义完全不同：① "实时 1m 与历史 1m 一致"对拍必败，不是精度问题；
② 回测会拿挂单量当成交量；③ `write_live_bars` 走 anti-join，先落进去的劣质 bar
会让后来导入的官方 klines 被判成"重复"跳过，反向堵死官方数据。

**决策**：
1. 写湖只订阅 `<symbol>@kline_<interval>`，直接落交易所 `o/h/l/c/v/q`；
   `close_ts = ts + interval`（右开区间），不用交易所闭区间末毫秒 `T`；
   `x=false` 的未闭合根不落盘。bookTicker 只留作 UI 快照与 tick 录制，
   `BarAggregator` 仅服务桌面末根展示。
2. 实时 bar 写 `<data_root>/live/bars/...`，与官方 `<data_root>/bars/...`
   物理隔离；回测只读官方目录，官方数据永远优先。
3. `qft-cli compact --data-root <dir> --tf 1m` 按天合并 `part-*.parquet`，
   消除每分钟一个文件（1440/天、4.3 万/月）的膨胀。
4. 延迟显示 `(arrival - event_time) - 稳态最小值` 以消掉本机时钟偏差；
   `msgs/s` 由 UI 对端口 `msgs_total` 相邻采样求差（端口字段本身恒为 0）。

**后果**：正面——`KlineParseTest` 用 3 个交易日约 4320 根官方 1m 做往返，
字段映射逐根一致；真实 `kline_1m` 订阅 75 秒写出 1 根闭合 bar，
`verify --dataset bars` 通过，官方 `bars/` 目录未受影响。
注意往返测试**不证明实时数据与官方对账**，真正的交叉流验证见 ADR-024。负面——USD(S)-M 的
`/public/ws` 不提供 kline（握手成功但零推送），未显式指定 `--ws-base` 时自动
切到官方 Spot 端点，因此实时 kline 与 USD(S)-M bookTicker 并非同一市场；
跨市场混用数据仍不成立。桌面面板仍用 bookTicker 中点做展示，不能与写湖的
kline bar 混为一谈。

**turnover 口径（M5 必读）**：`BarRow.turnover` 在两个数据源里语义不同——
Binance kline 写入的是 `q`（quote volume，计价币数量，如 BTCUSDT 的 USDT），
CTP 写入的是人民币元成交额：真实行情 API 用
`ΔCThostFtdcDepthMarketDataField::Turnover`（当日累计成交额差分），
只有老柜台/桩头没有该字段时才回退到 `LastPrice × VolumeMultiple × ΔVolume`。
真实 `CThostFtdcMdApi` 没有 `ReqQryInstrument`，不能靠行情会话查合约乘数。
两者不可直接比较、相加或混用；做资金曲线、滑点/冲击成本统计前必须先按
合约乘数和计价币统一到同一单位，否则跨市场结果对不上。

---

## ADR-024：用双流交叉验证替代往返测试作为实时数据对账

**状态**：Accepted（2026-12-05）

**背景**：`test_kline_reconcile.cpp` 的做法是"官方 BarRow → 反构造 kline JSON →
`parse_kline` → 比回原值"。这是往返测试，只能证明 JSON→字段的映射与单位、
时间口径没写错；把它描述成"实时数据已与官方 1m 对账"会让读者误判。
另一处问题是 `compact` 不幂等：旧实现按错误的下标识别已合并文件，且不把它
纳入输入；同一天追加分片时会覆盖掉旧行。

**决策**：
1. 往返测试改名为 `KlineParseTest`（`tests/test_kline_parse.cpp`），文档明确
   其边界；真正的对账新增 `kline_1m` + `aggTrade` 双流交叉验证：
   按成交时间分桶、按 `a` 恢复乱序，成交价重建 O/H/L/C、成交量求和重建 V、
   `price×qty` 累加重建成交额，与 kline 逐分钟比较（OHLC 容差 1 tick）。
2. `CrossFlowValidator` 跳过启动预热分钟与断线分钟，避免覆盖不全误报；
   `qft-live` 在退出时打印汇总，不一致返回 3。离线 fixture 进 CI。
3. `compact` 把已合并文件也作为输入，按 `(symbol, ts)` 用 `QUALIFY
   row_number()` 去重；输出先写临时文件再替换；CLI `--data-root` 定义为
   数据湖根目录，误传 `...\live` 时自动识别并提示。

**后果**：正面——对账能覆盖解析错、时间桶错、单位错三类问题，且不需要
REST/API key；本地 10 分钟验收 9 个完整分钟 / 16576 笔成交全部匹配、0 不一致，
启动时那一分钟因采样窗口不完整被跳过。compact 重复执行不产生重复行，
同一天追加分片不丢旧数据，实测已验证（先写临时文件再替换，避免失败丢数据）。
负面——双流对拍依赖同一市场同时提供 kline 与 aggTrade；Spot 与 USD(S)-M
不可混用。启动/断线分钟被跳过，因此对账覆盖率低于运行时长。杀网 30 秒为
`scripts/proxy_outage.py` 的连接级断流（非物理断网），验证到自动重连恢复。

---

## ADR-025：快照按内容变化推送，断流缺口由 qft-live 自身落盘

**状态**：Accepted（2026-12-05）

**背景**：杀网复现暴露两处口径问题。① `SnapshotThrottle::latest()` 在断流后仍保留最后一条快照，30Hz 定时器每拍无条件 `snapshots++`，实测 `msgs=1533 snapshots=2242`——快照多于消息在语义上不可能。② 75 秒短跑断网 30 秒后 `bars_written=0`、实时目录空，既无法区分"恢复后没收到闭合根"与"写盘线程已退出"，也没有 qft-live 侧的缺口证据（只有桌面桥写 gaps）。此外 `minutes=0` 时打印"两路流是否都收到？"把排查方向误导到订阅上。

**决策**：
1. `SnapshotThrottle::clear()` 在 `disconnected` / `failed` / 持续 20s 静默强制断链时清空 `latest_`；定时器仅在 `Subscribed/Stale` 且 `ts/symbol/bid/ask` 与上次推送不同时才计入 `snapshots` 并回调 sink。
2. `qft-live` 增加带 epoch 的状态事件、60s 心跳、`klines/closed` 计数；缺口从最后一条有效行情起算，在恢复时写入 `<bars-root>/gaps/binance/<UTC 日期>.jsonl`，同时让交叉对拍跳过恢复分钟。收口阶段的 `disconnected` 视为正常退出，不记假缺口。
3. `minutes=0` 提示改为"尚未收满一个闭合分钟，建议至少跑 3 分钟"；断网回归统一用 `--duration 180` 而不是 75 秒，要求 `bars_written >= 2`。

**后果**：正面——`snapshots <= msgs_total` 成为可断言的不变量（新增离线回归测试）；180 秒杀网实测断流前 `bars_written=1`、恢复后增长到 `3`，缺口 JSONL 一条，状态事件与 `OUTAGE START/END` 可对齐，证明写盘线程未退出，短窗口 0 根是闭合根采样窗口问题。最终 30 分钟 + 30 秒断流同轮：`bars_written` 断流前 5 → 恢复后 30，`snapshots=13614 <= msgs=54180`，缺口 1 条、退出码 0。负面——同一事件时间的连续快照若价格未变只推送一次，UI 不会收到"无变化的心跳"；缺口起止混用交易所时间与本地墙上时钟，JSONL 继续标 `estimated:true`。

---

## ADR-026：领域层独立，两套 Fill 的收敛期限

**状态**：Accepted（2026-12-07）

**背景**：`docs/architecture/architecture.md §8` 与 `docs/architecture/domain-model.md` 早已规划 `libs/domain / qft_domain`，但代码里只有 `core / engine / indicators / market / market_ws`，订单概念无处安放。M5 交易侧若把状态机塞进 `libs/engine`，会连带把 DuckDB、回测配置和"下一根 open 撮合"语义拖进实盘路径；塞进 `core` 则混淆基础设施与业务语义。

**决策**：
1. 新增 `libs/domain`（目标 `qft_domain`），实现 `docs/architecture/domain-model.md §6` 的 `Order / OrderStatus / OrderEvent / Fill` 与迁移表。依赖方向固定为单向：`core ← domain ← {engine, storage, trade_ctp}`；`market` 不依赖 domain。领域层不含 Qt / duckdb / CTP / storage 类型，只用 core 的 UTC ns 时间与 1e-8 定点。CI 由 `tests/check_domain_deps.cmake` 静态守卫，命中即失败。
2. 状态机事件化：每个 `OrderEvent` 带全局单调 `event_seq`，重复 seq 幂等跳过，累计成交量只认增长，终态只接受迟到成交/查询回报更新统计而不改状态。这样在线乱序到达与按 `event_seq` 排序重放收敛到同一终态，支撑 M5 验收 B/C。`transition()` 只返回 `optional<OrderStatus>`（nullopt = 非法迁移）；错误码 5003 由 `apply_event` / `replay_events` 在真的违反不变量时返回（文档只增不改）。
3. `engine::Fill/Trade`（回测成交，含 signal/fill bar 与滑点）与 `domain::Fill`（成交流水，含 broker_trade_id 去重）**v1 有意并存**：domain 只服务 M5 交易侧，回测侧继续用自己的类型，避免一次性改动 M3 已全绿的行为。收敛期限：M6 组合层引入时统一为 `domain::Fill`，届时回测成交的因果字段作为独立元数据附着，不再各自定义成交。
4. **拒单后迟到成交（脏数据）的降级位置：选 domain 层，不在 `trade_ctp` 适配器捕获错误码**。`Rejected` 收到迟到的 `FillEvent` / `AckFillEvent` 时，`Order::inconsistent_late_fill` 加一；收到 `QueryEvent` 时只记录 seq 并忽略、不计数——查询确认不是成交，算进"脏成交"会歪曲运营语义。三类事件状态与成交量都不变，`apply_event` 返回 ok。理由：柜台先拒单后补推成交在实盘真实存在；若返回 5003 会中断整条 `replay_events`，一条脏事件就能让全天对账失败。计数落在 Order 上而不是单独的 ApplyStats，是为了让在线状态与按 seq 重放得到同一个计数，验收 C 可直接逐字段比对。适配器层仍捕获 5003，但只用于真正的非法迁移（如累计量倒退），不得靠错误码猜测脏事件。

**后果**：正面——交易侧前四个提交（domain / SimTrader / 审计 / RiskGate）不碰任何 CTP 头文件，CI 不依赖 SimNow 权限即可全绿；回测侧零改动。负面——短期内两处 Fill 类型并存，跨层传递需显式转换，M6 前不得把 `domain::Fill` 直接塞进回测结果。

---

## ADR-027：模拟交易层独立于回测引擎

**状态**：Accepted（2026-12-07）

**背景**：M5 需要一个可复现的模拟柜台，用来在不开实盘权限的情况下验证订单生命周期、重启后的序号连续性与事件重放。`libs/engine` 里的 `BacktestClock / BacktestConfig / SimBroker` 属于回测执行器，耦合 DuckDB 与 bar 语义；把模拟盘撮合塞进去会打破 ADR-026 的依赖方向。

**决策**：新增 `libs/simtrade`（目标 `qft_simtrade`），只依赖 `qft_domain + qft_core`，不引用 `engine / storage / CTP / Qt`。内含 `scenario`（固定种子 mt19937、400 笔剧本）、`matching_engine`（市价立即成交、限价穿越按 tick 逐段成交，输出增量成交明细）、`sim_trader`（submit/cancel/query + 回报投递，OrderRef 与 event_seq 带游标以支持重建）。剧本 `submit_tick` 必须非降序，固定种子指纹由单测锁定，避免"全部订单挤在最后一 tick"的伪通过。

**后果**：A/B/C 验收直接落成 ctest：A 逐笔终态与成交明细/守恒式对齐，**B1**（不是完整 B）只覆盖 OrderRef 递增与旧回报幂等，空 OMS 从事件表恢复由 B' 单独验，C 按 seq 重放与在线逐字段相等。失败断言打印首个不一致的订单号、字段、期望/实际与该订单完整事件序列，保证 400 笔规模下可定位。模拟撮合与回测撮合是两套独立模型，不可把本层成交塞回回测结果；M6 统一 Fill 类型时仍需分别保留各自因果字段。

---

## ADR-028：订单审计落在 SQLite 事务表，恢复不一致即拒绝启动

**状态**：Accepted（2026-12-07）

**背景**：M5 验收 B 还缺"新进程 + 空 OMS + 从事件表重建 + 与快照逐字段比对"。仓库里 DuckDB 只用于 Parquet 数据湖查询（ADR-005），SQLite 工作区是已接受的设计（ADR-006）但当时没有代码封装；把订单审计塞进 DuckDB 会把 OLTP 幂等写入混进只读分析层。

**决策**：在 `qft_storage` 内新增 `order_store`，用 SQLite/WAL 建 `orders` 与 `order_events` 两张表，`event_seq` 主键 + `INSERT OR IGNORE` 保证重复投递天然幂等；每 tick 攒一批单事务提交。恢复函数按 `event_seq` 重放后与 `orders` 快照逐字段比对，累计 `inconsistent_recovery`，非零即拒绝启动。`qft_simtrade` 不引用 SQLite，存储是它的消费者。

**后果**：多一个 vcpkg 依赖（sqlite3），但依赖方向保持 `core ← domain ← {simtrade, storage}`；重放所需的下单参数由调用方种子函数提供（测试来自剧本，实盘由在途订单回报重绑定）。拒绝启动优于静默带病运行：脏账本一旦继续交易，后续所有终态与守恒断言都失去意义。

---

## ADR-029：事前风控是纯函数，拒单原因由调用方入审计

**状态**：Accepted（2026-12-07）

**背景**：`execution-risk.md §6.1` 列了 11 条事前规则。若风控自己写日志/发回报，它就要持有 SQLite 连接或 OMS 指针，既无法脱离 IO 单测，也会让"是否放行"依赖外部状态。此外领域模型有 `Created --local_reject--> Rejected` 一条边，但状态机此前只实现了 `Submitted/Unknown --reject--> Rejected`，事前拒单无法落到订单上，事后无法解释"这笔为什么没发"。

**决策**：`libs/domain` 新增 `risk_gate`：`check(request, account_snapshot, limits) -> Allow | Reject{rule, reason}`，无 IO、无连接、无时钟、不改入参，固定短路顺序保证同样输入原因稳定；金额比较走 core 定点，不引入 double 累加。规则集对应 §6.1（实盘开关、名义金额、持仓、杠杆、价格偏离、单量、频率、重复单、时段、可用资金、自成交），每条至少一个可触发单测。**拒单原因由调用方 OMS 投递 `RejectEvent{reason}` 落 `order_events`**，风控本体不碰审计表；`RejectEvent` 增补 `Created -> Rejected` 的 `local_reject` 迁移，与领域模型 §6 对齐。

**后果**：风控可纯函数单测，OMS 承担唯一写入口，避免风控和存储双向依赖。拒单原因随事件入表，空 OMS 重放后 `Order::reject_reason` 逐字段复原（复用 B' 的 `check_order_equal`）。阈值来自 `RiskLimits` 配置，不含 Kill Switch/事中熔断（那是 §6.2/§6.3 的状态机与 IO，不属于本纯函数）。

---

## ADR-030：交易 CTP 适配器只做翻译、重绑定与回报去重

**状态**：Accepted（2026-12-07）

**背景**：CTP 的 `OnRtnOrder`/`OnRtnTrade` 与本地订单状态机是两套语义：CTP 用 `OrderRef`+`FrontID`+`SessionID` 标识报单，`VolumeTraded` 是累计量而 `OnRtnTrade.Volume` 是增量，`OrderSubmitStatus` 才是拒单权威信号。若在适配器里再写一份状态判断，就会与 `domain::apply_event` 形成两套真相，违反 ADR-026。

**决策**：新增 `libs/trade_ctp`（`qft_trade_ctp`），只依赖 `qft_domain + qft_core`，**只做三件事**：① `to_input_order` 把订单意图翻译成 CTP 报单字段（合约代码必须由 `InstrumentRegistry` 提供，禁止用内部 `InstrumentId` 冒充）；② `OrderBinding` 维护 `OrderRef ↔ OrderId/ClientOrderId/OrderSysID` 映射，支持从柜台回报重绑定，并用 `seen_trade_ids` 把增量成交累加成累计量；③ `ReportTranslator` 把回报翻译成 `Ack/AckFill/Reject/Canceled/Fill` 事件并按 `(OrderRef,状态,累计量,提交状态)` 与 `TradeID` 双层去重。**适配器不调用 `apply_event`、不实现状态机**，事件交给 OMS 投影。核心不 include 厂商头，用中性字段结构承载，离线可单测。

**后果**：CTP 语义差异被收在翻译边界内，领域层保持单一状态机；重复回报在翻译层就被消化，不会污染事件日志。可选 IO 层 `libs/trade_ctp_sdk` 包装 `ThostFtdcTraderApi`（完整认证/登录/结算确认链、发单、撤单、查单、`OnRtnOrder`/`OnRtnTrade`/拒单回报 → `ReportTranslator`），会话细节见 ADR-032。本机缺 `thosttraderapi_se.lib`，默认 OFF；CI 用 `release-ctp` 桩编译与测试。订单编号从 `MaxOrderRef` 之后分配，跨交易日重置由调用方负责；**真实 SimNow 联调尚未进行**，不得称作"已接通实盘 CTP"。

**已知限制（P2，v1.0 前处理）**：`OrderBinding` 目前用 `OrderRef` 单键，CTP 只在会话内保证它唯一，断线重连换 session 后重号会命中旧绑定；`find_by_sys_id` 为线性扫描（成交回报 O(n)）。接真实会话层后改用 `(TradingDay, FrontID, SessionID, OrderRef)` 复合键并建 `OrderSysID` 索引，在此之前不得把重绑定表当作跨会话权威。

---

## ADR-031：协议常量按官方头文件对拍，名义金额含合约乘数，恢复双向检查

**状态**：Accepted（2026-12-07）

**背景**：`to_input_order` 初版把 `OrderPriceType`、`CombOffsetFlag`、`TimeCondition/VolumeCondition` 和 `ContingentCondition` 写成魔法字符，实际值全部错位：限价单按市价报出、平今被当强平、`Day` 按 GFS 有效、FOK 语义丢失、止损单退化为普通限价。业务单测只验"字段非空"，无法发现协议常量抄反。风控同样漏掉合约乘数：rb=10、i=100，按 `价×手数` 会把风险敞口低估 10~100 倍。恢复比对只查"快照有、事件无"，事件多出的订单会静默重建且不参与比对。

**决策**：
1. 在 `ctp_fields.hpp` 建唯一常量表 `ctp_const`，逐条标注 `ThostFtdcUserApiDataType.h` 来源；翻译层只引用名字。`TradeCtpProtocolGolden` 逐条对拍。**以官方头文件为准**：`LimitPrice='2'`、`AnyPrice='1'`、`CloseToday='3'`、`CloseYesterday='4'`（`ForceClose='2'`），`IOC='1'`、`GFD='3'`（`'2'` 是 GFS）、`GTC='5'`，FOK = `IOC('1') + CV('3')`，`LastPriceGreaterThanStopPrice='5'`、`LastPriceLesserThanStopPrice='7'`（`'6'` 是 GreaterEqual），`Speculation='1'`、`Hedge='3'`。
2. `Offset::Auto` 是"平今优先还是平昨优先"的业务决策，无协议值：`offset_flag_of` 返回 `nullopt`，`to_input_order` 返回 `Result` 错误，由 OMS 按持仓拆分后再翻译。Stop/StopLimit 必须带有效止损价与触发条件，否则报错。
3. 风控名义金额统一为 **价 × 手数 × 合约乘数**。乘数由 `RiskRequest::qty_multiplier` 从合约表带入（默认 1 只对无乘数品种正确），两级乘法各自判溢出，拒单原因写出带乘数后的金额。
4. `recover_orders` 双向比对：既查"快照有、事件无"，也查"事件有、快照无"；任一不符累计 `inconsistent_recovery` 并拒绝启动。

**后果**：协议语义由 golden 测试守住，常量再写反会被逐条断言抓住；风控阈值不再随品种乘数失真。新增依赖：`RiskRequest` 调用方必须提供正确乘数，否则默认 1 仍可能低估——上线前须用合约表覆盖校验。真实 CTP 联调仍需 SimNow 权限恢复后按开/平今/平昨逐项验。

---

## ADR-032：交易会话走完整认证链、断线撤销 ready，桩化 CI 覆盖 `--feed ctp`

**背景**：上一版把 `auth_code` 塞进 `ReqUserLogin.ProtocolInfo`，且 `start()` 在 `Init()` 后立刻登录；SimNow 强制终端认证时直接认证失败。`OnFrontConnected`/`OnFrontDisconnected` 没接，断线后 `logged_in_` 仍为 true、没有重登录和告警。`--feed ctp` 的 `ReportSink` 是空 lambda，`submit()` 后立刻 `return 0`，进程退出既没等终态也没落审计库。另有限价价被 `AckFillEvent` 当成交价累进均价、没有撤单/查单入口、OrderRef 硬编码、风控被绕过等问题。

**决策**：
1. 会话状态机：`OnFrontConnected → ReqAuthenticate → OnRspAuthenticate 成功 → ReqUserLogin → OnRspUserLogin 成功 → ReqSettlementInfoConfirm → OnRspSettlementInfoConfirm 成功` 才置 ready；旧请求号应答与超时请求一律丢弃/重走。所有 API 请求在工作线程发起，SPI 回调只置标志与翻译回报。
2. `OnFrontDisconnected` 立即清 ready 并通过 `StatusSink` 告警；TCP 重连由 CTP SDK 自身完成，会话层只做指数退避的**重新认证链**，不在回调里二次 `Init`（避免多连接/资源交叉）。`trading_day_` 写入与读取加锁。
3. `--feed ctp` 走同一套 OMS 投影：`recover_orders` → `RiskGate::check` → `Submit/Sent` → `ReportTranslator::to_input_order` → `ReqOrderInsert` → 回报逐条写 `order_events`/`orders` → 等终态或超时非零退出 → `ReqQryOrder/ReqQryTrade` 查单对账。撤单经 `ReqOrderAction`，`OnRspOrderAction`/`OnErrRtnOrderAction` 只告警不改订单状态，终态仍以 `OnRtnOrder` 为准。OrderRef 由登录回报 `MaxOrderRef` 播种 `OrderRefAllocator`，可用 `--order-ref` 覆盖。
4. `AckFillEvent.price<=0` 表示"只确认量、无权威成交价"，domain 只推进 `filled` 不更新 `avg_fill_price`；`OnRtnOrder` 传 0，成交均价只来自 `OnRtnTrade`/查成交。拒单去重键有界（4096 条）。
5. 新增 `release-ctp` preset（`QFT_BUILD_TRADE_CTP_SDK=ON` + `QFT_CTP_SDK_STUB=ON`），仓库内桩头/桩库让会话层与 `--feed ctp` 进 CI；不提供过期合约/价格的默认假数据。

**后果**：桩测试覆盖认证顺序、断线撤销 ready 后重登录、撤单、查单对账、成交均价，以及 CLI 成交/撤单/重启两条闭环；此前 265 行适配器代码从未进 CI 的缺口被堵上。撤单被拒、查询失败只通过 `StatusSink` 告警，不推进 domain 状态。仍是桩环境：真实 SimNow 认证、开/平今/平昨、真实断线恢复与夜盘对拍未验，不得据此宣称 M5 完成或打 `v0.5-ctp`。跨 session 的 OrderRef 单键与 `find_by_sys_id` 线性扫描仍是 P2，v1.0 前改复合键与索引。

---

## ADR-033：协议常量逐条对官方头交叉校验，桩必须能抓协议错

**背景**：ADR-031 的 golden 只断言了"自己抄的那份值"，属于自证循环。`ctp_const::kActionDelete` 被写成 `'3'`（官方 `AF_Delete='0'`、`'3'` 是改单），`submit_status` 整块错位（官方 `InsertRejected='4'`，`'2'` 是 `ModifySubmitted`）。桩不校验 `ActionFlag`、也不注入真拒单，三个撤销/拒单测试全绿；实盘一撤单就会被柜台丢弃，真拒单识别不到、OMS 等满超时。另有两个真实缺陷：零价 `AckFill` 之后 `FillEvent` 因 `cumulative <= filled` 被跳过，均价恒为 0；`OrderBinding` 跨线程改查无锁；`wait_until_ready/wait_queries_done` 的 notify 在锁外，存在丢唤醒窗口。

**决策**：
1. `ctp_fields.hpp` 的常量表补齐官方 6.7.11 的字符枚举全表（Direction/Offset/PriceType/TimeCondition/VolumeCondition/ContingentCondition/HedgeFlag/ForceCloseReason/ActionFlag/OrderSubmitStatus/OrderStatus）。`kActionDelete='0'`、`kActionModify='3'`；SubmitStatus 用 `0/1/2/3/4/5/6`，拒单为 `4/5/6`。`is_rejected()` 同时覆盖三种拒单。
2. 新增可选交叉校验：设置 `QFT_CTP_HEADER_DIR`（或同名环境变量）指向官方 `include` 时，CMake 从 `ThostFtdcUserApiDataType.h` 的 `#define` 生成金标头，`TradeCtpProtocolGolden.EveryConstantMatchesVendorHeaderMacro` 把常量表逐条与厂商宏对拍；缺宏即配置失败，不静默跳过。已做过反向验证：把 `kActionDelete` 改回 `'3'` 会让该用例失败。
3. `release-ctp` 桩变严格：校验请求顺序（未认证不得登录、未登录不得确认结算、未就绪不得报单/撤单/查询），撤单 `ActionFlag != '0'` 直接回错误；可注入 `InsertRejected='4'` 与部分成交→补齐两条回报路径。桩头里的 `THOST_FTDC_AF_Delete` 也按官方改为 `'0'`。
4. `Order` 为"先累计量后成交价"的乱序单独记定价进度：零价 `AckFill`/`QueryEvent` 只推进 `filled`，真实 `FillEvent` 从未定价段补价（初版用 `unpriced_filled`，后经 ADR-034 改为单调 `priced_qty`）。`orders` 快照持久化该列，恢复时双向比对。
5. `OrderBinding` 全部操作内部加锁，查询返回 `BindingEntry` 快照副本而非内部指针；`ready`/`pending_queries` 状态修改与 `cv_.notify_all()` 放进同一把 `mu_` 作用域，消除丢唤醒。
6. P2 顺手收口：`ReqOrderInsert` 提交失败与报单翻译失败都落 `RejectEvent`，DB 不再留下孤立的 Submitted。

**后果**：上一轮"191/191 全绿但协议错漏网"的自证循环被打破；CI 里协议错、乱序请求、错 `ActionFlag`、零价均价都会失败。未设置 `QFT_CTP_HEADER_DIR` 时仍跑仓库内逐条 golden，但那不是厂商头交叉校验。真实 SimNow 联调仍未进行：开仓 → 看 `OnRtnOrder/OnRtnTrade` → 撤单 → 重启查单对账，四步全过前不合 main、不打 `v0.5-ctp`。

---

## ADR-034：定价进度改为显式单调量，回放旧成交不重算均价

**背景**：ADR-033 用 `unpriced_filled = max(0, filled - cumulative)` 从累计量反推未定价段。重启后 `ReqQryTrade` 把历史成交按 cum=1/2/3 再推一遍，而快照已有 `filled=3, avg=3550, unpriced=0`：T1(cum=1) 的反推把定价进度撑回 1，T2(cum=2) 只补 1 手，均价依次漂到 3575/3566。只在"部分成交 + 重启"这种真实场景出现，且 PnL 跟着错。

**决策**：`Order` 改用 `priced_qty`（已计入均价的手数，单调不减）。成交事件只给 `(priced_qty, cumulative]` 这一段补价，`new_priced = min(filled, cumulative)`（补价前已先把 `filled` 推到 `cumulative`）；`cumulative <= priced_qty` 的旧回报整段忽略，不推进 `filled`、不重算均价。零价 `AckFill` 仍只推进 `filled`。`orders` 快照列改为 `priced_qty`：旧库一次性迁移为 `filled - unpriced_filled`（更老的库无该列则按 `filled`），恢复双向比对新列。旧列 `unpriced_filled` 已废弃，仅为迁移读取保留，后续版本可 DROP。新增 `DomainOrder.RestartReplayKeepsAveragePrice`：快照 → 回放旧成交 → 均价与定价量不变，再下一笔真新成交按增量补价。

**后果**：重启回放/查成交对账不会因重复的历史成交漂移均价；定价进度不再是可从累计量反推的派生值。被旧 bug 撑大过 `unpriced_filled` 的库迁移后会得到偏小的 `priced_qty`，首次恢复的快照/事件双向比对会报 `inconsistent_recovery` 并拒绝启动——这是有意的失败模式，不是误报，不得靠放宽比对绕过；正确处置是按 `order_events` 重建快照。仍未做 SimNow 实盘四步联调，合 main 前必须先过 `feat/m5-ctp` 再 `feat/m5-trade`。

---

## ADR-035：验收基线收敛到只编 Release

**背景**：本项目此前以 `debug` preset 作为唯一验收基线（`scripts/dev-build.ps1 -Preset debug`），理由是曾用 release preset 顶替而漏掉 `/WX` 的 C4702 不可达代码告警；`debug-ctp` 随之成为交易线的唯一桩测试入口。同时每轮验收要跑 Debug + Debug-ctp 两套全量构建与 ctest。实际使用者不参与本地调试，全部测试与验收由维护方负责，Debug 已经不是交付配置，继续把 Debug 当基线等于为不发布的配置支付双倍验证成本。

**决策**：只编 Release，验收命令统一为 `scripts/dev-build.ps1 -Preset release` 与 `-Preset release-ctp`。依据有三条，均已逐项核对而非默认成立：① `/W4 /permissive- /utf-8 /WX` 写在顶层 `CMakeLists.txt` 的全局 `add_compile_options`，与 `CMAKE_BUILD_TYPE` 无关，Release 同样对告警致命，C4702 类漏检不会重现；② 全仓库没有运行期 `assert()`（只有 `static_assert`，编译期常量，不受 `NDEBUG` 影响），也没有 `#ifdef _DEBUG` 分支（仅有一个运行期环境变量 `QFT_LIVE_DEBUG`），Release 与 Debug 的行为差异只剩优化器；③ DuckDB 的 `/MD`↔`/MDd` ABI 守卫在 Release 下天然匹配官方预编译 DLL，不再需要为 Debug 单独准备一套依赖。配套改动：新增 `release-ctp`（仓库内桩）与 `release-ctp-real`（本机厂商 SDK）preset；`core-only` 改继承 `release`；`scripts/dev-build.ps1` 默认 preset 改为 `release`；`scripts/verify-m0.ps1` 与 `.github/workflows/ci.yml` 同步切到 `release` / `core-only` / `release-ctp`；Debug 相关预设（`debug` / `debug-ctp` / `debug-ctp-real` / `vs2022-debug`）全部删除，不留作备用。文档与 README 中的"实测"数字必须用 Release 实测重填，不得沿用 Debug 的旧值。

**后果**：CI 与本地只验证实际交付的配置，验收耗时下降，且不再有"Debug 能编、Release 编不过"这类只在发布前才暴露的差异。代价是 Debug 配置不再被持续编译，Debug 专属的编译器/运行库差异（例如迭代器调试级别相关问题）不会被自动发现；若将来确需对照排查，显式新增一个 Debug 预设即可重建该配置。验收口径同时由"Debug 全绿"改为"Release 全绿"，README、runbook、CI 步骤名与 preset 表中的测试数均以 Release 实测为准。

---

## ADR-036：结算对账以 TradeID 为键，日报与 metrics.json 同构

**背景**：收盘后（或夜盘开始前）必须回答两个问题：柜台认的账和本地记的账是不是同一本；今天到底赚了多少、花了多少手续费。原来的交易链路只有下单前的风控与重启时的订单级恢复，没有"结算时拿柜台账本和本地账本逐笔比"这一环；日报也不存在。对账如果只在日志里打一行字，出问题时无法定位、更无法在无人值守的机器上自动停摆。

**决策**：
1. **比对键用 TradeID，不用 OrderRef**。OrderRef 只存在于进程内的 `OrderBinding`，重启后即丢失——而结算对账恰恰是跨重启的场景（本地账本来自 SQLite，柜台账本来自查成交）。TradeID 既在柜台 `ReqQryTrade` 的回单里，也在本地 `FillEvent.broker_trade_id` 里持久化，两侧天然对得上。
2. **三类差异固定命名，各归各类**：柜台有本地没有 → `recon-warn`；本地有柜台没有 → `recon-missing-local`；两侧都有但数量不一致 → `recon-qty-mismatch`。差异一律让进程以退出码 4 结束（拒单停摆），明细追加落 `logs/recon-YYYYMMDD.log`。
3. **日报字段与 M3 回测的 `metrics.json` 同构**：`trade_count`（平仓笔数）、`turnover`、`fee_ratio`、`final_equity_raw` 两边同名同义；实盘另补 `fill_count`（成交笔数）、`total_fee_raw`、`realized_pnl_raw`、`available_raw`、`positions`、`unmatched_closing_qty`。
4. **日报落 SQLite + markdown**：SQLite 新增 `daily_reports` 表，存与 `metrics.json` 同构的 JSON 载荷，同一 `trading_day` 覆盖写；markdown 落 `logs/daily-YYYYMMDD.md`。storage 不解析载荷内容——和 `order_events` 存 payload 是同一模式，避免在 storage 与 trade_ctp 之间共享类型造成依赖倒置。
5. **已实现盈亏按开平 FIFO 配对**；配不上的平仓量记入 `unmatched_closing_qty`，不猜盈亏。**手续费口径与 engine 一致**：名义额 × 单边费率，费率由 `--fee-rate` 显式提供，默认 0——不编造手续费。名义金额走两级饱和乘法（价 × 手数 × 乘数），溢出按饱和语义处理并置算术错误标志。
6. **桩能注入三类差异**（`QFT_CTP_STUB_RECON_DIFF=extra|missing|mismatch`），使"差异必须被发现、必须非零退出"成为可复现的验收项，而不是只能靠人肉核对。

**后果**：结算差异会让进程非零退出，调度必须停摆等人处理——这是有意的失败模式，不得用"有差异也继续跑"绕过去。日报与回测口径一致，两边可直接对比；但手工填写的费率会直接进日报，费率必须来自真实合约费率表，否则日报里的手续费与真实值不一致。对账只覆盖成交级（TradeID）；柜台侧独有的资金/持仓差异仍靠账户快照的有效性检查拦截，不在本 ADR 范围内。

---

## 索引

| ADR | 主题 | 状态 |
|---|---|---|
| 001 | C++23 | Accepted |
| 002 | Qt Widgets | Accepted |
| 003 | LGPL 许可策略 | Accepted |
| 004 | CMake + vcpkg | Accepted |
| 005 | Parquet + DuckDB | Accepted |
| 006 | SQLite 工作区 | Accepted |
| 007 | 六边形架构 | Accepted |
| 008 | 单线程引擎 | Accepted |
| 009 | 定点数 | Accepted |
| 010 | 自绘图表（初版 OpenGL） | Superseded by 015 |
| 011 | CTP + Binance | Accepted |
| 012 | C++ 策略优先 | Accepted |
| 013 | 回测实盘统一 | Accepted |
| 014 | Schema/文档版本化 | Accepted |
| 015 | QPainter + LOD 图表 | Accepted |
| 016 | 最小闭环同根 close 成交 | Superseded by 017 |
| 017 | SimBroker 事件队列消除 look-ahead | Accepted |
| 018 | 金额乘比率改用 128 位中间量 | Accepted |
| 019 | 小数手 sizing 与资金不足显式终态 | Accepted |
| 020 | QSslSocket 自实现最小 WebSocket 客户端 | Accepted |
| 021 | 连接失败与静默流的一等状态 | Accepted |
| 022 | 实时面板的 UI 线程批量桥接 | Accepted |
| 023 | 实时 bar 只采交易所 kline，与官方分区物理隔离 | Accepted |
| 024 | 双流交叉验证与 compact 幂等 | Accepted |
| 025 | 快照按内容变化推送与 qft-live 缺口落盘 | Accepted |
| 026 | 领域层独立与两套 Fill 的收敛期限 | Accepted |
| 027 | 模拟交易层独立于回测引擎 | Accepted |
| 028 | 订单审计落在 SQLite 事务表，恢复不一致即拒绝启动 | Accepted |
| 029 | 事前风控是纯函数，拒单原因由调用方入审计 | Accepted |
| 030 | 交易 CTP 适配器只做翻译、重绑定与回报去重 | Accepted |
| 031 | 协议常量按官方头文件对拍，名义金额含合约乘数，恢复双向检查 | Accepted |
| 032 | 交易会话完整认证链、断线撤销 ready，桩化 CI 覆盖 `--feed ctp` | Accepted |
| 033 | 协议常量对官方头交叉校验，严格桩抓协议错，未定价成交量与线程安全 | Accepted |
| 034 | 定价进度改为显式单调量，回放旧成交不重算均价 | Accepted |
| 035 | 验收基线收敛到只编 Release | Accepted |
| 036 | 结算对账以 TradeID 为键，日报与 metrics.json 同构 | Accepted |
| 037 | 验收判据机器化：穷举矩阵、确定性调度、变异测试与运行期守卫 | Accepted |
| 038 | 运行期不变量必须登记，守卫的存在性由机器证明 | Accepted |

## ADR-037：验收判据机器化——穷举矩阵、确定性调度、变异测试与运行期守卫

**背景**：ADR-035 删掉了 Debug 构建，生产路径上不再有运行期 `assert()`。而"顺序错""状态回退"这类问题恰恰是偶发的：上一轮复审顺着实现读一遍就撞出两个 bug（给已成交的单发撤单、把 ready 置在状态发布之前），两个都属于"顺着读才会撞上"的类别——依赖某个人某次恰好读了那一段代码。上一轮用"修复后连跑 5 轮全绿"作为证据，但那在概率上区分不了"真修好了"和"窗口变窄了"。复审者自己也是抽样的：靠"更仔细地读"不可靠。

**决策**：把"读代码"从发现手段降级为假设来源，把判据交给机器。四条机制落地：

1. **状态转移穷举矩阵**（`tests/test_domain_order_matrix.cpp`）。`transition(OrderStatus, OrderEventData)` 是纯函数，11 个状态 × 12 个事件变体 = 132 格，一次穷举完。golden 表由 `docs/architecture/domain-model.md` §6.1 的状态机推导，不照抄实现；每格判据是"有值时目标状态精确匹配、非法格必须 nullopt 且错误信息含状态名与事件名、非法迁移后订单保持原样"。golden 表自身也带机器判据（每行长度必须等于事件数、每个字母必须可反解）——手写的表同样会写错，表错了会把实现"改对成错"。另加随机事件流属性测试（固定种子 20000 轮）覆盖"多步叠加才失效"，断言终态不可再变、累计量单调、定价进度不超成交量、迟到回报不得重算均价。
2. **命令 × 状态表**（`qft::domain::cancel_action_for`）。外部命令该不该发，由状态机回答，不再由调用方手写 if 分支。原先"已成交的单又被发撤单"就是手写分支漏了格子导致的。
3. **确定性调度注入点**（`TraderSdkAdapter::set_schedule_hook`）。顺序类问题靠重复跑无法证明，因此在"状态已发布、ready 尚未置位"这个临界窗口埋一个可注册的钩子，让等待线程在此刻读一次 `state()`：顺序写反时这一步必然读到旧状态，问题从偶发变成 100% 复现的一次断言。钩子是进程级原子函数指针，默认空指针，生产路径只有一次原子读。
4. **变异测试**（`scripts/mutation-check.ps1` + `scripts/mutation-manifest.txt`）。把"改回去看用例有没有牙"制度化：清单里每条都是一次故意破坏，脚本逐条应用、重建、只跑指定用例，**用例必须失败**才算这条变异被抓住；抓不住即报"测试没牙"并以非零码退出。安全要求：任何中断都还原文件（用备份副本而非 `git checkout`，避免丢掉未提交的改动），且 find 必须在文件里唯一出现——匹配不到就报错，绝不静默跳过。
5. **运行期守卫**（`qft/core/guard.hpp` 的 `QFT_ENSURE`）。Release 常开的廉价不变量检查：失败不 abort，写一条带稳定 tag 的结构化日志并置 degraded 标志，由上层（CLI 入口）决定是否安全停摆。这是删掉 Debug 后的必要补偿。已接入：往终态单打命令（领域层，所有路径必经）、状态发布早于 ready 置位、刷新间隔不小于合并窗口。

**后果**：验收从"读代码 + 抽样跑"变为"机器判据 + 清单"。三条直接证据：① 穷举矩阵在落地当天就抓出两个真 bug——`transition(Unknown, QueryEvent{confirmed=Created})` 允许把订单退回 Created（之后 submit 重新合法，等于重复下单），以及查询确认"仍在挂单、零成交"被按累计量判成 PartiallyFilled（凭空多出 0 手成交的部分成交）；② 变异测试在本轮暴露了四处测试自身的弱点——"查询次数 ≤ 2"的上界松到抓不住合并窗口失效（改为"恰好 1 次"）、属性测试只用单一价格导致均价区间断言完全失效、守卫写成 `if (false)` 被编译器当不可达分支删掉（等于没有守卫）、清单与代码失配导致"变异没生效"被误读成"测试没牙"；③ 确定性调度点让"ready/publish 顺序写反"从"连跑 5 轮全绿"变成必现失败。代价是新增约 1300 行测试与两个脚本，单轮变异测试耗时约 3～5 分钟（要逐条重建），因此它不是 CI 每次都跑的门禁，而是改核心模块后手动跑一遍的检查。这些机制（连同 ADR-038 的登记表）都不替代真实柜台联调：它们能证明"逻辑按规格走"，不能证明"柜台会这么回"。

---

## ADR-038：运行期不变量必须登记，守卫的存在性由机器证明

**状态**：Accepted（2026-12-09）

**背景**：ADR-037 给生产路径补了 `QFT_ENSURE` 守卫，但守卫的失效方式是静默的，而且恰好是本轮真遇到过的三种：条件写成 `if (false)` 会被编译器折叠成不可达分支（等于没有）；守卫被挪到恒真位置，永不触发；守卫被整行删掉，编译与测试都没有任何噪声。第三种最危险——用例若只断言"事后行为"，守卫删了它照样绿。本轮两个实例直接印证：`ready_publish_order` 原先写在 publish 之后（恒真，永不触发）；`cancel_on_terminal` 的触发用例在守卫被删后仍然通过（只验了"没崩"）。于是"仓库里到底有哪些守卫、每条有没有用例证明它真会触发"只剩"某次复审顺手扫一遍"这一条路，和 ADR-037 之前"靠读代码发现 bug"是同一种缺陷，只是移到了守卫这一层。

**决策**：把守卫登记做成可执行判据，四件套：

1. **登记表** `scripts/invariants.txt`：一行一条，TAB 四列 `tag / test / mutation / intent`。`tag` 与代码里 `QFT_ENSURE(cond, "tag")` 的第二个参数逐字相同；`test` 是 ctest 用例全名；`mutation` 是对应的变异条目 id（没有就写 `-`）；`intent` 一句话说明守住什么。`tag = never_fires` 是负例探针（断言"通过时不记录"），不登记为不变量。
2. **校验脚本** `scripts/check-invariants.ps1`，三道校验：①（硬）代码扫描出的 tag 集合与登记表双向差集，代码有表里无、表里有代码无都失败；②（硬）每条 `test` 能被 `ctest -N` 解析且实际执行通过，`Guard.<tag>_Fires` 形式的触发用例还要求源码四断言齐全（记录数 +1、tag 精确匹配、degraded 置位、进程继续执行），防止写一个"跑了就算过"的空用例；行为用例（非 `Guard.` 前缀）证明不了守卫被触发，因此必须填 `mutation`，至少由变异守住行为；③（软）diff 里新增了 `QFT_ENSURE` 但登记表没同步，只告警不失败——它防的是"忘了登记"，不该挡住正常合并，但要出现在 CI 日志里。
3. **CI 硬门禁**：`.github/workflows/ci.yml` 在 release-ctp 构建之后跑 `check-invariants.ps1 -Preset release-ctp -Base origin/main`。放这条链是因为 SDK 侧的触发用例只在这条链上编译。
4. **每夜变异**：`.github/workflows/mutation-nightly.yml` 每晚跑一轮 `mutation-check.ps1`（release-ctp），还原后跑全量 ctest。变异测试要逐条重建，不适合每次 CI 都跑；而"改核心模块时记得手动跑"同样会漂移，所以交给定时任务。

**后果**：守卫存在性从"读代码"变成"跑一条命令"，CI 出现不一致即红；代价是每条守卫必须配一条真能触发它的用例，或一条变异。它证明不了"守卫条件写对了"——差集只认 tag 字面量，把 `!x` 写成 `x` 照样过校验 ①，那部分仍靠变异与触发用例的四断言兜底，因此本机制与 ADR-037 是叠加而非替代。登记表自身也会漂移：tag 改名、用例改名都会让校验 ①/② 失败，这是有意的——改名时同步改表，好过半年后没人知道这条守卫守的是什么。校验 ② 只跑登记的那几条用例，秒级可完成，因此能进每次 CI。

---

> 返回 [文档索引](../README.md)
