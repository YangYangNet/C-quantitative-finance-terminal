# QuantSandbox — 量化决策验证沙盒

**QuantSandbox**（内部代号 QFT，二进制名 `qft-cli` / `qft-desktop`）是一个本地运行的**决策模型验证沙盒**：接入 A 股真实行情，用虚拟资金按决策模型实时决定买入与卖出，每次卖出沉淀一条带真实结果的数据样本，用于检验模型「在没见过的行情上是否依然有效」。

- **不进市场**：虚拟撮合、虚拟资金，不连接任何券商，不存在真实报单入口。
- **确定性可复现**：同一设定重跑三次，逐笔决策与结果完全一致；每轮实验带数据指纹、运行指纹与可比性键。
- **反自欺设计**：只消费已封口 Bar、成交严格晚于决策（`fill_ts > decision_ts`）、成交假设显式披露、假设不同的实验标记「不可直接比较」。

> ⚠️ 本项目用于个人研究与策略验证，**不构成任何投资建议**；基线模型是对照参照，不是盈利策略。

---

## 功能特性

**桌面端（Qt 6.12 Widgets）**

- 实时行情 K 线图，启动即预热 320 根历史 K 线，图表先行可用
- 全市场合约选择器：5500+ A 股与指数，行业 / 市值 / 板块 / 主题多维筛选、表头排序、批量加自选
- 自选面板 + 虚拟账户 + 决策日志同屏；个人中心统一管理偏好、模型参数、数据与备份
- 深浅双主题、红涨绿跌可配、三套布局预置（日内 / 研究 / 回放）；启动默认「未开始决策」

**决策引擎（C++23，事件驱动）**

- 逻辑时钟沙盒，回放与实时共用同一套代码；指数只聚合行情、不参与决策
- 显式成交假设：成交价规则（`next_quote` / `next_bar_open` / `limit`）、滑点、手续费、最低手续费、成交量占比上限
- A 股交易约束：整手（100 股）、T+1、涨跌停（主板 10% / 创业板与科创板 20% / 北交所 30%），拒单原因明确落盘
- 成本情景一键对比（`cost-scenarios`）：每个成本倍数重跑完整沙盒，而非事后改收益

**研究与验证**

- 实验档案：每轮写入假设、指纹与逐笔决策，可导出 / 备份 / 单笔追溯
- Python 参考实现逐字段对拍（黄金用例），数据湖指纹保证研究过程不污染数据
- 统计门槛工具：PSR / DSR（Bailey & López de Prado）、带 embargo 的 walk-forward 切分

---

## 系统架构

```
apps/desktop  Qt 桌面端（主窗口、图表、合约选择器、个人中心）
apps/cli      qft-cli 命令行（sandbox / cost-scenarios / history / import / export / backup ...）
libs/core     定点数、时间、指纹、错误与日志（零依赖）
libs/market   行情接入与合约元数据（腾讯快照与 K 线、新浪全市场清单）
libs/storage  Parquet 数据湖与导入
libs/engine   虚拟账本与 PaperBroker（成交假设、约束、拒单）
libs/strategy 决策模型接口（Strategy + ParamSchema）与基线 ma_cross
libs/archive  实验档案与可比性键
research/     Python 研究层：对拍、统计门槛（只读数据湖）
```

唯一跨语言交接面是 **Parquet 数据湖**：研究层只读，产出参数或模型文件，绝不回写运行进程。

---

## 快速开始

### 环境要求（Windows）

| 依赖 | 版本 |
|---|---|
| Windows | 10 / 11 x64 |
| MSVC | VS 2022 17.14+（MSVC 14.44 工具集） |
| Qt | 6.12.x `msvc2022_64`（LGPLv3 动态链接） |
| vcpkg | 提供 `duckdb / fmt / spdlog / tomlplusplus / gtest` |
| CMake | ≥ 3.28，Ninja 生成器 |

### 配置环境变量

```powershell
$env:QT_ROOT     = 'D:/Qt/6.12.1/msvc2022_64'   # 按本机 Qt 路径调整
$env:VCPKG_ROOT  = 'D:/Tools/vcpkg'             # 按本机 vcpkg 路径调整
```

### 构建与测试

