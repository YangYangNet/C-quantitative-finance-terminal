# qfterm — C++ 金融量化终端

一个本地优先、单人可维护的桌面量化终端：**数据 → 研究 → 回测 → 模拟 → 实盘 → 监控** 全链路在同一个进程、同一套策略 API 上完成。

> 状态：早期开发，M0（工程骨架）阶段，尚无可用功能。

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

老机器若仍用二进制分发版 vcpkg，验收脚本会检测到并跳过 manifest install、复用已装依赖；
要按 baseline 全新安装依赖，请 clone git 版 vcpkg 并设 `$env:QFT_VCPKG_ROOT` 指向它。

本机专属路径和临时验证 preset 放在不入库的 `CMakeUserPresets.json`。首次配置会由 vcpkg
按 baseline 锁定版本安装依赖，需要几分钟；之后增量构建应低于 5 秒。

CI：`.github/workflows/ci.yml` 在 windows-2022 上固定 vcpkg 到与 `builtin-baseline` 相同的
commit，并直链下载 Qt 6.12.1 预编译包（无需 Qt 账号），跑 debug 与 core-only 两条链路的
configure / build / ctest。升级依赖时须同步更新 `vcpkg.json` 的 baseline 与 workflow 的
`VCPKG_COMMIT`。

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

非法 TOML 会输出错误码、行号与列号并返回非零退出码；未知配置项、类型不符、枚举非法
同样会报错。所有键都支持 `QFT_<SECTION>_<KEY>` 环境变量覆盖（全大写）。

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

## 目录结构

```
libs/          core / domain / indicators / util
engine/        端口定义、事件循环、撮合、组合、风控
feeds/         行情适配器：ctp / binance / replay
brokers/       交易适配器：paper / ctp / binance
storage/       Parquet / DuckDB / SQLite
strategy/      策略接口与注册表
apps/          desktop（qfterm）与 cli（qft-cli）
tests/         单元测试、集成测试、黄金基准
scripts/       构建与验证脚本
config/        运行配置
third_party/   CTP 等无法走包管理器的 SDK
```

## 许可

本项目使用 [MIT License](LICENSE)。

第三方依赖遵循各自的许可证，其中 Qt 为 LGPLv3：分发时需要动态链接、允许用户替换 Qt 库，并随包附带 LGPLv3 文本与 Qt 版权声明。
