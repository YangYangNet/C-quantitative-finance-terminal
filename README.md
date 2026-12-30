# qfterm — 虚拟资金决策模型验证沙盒

**唯一真实的是市场价格变化；钱是虚拟的，不进市场。**

qfterm 是一个本地优先、单人可维护的 C++23 / Qt 6 桌面程序：真实行情流入 → 决策模型用虚拟资金做决策 → 每笔决策与结果落盘为实验记录 → 结果回流用于优化模型。目的是用虚拟货币结合真实市场，检验能否磨出一个在**未见行情**上依然有效的决策模型。

完整主线定义见 [docs/概览/愿景.md](docs/概览/愿景.md)、[决策闭环](docs/架构/决策闭环.md) 与 [ADR-040](docs/参考/架构决策记录.md#adr-040产品主线重定义为虚拟资金决策模型验证闭环)；文档索引见 [docs/README.md](docs/README.md)。

## 这个项目不是什么

- 不是实盘交易终端：不接柜台报单、不做实盘对账、不设 Kill Switch；虚拟账本与真实交易实现硬隔离。
- 不是高频交易系统：不做内核旁路、FPGA、colo。
- 不是多用户平台：没有账户体系、权限模型或多租户隔离。
- 不是一次性回测器：核心是「决策 → 结果 → 反馈优化」的持续闭环，不是跑完出一份报告。

## 技术选型

| 维度 | 选择 |
|---|---|
| 语言标准 | C++23（MSVC 14.44+） |
| 前端 | Qt 6.12 LTS Widgets（LGPLv3 动态链接），K 线 `QPainter` 自绘 + LOD 金字塔 |
| 后端 | C++23 单进程事件驱动内核 + DuckDB / Parquet 数据湖 |
| 模型 | 执行策略 C++（与闭环零修改共用）；离线研究与优化 Python（`research/`，数据湖只读） |
| 构建 | CMake ≥ 3.28 + Ninja + vcpkg manifest；Qt 用官方安装器 |
| 精度 | 定点数 `int64 × 1e-8`，价格与金额不用 `double` |
| 市场数据 | 真实 Binance USDⓈ-M 与 CTP 行情源，缺口/乱序显式标记，禁止插值伪造 |

三层选型的复核依据见 [ADR-039](docs/参考/架构决策记录.md#adr-039三层选型复核与-python-离线研究层)。

## 构建与验收

前置条件：Windows 10/11 x64、Visual Studio 2022（C++ 桌面工作负载）、CMake ≥ 3.28、Ninja 1.12+、Qt 6.12.1 `msvc2022_64`（Base / Network / Svg）、git 版 vcpkg（能解析 `vcpkg.json` 的 `builtin-baseline`）。

`CMakePresets.json` 只引用环境变量，不含本机路径：

```powershell
$env:QT_ROOT    = 'D:\Qt\6.12.1\msvc2022_64'
$env:VCPKG_ROOT = 'D:\Tools\vcpkg'

cmake --preset release
cmake --build --preset release
ctest --preset release
.\build\release\apps\desktop\qfterm.exe
```

也可以运行 `powershell -ExecutionPolicy Bypass -File scripts\dev-build.ps1 -Preset release`，它会自动准备 MSVC 环境后完成构建与 ctest。本项目**只编 Release**（[ADR-035](docs/参考/架构决策记录.md#adr-035验收基线收敛到只编-release)），`/WX` 全局生效。

无 Qt 链路（core + CLI + 测试）：

```powershell
cmake --preset core-only
cmake --build --preset core-only
ctest --preset core-only
```

当前实测门禁（2026-12-30，本机 Release / MSVC 14.44 x64）：

| 链路 | ctest 结果 |
|---|---|
| `release` | **142/142**（1 skipped） |
| `core-only` | **133/133**（1 skipped） |

CI：`.github/workflows/ci.yml` 在 windows-2022 上固定 vcpkg baseline（`VCPKG_COMMIT` 与 `vcpkg.json` 一致），缓存 Qt 与 vcpkg 产物，跑 `release` 与 `core-only` 两条链。`python scripts/check_docs_links.py` 校验全部文档相对链接与锚点。

## 命令行

```powershell
$qft = '.\build\release\apps\cli\qft-cli.exe'
& $qft --version
& $qft config check --file config\config.toml
& $qft config init  --file D:\qfterm-data\config.toml
```

非法 TOML、未知配置项、类型不符、整数越界与数值超范围都会报错并返回非零退出码；所有键支持 `QFT_<SECTION>_<KEY>` 环境变量覆盖。

### 数据湖

CSV 导入先写 staging、校验 `high >= low`、按 `(symbol, ts)` 去重并与目标分区已有数据 anti-join（同一文件重复导入不会增加行数），再原子提交到 Hive 分区 `data/bars/tf=1m/exchange=SHFE/year=2026/part-000001.parquet`。

CSV 列契约（价格是 **1e-8 定点整数**，不能写小数）：

| 列 | 类型 | 单位 / 说明 |
|---|---|---|
| `ts` | int64 | epoch ms(13位) / us(16位) / ns，或 ISO8601（可带 `Z`、`±HH:MM`），统一转 UTC ns |
| `close_ts` | int64 | 可选，缺省为 `ts + 周期` |
| `symbol` | string | 合约代码，如 `rb2601` |
| `open` `high` `low` `close` | int64 | **1e-8 定点**：真实价 × 1e8，`3500.5` 必须写 `350050000000` |
| `settlement` | int64 | 同上定点；缺省 0 |
| `volume` `turnover` `open_interest` | int64 | 原始整数；缺省 0 |
| `bar_index` | int32 | 缺省 0 |

```powershell
& $qft import csv --file D:\data\rb2601-1m.csv --tf 1m --exchange SHFE --data-dir D:\qfterm-data
& $qft verify --dataset bars --tf 1m --exchange SHFE --symbol rb2601 --data-dir D:\qfterm-data
& $qft replay --dataset bars --tf 1m --symbol rb2601 --limit 5 --data-dir D:\qfterm-data
& $qft snapshot --tf 1m --exchange SHFE --data-dir D:\qfterm-data
& $qft export --dataset bars --tf 1m --symbol rb2601 --data-dir D:\qfterm-data --out D:\out\rb2601.parquet
& $qft import parquet --file D:\out\rb2601.parquet --tf 1m --exchange SHFE --data-dir D:\qfterm-data-copy
```

`verify` 由 DuckDB 只读查询 Parquet，检查行数、UTC 时间范围与四项质量异常（`high < low`、空值、`open/close` 越出 `[low,high]`、`(symbol,ts)` 重复）；相邻 `ts` 间隔大于周期只作为 `gap_violations` 报告。

参考数据三张全量快照写在 `data_root/reference/`，从 CSV 导入并原子替换：

```powershell
& $qft reference import --kind instruments --file D:\data\instruments.csv --data-dir D:\qfterm-data
& $qft reference import --kind calendar    --file D:\data\calendar.csv    --data-dir D:\qfterm-data
& $qft reference import --kind actions     --file D:\data\actions.csv     --data-dir D:\qfterm-data
& $qft reference show --kind instruments --data-dir D:\qfterm-data
& $qft calendar check --date 2026-01-05 --exchange SHFE --data-dir D:\qfterm-data [--strict]
& $qft action factor --symbol rb2601 --as-of 2026-03-01 --data-dir D:\qfterm-data
```

`snapshot` 用规范化 JSON（每个 parquet 的相对路径、行数、字节 SHA-256）的 SHA-256 前 12 位作为 `snapshot_id`，保证回测输入可复现。

### 研究层

`research/` 是 Python 3.12 离线研究与优化层，只读数据湖，产出参数、规则或模型文件，不回写数据湖。`Research.GoldenMatchesCppBacktest` 让 Python 参考实现与 `qft-cli backtest` 逐字段对拍 `trades.csv` 与 `metrics.json`，并比对数据湖指纹。依赖锁定见 [research/requirements.lock](research/requirements.lock)，边界见 [research/README.md](research/README.md)。

## 安装与启动

```powershell
# 生成 NSIS 安装包（需先构建 release；NSIS 通过 winget install --id NSIS.NSIS 安装）
.\scripts\package-desktop.ps1

# 从构建目录启动（脚本设置正确的工作目录，确保相对路径配置能加载）
.\scripts\start.ps1
```

卸载只删程序，用户数据（由 `config.toml` 的 `general.data_dir` 决定，默认 `D:\qfterm-data`）不删。开发安装：`cmake --install build\release --prefix D:\qfterm-install`。

## 目录结构

```
libs/core/         配置、Decimal、Result、日志、版本、运行期守卫
libs/indicators/   SMA / EMA 纯函数
libs/engine/       确定性回测引擎、策略接口、虚拟账本结算与报告
libs/market/       MarketDataPort、Binance 解析、有界队列、tick 录制
libs/market_ws/    BinancePort / WS 客户端（Qt，独立库）
libs/market_ctp/   CTP 行情采集
libs/market_ctp_sdk/ 可选 CTP 行情厂商 SDK 适配
storage/           Parquet 导入、DuckDB 查询/校验、ReplayFeed、快照/导出
apps/desktop/      Qt Widgets 桌面终端（qfterm）
apps/live/         qft-live 实时行情录制器
apps/cli/          命令行（qft-cli）
research/          Python 离线研究层（数据湖只读）
tests/             单元测试、集成测试、黄金对拍
scripts/           构建与验证脚本
config/            运行配置
docs/              设计文档、ADR、子系统规格
```

## 许可

本项目使用 [MIT License](LICENSE)。第三方依赖遵循各自许可证；Qt 为 LGPLv3，分发时需动态链接、允许用户替换 Qt 库，并随包附带 LGPLv3 文本与 Qt 版权声明。
