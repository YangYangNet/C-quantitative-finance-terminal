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

---

> 返回 [文档索引](../README.md)
