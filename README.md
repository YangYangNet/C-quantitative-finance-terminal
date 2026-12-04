# qfterm — C++ 金融量化终端

一个本地优先、单人可维护的桌面量化终端：**数据 → 研究 → 回测 → 模拟 → 实盘 → 监控** 全链路在同一个进程、同一套策略 API 上完成。

> 状态：早期开发，M0 工程骨架已完成；M1 第一步（数据湖 + DuckDB 查询/回放）已落地。
>
> 设计基线 21 篇文档已纳入版本库，索引见 [docs/README.md](docs/README.md)。

## 这个项目是什么

- 一个 Windows 优先（Linux 次之）的 **C++23 / Qt 6 桌面程序**，不是 Web 平台、不是 SaaS。
- 一个 **事件驱动** 的回测与实盘共用引擎：同一份策略代码，回测、模拟盘、实盘零修改切换。
- 一个 **本地数据湖**：Parquet 存行情，DuckDB 做查询，SQLite 存工作区状态，不依赖任何云服务。
- 一个 **可组装的终端**：行情、图表、下单、持仓、风控、回测报告都是可停靠面板，布局可保存。

## 这个项目不是什么

- 不是高频交易系统：目标延迟是**毫秒级**，不做内核旁路、FPGA、colo。
- 不是多用户平台：没有账户体系、没有权限模型、没有多租户隔离。
- 不是“全市场全品种一次做完”：当前只规划**中国期货（CTP）+ 加密货币（Binance）**两类接入，股票接口留抽象。
- 不是策略超市：不内置几十个策略，只提供策略接口、示例和回测框架。

## 技术选型

| 维度 | 选择 |
|---|---|
| 语言标准 | C++23（MSVC 19.44+ / GCC 15+ / Clang 20+） |
| UI | Qt 6.12 LTS Widgets（LGPLv3 动态链接），K 线图自绘 |
| 构建 | CMake ≥ 3.28 + vcpkg manifest；Qt 用官方安装器 |
| 存储 | Parquet 数据湖 + DuckDB 查询 + SQLite 工作区 |
| 架构 | 六边形：`domain` ← `engine`，行情/券商/存储适配器实现端口 |
| 并发 | 单线程确定性引擎 + IO 线程 + UI 线程，有界队列通信 |
| 回测/实盘 | 同一个 `Engine`，只替换 `Clock`、`Feed`、`Broker` 实现 |
| 精度 | 定点数 `int64 × 1e-8`，价格与金额不用 `double` |
| 行情与交易 | 中国期货 CTP、Binance USDⓈ-M |

## 构建

前置条件：

- Windows 10/11 x64，Visual Studio 2022（MSVC 14.4x，含 C++ 桌面开发工作负载）
- CMake ≥ 3.28、Ninja 1.12+
- Qt 6.12 LTS，套件 `msvc2022_64`，组件 Qt Base、Qt Network、Qt Svg
- **git 版** vcpkg（`vcpkg.json` 的 `builtin-baseline` 需要能解析到对应 commit；二进制分发版无 `.git`，不可用）

`CMakePresets.json` 只引用环境变量，不含本机路径：

```powershell
$env:QT_ROOT    = 'D:\Qt\6.12.1\msvc2022_64'
$env:VCPKG_ROOT = 'D:\Tools\vcpkg'   # git clone https://github.com/microsoft/vcpkg

cmake --preset debug
cmake --build --preset debug
ctest --preset debug
.\build\debug\apps\desktop\qfterm.exe
```

若 cl.exe 找不到，请在 "x64 Native Tools Command Prompt for VS 2022" 中执行上述命令；
也可以运行 `powershell -ExecutionPolicy Bypass -File scripts\verify-m0.ps1`，它会一次性完成
配置、构建、测试、启动与增量构建耗时验收（目标 < 5s）。