```powershell
# 一键构建两个预设并跑全部测试（推荐）
./build/ci.ps1 -Action all

# 或分预设手动执行
cmake --preset release      # 桌面端 + CLI（含 Qt）
cmake --build --preset release
ctest --preset release

cmake --preset core-only    # 仅核心链（无 Qt，用于快速验证内核）
cmake --build --preset core-only
ctest --preset core-only
```

产物位于 `build/<preset>/bin/`：`qft-desktop.exe`（桌面端）与 `qft-cli.exe`（命令行）。

### 运行

```powershell
# 桌面端：启动后先预热历史 K 线，默认未开始决策，手动点「开始决策」才会产生决策
build/release/bin/qft-desktop.exe

# CLI：对历史行情跑沙盒并写入实验档案（开启 A 股交易约束）
build/release/bin/qft-cli.exe sandbox --file tests/data/ma_cross_65min.txt `
    --symbols sh600519 --cash 1000000.00 --enforce-rules --archive-dir data/experiments

# CLI：成本情景对比（零成本 / 默认 / 2 倍 / 4 倍各重跑一遍完整沙盒）
build/release/bin/qft-cli.exe cost-scenarios --file tests/data/ma_cross_65min.txt `
    --symbols sh600519 --cash 1000000.00

# CLI：全市场合约清单（来自 config/instruments.csv，含行业与市值）
build/release/bin/qft-cli.exe instruments --symbol sh600519

# CLI：历史 K 线预热数据
build/release/bin/qft-cli.exe history --symbol sh600519 --timeframe m1 --limit 320
```

### 同步全市场合约清单

```powershell
python scripts/sync_instruments.py   # 新浪全量 A 股 + 申万一级行业 → config/instruments.csv
```

---

## 项目结构

```
├── apps/            桌面端与 CLI 入口
├── libs/            core / market / storage / engine / strategy / archive
├── research/        Python 研究层（对拍与统计，只读数据湖）
├── tests/           单元与黄金用例测试（ctest）
├── config/          instruments.csv（全市场合约）、holidays.csv、config.toml
├── docs/            需求、设计、接口、调研文档（见下方导航）
├── scripts/         合约同步、开发构建辅助脚本
└── data/            数据湖与实验档案（本地生成，不入库）
```

---

## 文档导航

完整文档在 [`docs/`](docs/README.md)：

- [产品需求](docs/需求文档/产品需求.md) — 系统是什么、给谁用、要有哪些功能
- [接口文档](docs/设计文档/接口文档.md) — 三层之间交换哪些数据、按什么约定（含 API-13 合约选择器 / API-17 个人中心 / API-18 交易约束与成本情景）
- [后端设计](docs/设计文档/backend/后端设计.md) / [前端设计](docs/设计文档/frontend/前端设计.md) / [模型设计](docs/设计文档/model/模型设计.md)
- [量化交易开源生态与最佳实践调研](docs/研究/量化交易开源生态与最佳实践调研.md) — 主流框架机制、最佳实践清单与本项目的落地记录

---

## 数据源与合规

- 行情数据来自腾讯公开行情接口（快照 / K 线）与新浪公开列表接口（全市场合约、申万行业），**仅供个人研究**，禁止商用或转售数据。
- 指数代码（如 `sh000001`）只参与行情聚合与图表展示，不进入决策与成交。
- 所有虚拟成交均写入显式成交假设；实验档案的可比性键保证「假设不同的实验不直接比较」。

## 路线图

- [x] 事件驱动沙盒、虚拟账本、实验档案与指纹
- [x] 全市场合约选择器、历史 K 线预热、个人中心
- [x] A 股交易约束（整手 / T+1 / 涨跌停）、Schema 驱动模型参数表单
- [x] 成本情景对比、PSR / DSR / walk-forward 统计工具
- [ ] 更多决策模型与组合级（多标的截面）模型
- [ ] 逐 bar 历史回放（当前「回放」为布局预置）
- [ ] DSR / CPCV 汇入自动研究流水线，生成多路径报告

## 免责声明

本项目仅用于量化研究与技术学习，不提供证券投资咨询服务；所有成交均为虚拟撮合，与任何真实资金无关。使用本项目产生的任何投资决策及其后果由使用者自行承担。
