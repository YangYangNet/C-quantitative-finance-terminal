# qfterm — C++ 金融量化终端

一个本地优先、单人可维护的桌面量化终端：**数据 → 研究 → 回测 → 模拟 → 实盘 → 监控** 全链路在同一个进程、同一套策略 API 上完成。

> 当前状态：**设计基线 v0.1（2026-12-03）**，仓库内只有构建与约定，尚无实现代码。
> 设计文档在本地维护、**不纳入版本库**；但它仍是开发的验收标准：代码可以改，偏离设计必须先改设计，重大取舍补一条 ADR。

---

## 这个项目是什么

- 一个 Windows 优先（Linux 次之）的 **C++23 / Qt 6 桌面程序**，不是 Web 平台、不是 SaaS。
- 一个 **事件驱动** 的回测与实盘共用引擎：同一份策略代码，回测、模拟盘、实盘零修改切换。
- 一个 **本地数据湖**：Parquet 存行情，DuckDB 做查询，SQLite 存工作区状态，不依赖任何云服务。
- 一个 **可组装的终端**：行情、图表、下单、持仓、风控、回测报告都是可停靠面板，布局可保存。

## 这个项目不是什么

- 不是高频交易系统：目标延迟是**毫秒级**，不是微秒/纳秒级，不做内核旁路、FPGA、colo。
- 不是多用户平台：没有账户体系、没有权限模型、没有多租户隔离。
- 不是“全市场全品种一次做完”：v1 只做**中国期货（CTP）+ 加密货币（Binance）**两类接入，股票接口留抽象。
- 不是策略超市：不内置几十个策略，只提供 SDK、示例和回测框架。

---

## 设计文档

设计文档在本地维护，**不纳入版本库**，避免把内部设计随仓库分发。它位于本机 `docs/` 目录：设计文档按职责分 5 类，另有 `notes/` 记录踩坑与关键信息。

| 目录 | 回答什么问题 |
|---|---|
| `overview/` | 为什么做、做什么、什么时候做 |
| `architecture/` | 系统怎么分层、领域对象长什么样 |
| `subsystems/` | 行情、存储、回测、执行与风控、界面、策略 SDK 各自怎么实现 |
| `engineering/` | 用什么工具、按什么规矩写 |
| `reference/` | 14 条 ADR 与速查附录 |
| `notes/` | 踩过的坑、验证过的命令、外部接口的变化 |

文档仍是开发标准：实现与设计冲突时**先改设计再改代码**；环境事故与第三方接口的坑记在 `notes/`，不写进设计文档。仓库内只保留结论性的设计基线与构建方式（见下两节）。

---

## 设计基线速览

| 维度 | 决策 |
|---|---|
| 语言标准 | C++23（MSVC 19.44+ / GCC 15+ / Clang 20+） |
| UI | Qt 6.12 LTS Widgets（LGPLv3 动态链接），自绘图表 |
| 构建 | CMake ≥ 3.28 + Ninja + vcpkg manifest（Qt 用官方安装器） |
| 存储 | Parquet 数据湖 + DuckDB 查询 + SQLite 工作区 |
| 架构 | 六边形：`domain` ← `engine`，feeds/brokers/storage 实现端口 |
| 并发 | 单线程确定性引擎 + IO 线程 + UI 线程，bounded 队列通信 |
| 回测/实盘 | 同一 `Engine`，只换 `Clock`、`Feed`、`Broker` 实现 |
| 精度 | 定点数 `int64 × 1e-8`，金额与价格都不用 `double` |
| 实盘接入 | 中国期货 CTP（6.7.x）、Binance USDⓈ-M（WebSocket） |
| 测试 | GoogleTest + 回放夹具 + 黄金回测 + ASan/UBSan/TSan |

## 本机环境（已核实，2026-12-03）

| 组件 | 现状 | 建议 |
|---|---|---|
| Visual Studio | 2022 Community 17.14（MSVC 14.44） | 直接可用 |
| CMake | 4.1.1 | 直接可用 |
| vcpkg | 2025-09-03 基线 | 升级到最新 tag 并固定 baseline |
| Qt | 6.5.3 | **升级到 6.12 LTS**（MSVC 2022 x64） |
| Ninja | 未安装 | `winget install Ninja-build.Ninja` 或随 VS 安装 |
| MinGW g++ 15.2 | 有 | 不作为主工具链，仅用于交叉验证 |

> Qt 6.5 可以先把界面跑起来，但新项目不应从 6.5 起步：6.12 是 2026-09 发布的 LTS，官方支持 5 年。

## 第一周做什么

```powershell
# 1. 安装工具（只缺 Ninja 和 Qt 6.12）
winget install Ninja-build.Ninja
# Qt 6.12 LTS 用 Qt Online Installer 装 msvc2022_64，勾选 Qt Base / Network / Svg

# 2. 初始化构建（M0 骨架落地后可用）
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
.\build\debug\apps\desktop\qfterm.exe
```

M0 的具体任务与验收见本地路线图文档。

## 仓库约定

```
libs/          core / domain / indicators / util（M0 起）
engine/        ports / core / execution / risk / backtest
feeds/         行情适配器：ctp / binance / replay
brokers/       券商适配器：paper / ctp / binance
storage/       Parquet / DuckDB / SQLite
strategy/      策略接口与注册表；strategies/ 放用户策略；sdk/ 放作者头文件
apps/          desktop（qfterm）与 cli（qft-cli）
tests/         单元、集成、黄金回测、基准
scripts/       构建辅助、本地文档链接检查（check_docs_links.py）、数据导入脚本
config/        qfterm.toml 等运行配置
third_party/   CTP 等无法走包管理器的 SDK
data/          本地数据湖（git 忽略）
```

完整仓库树与构建规则见本地工程实践文档（`docs/engineering/engineering.md`）。

## 许可

私有项目。第三方依赖许可清单与合规要求记录在本地技术栈文档中。