验收脚本默认使用 git 版 vcpkg：`D:/Tools/vcpkg`（baseline 与 `vcpkg.json` 一致，
全局 `installed/` 里 DuckDB 同时装有 Debug/Release 两套）。为避免本机重复编译
DuckDB（30–60 分钟），脚本默认以 `VCPKG_MANIFEST_MODE=OFF` 复用这套已装依赖；CI
仍按 baseline 走 manifest 全新安装。想在本机验证依赖可复现性，设
`$env:QFT_VCPKG_MANIFEST='ON'`。其他机器请设 `$env:QFT_VCPKG_ROOT` 指向自己的
git 版 vcpkg；二进制分发版（无 `.git`）无法解析 baseline，也无法提供 ABI 匹配的
DuckDB Debug 库，旧路径 `D:/Visual Studio/vcpkg` 已不再作为默认。切换模式后若报
依赖找不到，删除 `build/<preset>/CMakeCache.txt` 重新 configure。

本机专属路径和临时验证 preset 放在不入库的 `CMakeUserPresets.json`。首次配置会由 vcpkg
按 baseline 锁定版本安装依赖，需要几分钟；之后增量构建应低于 5 秒。

CI：`.github/workflows/ci.yml` 在 windows-2022 上用 workflow 顶层的 `VCPKG_COMMIT` 固定
vcpkg checkout，并在 configure 前校验它与 `vcpkg.json` 的 `builtin-baseline` 一致，防止两处
漂移；Qt 6.12.1 预编译包走公开 7z 直链（无需 Qt 账号）。流水线还缓存 Qt 解压目录与 vcpkg
下载/二进制产物，跑 debug 与 core-only 两条链路的 configure / build / ctest。升级依赖时须
同步更新 `vcpkg.json` 的 baseline 与 workflow 顶层的 `VCPKG_COMMIT`，否则 CI 会直接失败。

