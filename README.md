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
- CMake ≥ 3.28
- Qt 6.12 LTS，套件 `msvc2022_64`，组件 Qt Base、Qt Network、Qt Svg
- vcpkg

```powershell
# 1. 把 CMakePresets.json 里的 Qt 与 vcpkg 路径改成你本机的安装位置
# 2. 配置、构建、测试
cmake --preset debug
cmake --build --preset debug
ctest --preset debug

# 3. 运行
.\build\debug\apps\desktop\qfterm.exe
```

首次配置会由 vcpkg 按 manifest 安装依赖，需要几分钟；之后的增量构建是秒级。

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

本项目尚未选定开源许可证，保留所有权利。

第三方依赖遵循各自的许可证，其中 Qt 为 LGPLv3：分发时需要动态链接、允许用户替换 Qt 库，并随包附带 LGPLv3 文本与 Qt 版权声明。