一键验收（含增量构建计时）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\verify-m0.ps1
```

## 命令行

```powershell
.\build\debug\apps\cli\qft-cli.exe --version
.\build\debug\apps\cli\qft-cli.exe config check --file config\config.toml
.\build\debug\apps\cli\qft-cli.exe config init  --file D:\qfterm-data\config.toml
# 覆盖已有文件必须显式加 --force
.\build\debug\apps\cli\qft-cli.exe config init --file config\config.toml --force
```

非法 TOML 会输出错误码、行号与列号并返回非零退出码；未知配置项、类型不符、整数越界、
枚举非法、数值超出范围同样会报错。所有键都支持 `QFT_<SECTION>_<KEY>` 环境变量覆盖（全大写）。

### 数据湖（M1）

CSV 导入会先写 staging、校验 `high >= low`、按 `(symbol, ts)` 去重并与目标分区已有数据
做 anti-join（同一文件重复导入不会增加行数），再原子提交到 Hive 分区
`data/bars/tf=1m/exchange=SHFE/year=2026/part-000001.parquet`。

CSV 列契约（价格是 **1e-8 定点整数**，不能写小数）：

| 列 | 类型 | 单位 / 说明 |
|---|---|---|
| `ts` | int64 | 时间：epoch ms(13位) / us(16位) / ns，或 ISO8601（可带 `Z`、`±HH:MM`），统一转 UTC ns |
| `close_ts` | int64 | 可选，缺省为 `ts + 周期`；同上格式 |
| `symbol` | string | 合约代码，如 `rb2601` |
| `open` `high` `low` `close` | int64 | **1e-8 定点**：真实价 × 1e8，`3500.5` 必须写 `350050000000` |
| `settlement` | int64 | 同上定点；缺省 0 |
| `volume` `turnover` `open_interest` | int64 | 原始整数；缺省 0 |
| `bar_index` | int32 | 缺省 0 |

写成小数会直接报错并给出正确样例，例如 `open=3500.5` →
`open 必须是 1e-8 定点整数（如 3500.5 写成 350050000000）：非法值 3500.5`。

```powershell
$qft = '.\build\debug\apps\cli\qft-cli.exe'
& $qft import csv --file D:\data\rb2601-1m.csv --tf 1m --exchange SHFE --data-dir D:\qfterm-data
& $qft verify --dataset bars --tf 1m --exchange SHFE --symbol rb2601 --data-dir D:\qfterm-data
& $qft replay --dataset bars --tf 1m --symbol rb2601 --limit 5 --data-dir D:\qfterm-data
& $qft snapshot --tf 1m --exchange SHFE --data-dir D:\qfterm-data
& $qft export --dataset bars --tf 1m --symbol rb2601 --data-dir D:\qfterm-data --out D:\out\rb2601.parquet
# 把外部 Parquet（或上面的导出文件）导入数据湖，同样按 (symbol,ts) 幂等去重
& $qft import parquet --file D:\out\rb2601.parquet --tf 1m --exchange SHFE --data-dir D:\qfterm-data-copy
```

`verify` 由 DuckDB 只读查询 Parquet，报告行数、UTC 时间范围，以及四项质量异常的计数
（均为 0 才通过）：`high < low`、关键列空值、`open/close` 越出 `[low,high]`、
`(symbol,ts)` 重复。相邻 `ts` 间隔大于周期只作为 `gap_violations` **报告**，不参与
通过判定——真实期货数据有午休、夜盘断开和周末，按物理时钟判缺口会误报；等交易日历
落地后再按交易时段判定。也可以加 `--expect-rows 43200`、`--from`、`--to` 做精确验收。
`replay` 走 `ReplayFeed` 端口，逐条按时间顺序吐出 `BarRow`；`--limit` 默认 5，
显式写 `--limit 0` 表示全部，后续回测引擎复用同一接口。

参考数据（M1）：三张全量快照写在 `data_root/reference/`，从 CSV 导入并原子替换。

```powershell
& $qft reference import --kind instruments --file D:\data\instruments.csv --data-dir D:\qfterm-data
& $qft reference import --kind calendar    --file D:\data\calendar.csv    --data-dir D:\qfterm-data
# 只有表头的 CSV 默认拒绝覆盖；确需清空旧快照时加 --force
& $qft reference import --kind actions     --file D:\data\actions.csv     --data-dir D:\qfterm-data
& $qft reference show --kind instruments --data-dir D:\qfterm-data
& $qft calendar check --date 2026-01-05 --exchange SHFE --data-dir D:\qfterm-data [--strict]
& $qft action factor --symbol rb2601 --as-of 2026-03-01 --data-dir D:\qfterm-data
```

合约表含 SCD2 的 `valid_from/valid_to`；`reference show` 会把 `tick_size` 等 1e-8 定点
整数显示成人读小数（`50000000` → `0.5`）。日历表区分“交易日 / 非交易日 / 日历未覆盖”
三态，`--strict` 在未覆盖时返回退出码 3，M3 回测据此触发补数据；公司行动表汇总截至
指定日期的拆分因子与累计现金分红，供 M3 回测复权使用。

`snapshot` 对数据湖做内容寻址快照：`snapshot_id` 是规范化 JSON（每个 parquet 的相对路径、
行数、字节 SHA-256）的 SHA-256 前 12 位，同一批数据无论何时计算都得到同一个 id，
可用于回测输入的可复现校验。`export` 用 DuckDB 把匹配的数据导出为单个 Parquet，
支持 `--symbol`、`--from`、`--to` 过滤。

### DuckDB 构建配置（重要）

**Debug 与 Release 必须用同一构建配置的 DuckDB**：Debug 可执行文件是 `/MDd`，若链接
Release 版 DuckDB（`/MD`），`std::string` 等 STL 对象跨 DLL 边界时布局不一致，会崩溃。
本项目用 vcpkg manifest 按 `builtin-baseline` 锁定 DuckDB，vcpkg 会分别构建 debug 与
release 两套库，CMake 按当前配置自动选择 ABI 一致的那套。**不要**手动把某个预编译
DuckDB 目录写进 `CMAKE_PREFIX_PATH` 来混搭不同配置。CMake 现在会主动检查导入的
DuckDB 目标是否带当前构建配置（Debug/Release）的专用库，缺少时直接配置失败并提示
如何切换 vcpkg，不会再出现"Release 库被 Debug 悄悄链接、ctest 崩溃"的情况。CI 全程
使用 vcpkg 版本，本机默认用 `D:/Tools/vcpkg`，两边一致。Visual Studio 多配置生成器
在 configure 期没有 `CMAKE_BUILD_TYPE`，守卫会直接放行（导入目标本身带 Debug/Release
全套配置，实际配置在 build 期选择）。想用 VS 生成器可直接
`cmake --preset vs2022`，再 `cmake --build --preset vs2022-debug --config Debug`。

### M1 实测验收（真实数据）

数据来源：Binance 现货 BTCUSDT，5 年日线（1826 根）+ 2025 全年 1m（525600 根），
用 `scripts/fetch_benchmark_data.py` 下载并转成 1e-8 定点 CSV；Release 预设、
MSVC 14.44 x64，数据目录 `D:\qfterm-data`。

| 指标 | 实测 | 目标 |
|---|---|---|
| 5 年日线 + 1 年 1m 导入 | **8.15 s** | < 120 s |
| 同一 1m 文件重复导入 | 4.86 s，写入 0 行，跳过 525600 行 | 0 重复行 |
| 单合约 1 年 1m 扫描查询（`bench query` 的 `scan_ms`） | **19–20 ms** | < 300 ms |
| 同数据集完整物化回放（`replay_ms`，含 52 万 `BarRow` 构造） | 383–399 ms | 参考值，不作为查询口径 |
| 质量报告（行数、空值、OHLC、重复） | 1m 525600 行 / 1d 1826 行，全部通过 | 全部为 0 |
| 桌面端首屏（最近 5000 根，显示 240 根） | **59–73 ms** | < 500 ms |
| 桌面端 5m 周期（1m 聚合出 5000 根） | **99–109 ms** | < 300 ms 或显示加载态 |

复现命令：

```powershell
python scripts/fetch_benchmark_data.py --out-dir D:\qft-bench-data --symbol BTCUSDT
$qft import csv --file D:\qft-bench-data\BTCUSDT-1d-5y.csv --tf 1d --exchange BINANCE --data-dir D:\qfterm-data
$qft import csv --file D:\qft-bench-data\BTCUSDT-1m-1y.csv --tf 1m --exchange BINANCE --data-dir D:\qfterm-data
$qft bench query --dataset bars --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data
$qft verify --dataset bars --tf 1m --exchange BINANCE --data-dir D:\qfterm-data --expect-rows 525600
.\build\release\apps\desktop\qfterm.exe --bench
```

不装 Qt 也能构建 core + CLI + 测试：

```powershell
cmake --preset core-only
cmake --build --preset core-only
ctest --preset core-only
```

## 安装与调试

```powershell
cmake --install build\debug --prefix D:\qfterm-install
```

安装目录包含两个可执行文件、`qft_core` 静态库、公共头文件、默认配置，以及 Qt 运行时 DLL
与 `platforms`、`styles`、`imageformats` 插件。

用 Visual Studio 打开本目录后，`.vs\launch.vs.json` 已配置 `qfterm` 与 `qft-cli` 的启动项、
工作目录和调试环境变量；启动项目默认为 `qfterm`。

## M2 第一步 · 主窗口图表

`qfterm` 启动即从数据湖读取最近 5000 根 K 线并画出蜡烛图 + 成交量副图（默认显示
最近 240 根），拖到最左边界会异步加载更早一页（以最左一根的 `ts` 为界），不会让人误以为
数据只有一屏。左侧自选列表来自 `reference/instruments.parquet`，未导入时回退到内置列表。
点击合约切换图；滚轮以鼠标位置为锚缩放，左键拖拽平移，十字光标悬浮显示 OHLCV。
停靠布局（左自选 / 中图表 / 右视图）、当前合约和周期写入
`QStandardPaths::AppConfigLocation` 下的 `qfterm.ini`，重启后恢复（不会再写进 exe 目录）。

切合约/周期时 DuckDB 查询在线程池里执行，界面立即显示"加载中…"，不会卡住 UI 线程。
`--bench` 模式为可复现计时仍走同步加载。

启动前请确认 `config/config.toml` 的 `general.data_dir` 指向已导入数据的数据湖，
或用 `qft-cli reference import --kind instruments` 导入合约元数据。
`qfterm --bench` 只加载一次数据并打印耗时，不进入事件循环，方便自动化验收。

## M2 第二步 · 指标与多周期

- `libs/indicators`（`qft_indicators`）：纯函数 `sma` / `ema`，输出与输入等长、下标一一对应；
  前 `period-1` 根是预热期为 `nullopt`，第 `period-1` 根起才有值。EMA 用前 `period` 根的
  SMA 播种，`alpha = 2/(period+1)`。有独立单测覆盖预热期、递推和非法周期。
- 主图叠加 MA5 / MA10 / MA20，图例显示当前数值；指标序列与 `bars_` 下标对齐，
  所以缩放/平移时指标线不会漂移。
- 周期下拉只列数据湖里真正有 parquet 的周期；若存在 1m，则自动追加 5m / 15m / 1h
  ——这些周期由 DuckDB 从 1m 聚合（open 取桶内最早、close 取最新、high/low 取极值、
  volume/turnover 求和），不需要单独导入。对拍测试验证 5m 结果与 1m 一致。
- 数据不足 `kMinVisible` 根时视窗钳制用「实际根数」作上界，不再触发
  `std::clamp(lo > hi)` 的未定义行为；纯计算逻辑在 `apps/desktop/chart_math.hpp`，有单测。
- 湖里已有该周期的 parquet 时直接读取，不再从 1m 聚合；派生周期只回扫最近
  `limit × 桶宽 × 2` 的时间窗（max(ts) 由 Parquet 统计回答），结果在 UI 侧缓存，
  切回刚看过的周期耗时为 0 ms。

## M2 第三步 · 百万根与 LOD

视窗上限从 1000 根放开到 100 万根，绘制走 LOD 金字塔：桶宽 1,2,4,…,4096，
每桶合成一根 OHLC + 成交量，绘制复杂度与屏幕像素同阶（百万根只画约千根）。
MA 每个桶只采样一个点，缩小后不会漂移。翻页阈值按数据层 spec 设置：1m 为 5000 根、
派生周期 5m/15m/1h 为 2000 根（与 `QuerySpec.aggregated.limit` 对齐，否则这三个周期
永远只有 2000 根、拖到最左就顶死），所以各周期拖到最左都能继续向前加载；
翻页失败或返回 0 行只提示并保留现图，同时复位请求标记。
数据容器用 `deque`，前置新页只搬移新增分块（不是 memmove 全部百万根），MA 用 deque
头插增量更新，因此连续翻页不会越翻越卡。交互收尾：`Home/End` 跳最早/最新、
双击复位默认档位、缩放到全部数据（百万根一键全览）。
十字光标的价格/时间轴有吸附标签，时间轴刻度按可见跨度自动在时分秒 / 月日时分 / 月日 / 年月间切换。

### M2 硬指标（Release，100 万根 1m，BENCH1M / BENCHX）

用 `scripts/generate_benchmark_bars.py` 生成 1,000,000 根确定性 1m Bar，导入后实测：

| 指标 | 实测 | 目标 |
|---|---|---|
| 打开到首屏（取 5000 根，显示 240 根） | **70–96 ms** | < 1 s |
| 首屏可见根数 | **240** | 240 |
| 切 5m / 15m / 1h（从 1m 聚合，2000 根/页） | **51–61 ms** | < 300 ms |
| 百万根 LOD 缩放帧率（60 帧离屏渲染） | **58.5–65.3 FPS（15.3–17.1 ms/帧）** | ≥ 50 FPS |
| 翻页到底（200 页 × 5000 根） | **1,000,000 行，重复 0，乱序 0** | 不重不漏 |
| 连续翻页 prepend（GUI 实测 Release，199 页） | **p50=1 ms / p95=2 ms / max=9 ms** | 单次 ≤16 ms |
| 连续翻页整帧（GUI 实测 Release，199 页） | **p50=10 ms / p95=11 ms / max=16 ms** | 无 >50 ms 卡顿（Debug 亦达标：整帧 max=48 ms） |

复现命令：

```powershell
python scripts/generate_benchmark_bars.py --out D:\qft-bench-data\BENCH1M-1m-1M.csv
$qft import csv --file D:\qft-bench-data\BENCH1M-1m-1M.csv --tf 1m --exchange BENCHX --data-dir D:\qfterm-data
$qft bench page --dataset bars --tf 1m --symbol BENCH1M --exchange BENCHX --data-dir D:\qfterm-data
.\build\release\apps\desktop\qfterm.exe --bench
.\build\release\apps\desktop\qfterm.exe --bench-cycle
.\build\release\apps\desktop\qfterm.exe --bench-lod
.\build\release\apps\desktop\qfterm.exe --bench-paging --symbol BENCH1M
```

`--bench-lod` 会把 100 万根一次性读进内存并离屏渲染 60 帧，输出平均耗时与 FPS；
`--bench-cycle` 连续切 1m/5m/15m/1h 打印每次加载耗时。两者都不进入事件循环。
`--bench-paging` 是**真实 GUI**（`show()` + 事件循环）连续翻页基准：先画最近一页，
再逐页 prepend 更早的 5000 根并强制重绘，输出 prepend 与整帧的 p50/p95/max。

## M3 收尾 · 回测（无 look-ahead）

`libs/engine` 提供 `BacktestClock`、`Strategy` 接口、`MaCrossStrategy`、
`SimBroker` 事件队列，以及 `run_backtest<FeedT>` / `run_backtest_summary<FeedT>`；
Feed 复用 M1 的 `storage::ReplayFeed`。策略在 bar 收口产生信号，
下一根 `open ± 滑点` 成交；`fill_ts > signal_ts` 由 §8 断言强制。
旧的同根 close 口径 ADR-016 已被 [ADR-017](docs/reference/adr.md) 取代。

- `backtest` 输出 equity CSV、交易明细 CSV、`metrics.json` 与叠加 buy & hold 的 HTML 曲线。
- `optimize` 做网格搜索与 walk-forward 样本外验证，输出可复现结果表。
- 数量按 **1e-8 定点小数** 计算（`--step` 默认 0.0001、`--reserve` 默认 1%、
  `--min-notional` 默认 10 元），不再要求整手；现金不足时以
  `ended_reason=insufficient_cash` **显式终止**，不再逐根空转刷无效订单。

**真实数据（含真实成本）**：

```powershell
$qft backtest --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 200000 --fee 0.0005 --slippage 2 `
  --out equity-btcusdt.csv --trades trades-btcusdt.csv `
  --report metrics-btcusdt.json --html equity-btcusdt.html
```

实测：`bars=228045 closed_trades=7265`（交易明细 14530 行，含双边）、
`final=10.65 total_return=-0.999947 max_drawdown=0.999947 win_rate=0.15031`，
`expired_orders=1`（其中资金不足 1 张）、`lookahead_violations=0`、
`ended_reason=insufficient_cash`、终止于 `2025-06-08T08:44:00Z`，`cagr=null`。
样例中 14530 条成交全部满足 `fill_ts > signal_ts`，成交价相对当根 `open`
的偏差恰为 2 bps（≤0.02%）；同参数重跑两次 trades/metrics 的 SHA-256 完全一致。

**这里必须说清楚**：小数手修好后，双均线在 1m 上每 6~8 根就换仓一次，
200000 元、0.05% 双边费率下光手续费就吃掉 70% 初始资金；策略在 6 月真正亏到
低于最低名义额而终止。此前"2 bps 只让收益从 -0.62 略降到 -0.62"的说法
**不成立**——那是整数手在 4 月买不起 1 枚 BTC、后续 8 个月没有交易造成的假象。
0 滑点基线同样在 8 月因资金不足终止（`total_return=-0.999939`），
说明主导因素是手续费频率，不是滑点。要跑满 12 个月，需要降低换手或费率，
例如 `--fee 0 --slippage 0` 时 `bars=525600 closed_trades=16651`、
`final=124542.10 total_return=-0.37729`、`ended_reason=end_of_feed`，
交易明细 33302 行覆盖 2025 年 1~12 月全部 12 个月，`expired_orders=0`。

**合成数据（流程验证，会定点溢出终止）**：

```powershell
$qft backtest --tf 1m --symbol BENCH1M --exchange BENCHX --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 1000000 --fee 0.0005 --slippage 2 --report metrics.json
```

实测：第 **434811** 根因定点溢出终止，`bars=434811`、equity CSV 同行数，
`total_return=46116.9`、`cagr=null`（附 `cagr_note`）、`lookahead_violations=0`、
`expired_orders=0`。BENCH1M 是合成大幅震荡数据，满仓复利撞 `int64` 上限，
数字只用于验证流程，不可当作策略收益展示。

**参数扫描与样本外**：

```powershell
$qft optimize --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 3-20 --slow 20-60 --walk --folds 2 --cash 200000 --fee 0.0005 --slippage 2 `
  --out optimize.csv
```

实测 737 组合（`fast < slow`，已排除 fast==slow 的零交易退化组合）、2 折
walk-forward：fold1 训练窗 `2025-01-01~2025-05-02` 的 `train_ret=-0.9099`、
OOS `-0.9112`；fold2 训练窗 `2025-01-01~2025-09-01` 的 `train_ret=-0.9920`、
OOS `-0.9272`。两折训练结果不再相同（旧版整数手 sizing 让差异窗口没有交易）。
输出表含 `train_window/oos_window` 起止日期，`optimize` 用 `vector<BarRow>`
全量载入（1M 根约 64MB），网格再大需注意内存。详见 [回测子系统](docs/subsystems/backtest.md)。

## 目录结构

```
libs/core/       配置、Decimal、Result、日志、版本
libs/indicators/ SMA / EMA 纯函数
libs/engine/     M3：BacktestClock、Strategy/双均线、SimBroker、回测与报告
storage/         Parquet 导入、DuckDB 查询/校验、ReplayFeed、快照/导出
apps/desktop/    Qt Widgets 图表（qfterm）
apps/cli/        命令行（qft-cli）
tests/           单元测试、集成测试、黄金基准
scripts/         构建与验证脚本
config/          运行配置
docs/            设计文档、ADR、子系统规格
```

> 规划中的 `engine/`、`feeds/`、`brokers/`、`strategy/` 顶层目录尚未建立；
> 当前回测最小闭环在 `libs/engine`，Feed 复用 `storage/ReplayFeed`。

## 许可

本项目使用 [MIT License](LICENSE)。

第三方依赖遵循各自的许可证，其中 Qt 为 LGPLv3：分发时需要动态链接、允许用户替换 Qt 库，并随包附带 LGPLv3 文本与 Qt 版权声明。
