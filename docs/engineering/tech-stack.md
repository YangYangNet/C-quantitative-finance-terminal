# 技术栈与选型

> 状态：设计基线 v0.1 · 版本号是"锁定基线"，升级必须走 ADR。选型原则：**少依赖、可离线、许可干净、单人能修**。

## 1. 版本锁定表

| 组件 | 版本 | 用途 | 许可 | 引入方式 |
|---|---|---|---|---|
| C++ 标准 | C++23 | 语言 | — | `target_compile_features(cxx_std_23)` |
| MSVC | 19.44（VS 2022 17.14） | Windows 主编译器 | 商业/社区 | 已安装 |
| GCC | 15.2+ | Linux 构建 / 交叉验证 | GPLv3 + Runtime Exception | CI |
| Clang | 20+ | 静态分析 / sanitizer | Apache-2.0 | CI |
| CMake | ≥ 3.28（本机 4.1.1） | 构建 | BSD-3 | 已安装 |
| Ninja | 1.12+ | 生成器 | Apache-2.0 | 待安装 |
| vcpkg | 2026.10 基线 | C++ 依赖 | MIT | 已安装，需升级基线 |
| Qt | **6.12 LTS** | UI/网络/并发 | LGPLv3（动态链接） | 官方安装器 |
| spdlog | 1.15+ | 日志 | MIT | vcpkg |
| fmt | 11+ | 格式化（spdlog 依赖） | MIT | vcpkg |
| toml++ | 3.4+ | 配置解析 | MIT | vcpkg |
| nlohmann/json | 3.12+ | manifest/报告 | MIT | vcpkg |
| DuckDB | 2.0 LTS | 分析查询 / Parquet 读写 | MIT | vcpkg（需 override） |
| SQLite | 3.46+ | 工作区状态 | Public Domain | vcpkg |
| GoogleTest | 1.17+ | 单元/集成测试 | BSD-3 | vcpkg |
| Google Benchmark | 1.9+ | 微基准 | Apache-2.0 | vcpkg |
| CTP SDK | 6.7.x（柜台提供为准） | 中国期货行情/交易 | 上期技术许可 | 手动放入 `third_party/ctp` |
| clang-format | 19+ | 格式化 | Apache-2.0 | VS 组件/独立安装 |
| clang-tidy | 19+ | 静态检查 | Apache-2.0 | VS 组件 |

不引入：Boost（除非某天 Asio 必需）、Arrow（v1 不需要）、protobuf、gRPC、Redis、Kafka、Python 解释器。

## 2. 语言标准：C++23

选 C++23 而不是 C++20 的理由：

- `std::expected` 是错误处理的核心，C++20 要靠 `tl::expected` 第三方库。
- `std::print`/`std::format` 改善日志与报告生成（MSVC 19.44、GCC 15 均可用）。
- `std::ranges`、`std::span`、`std::jthread`、`std::chrono` 时区库已成熟。
- 2026 年三家编译器对 C++23 核心特性覆盖已足够；本项目不用冷门特性。

约束：

- 不使用需要最新标准库的实验特性（如 `std::execution`、`std::generator` 视编译器支持而定）。
- 每个平台 CI 必须编译通过；某个特性只有 MSVC 支持时，用 `#if` 隔离或不用。
- 不写编译器扩展；`/permissive-`、`-pedantic-errors` 必须过。

## 3. UI：Qt 6.12 Widgets（不是 QML）

| 方案 | 优点 | 缺点 | 结论 |
|---|---|---|---|
| **Qt Widgets** | 密集表格/停靠窗口成熟；原生观感；调试简单；C++ 直接 | 动画弱；自绘图表要自己写 | **采用** |
| Qt Quick/QML | 动画与视觉效果强；声明式 | 密集数据表格性能一般；C++/QML 边界成本高；调试难 | 不用 |
| Dear ImGui | 开发极快；即时模式适合工具 | 文本/输入法/无障碍/多窗口支持弱；Docking 分支不稳定 | 不用 |
| Web 前端 + C++ 后端 | 生态丰富 | 进程/协议复杂度高；桌面体验差 | 不用 |

具体模块：`Qt6::Core`、`Qt6::Gui`、`Qt6::Widgets`、`Qt6::Network`、`Qt6::Svg`、`Qt6::Concurrent`（仅用于 worker 调度）、`Qt6::Test`（测试）。

**不用 Qt Charts、Qt Graphs、Qt Data Visualization**：这些模块是 GPLv3 或商业许可，不是 LGPL。图表自绘，见 [界面](../subsystems/ui.md#7-图表视觉规范)。

### 3.1 LGPLv3 合规清单

- 动态链接 Qt（`.dll`），不静态链接。
- 随安装包提供 Qt 的 LGPLv3 文本与版权声明（安装目录 `licenses/Qt-LGPLv3.txt`）。
- 允许用户替换 Qt DLL（不签名锁定、不混淆）；安装包同时提供替换说明。
- 修改 Qt 源码时必须公开修改（本项目不修改）。
- 不把 Qt 代码复制进本项目源文件。

> 若未来要闭源分发且不愿承担 LGPL 义务，购买 Qt 商业许可即可，代码无需改动。这是选 Qt 而非 GPL 图表库的关键原因。

## 4. 构建：CMake + Ninja + vcpkg manifest

### 4.1 为什么不是别的

| 方案 | 问题 |
|---|---|
| MSBuild `.vcxproj` 手写 | 跨平台差、依赖管理弱、CI 难 |
| Meson | C++ 生态支持不如 CMake，Qt 集成一般 |
| Conan 2 | 可用，但 Windows 上 Qt/CTP 的预编译包不如 vcpkg 稳；团队已装 vcpkg |
| Bazel | 学习成本与维护成本过高，单人不划算 |

### 4.2 依赖获取策略

- **Qt 用官方 Online Installer**，不用 vcpkg 构建 Qt（源码编译 1–3 小时，且与安装器版本冲突）。
- 其余 C++ 依赖用 **vcpkg manifest 模式**，`vcpkg.json` 固定 `builtin-baseline`，二进制缓存（`VCPKG_BINARY_SOURCES`）加速 CI。
- CTP SDK 无法包管理：放 `third_party/ctp/`，在 `CMakeLists.txt` 里用 `QFT_ENABLE_CTP` 开关控制；CI 默认关闭。
- DuckDB 用 vcpkg 固定版本；若基线未收录，在 `vcpkg.json` 用 `overrides` 固定。
  **不要用官方预编译 `duckdb.lib` 混搭**：它通常只有 Release（`/MD`），Debug 可执行文件（`/MDd`）
  跨 DLL 边界传递 `std::string` 会因 CRT/STL 布局不同而崩溃。Debug 与 Release 必须用
  同一构建配置的 DuckDB（vcpkg 会分别构建两套，见 ADR-0004）。

### 4.3 编译选项

```cmake
# 所有目标
/W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc        # MSVC
-Wall -Wextra -Wpedantic -Wconversion -Wshadow       # GCC/Clang
```

- Release：`/O2 /GL /LTCG`（MSVC），`-O3 -DNDEBUG`（GCC）。
- Debug：`/Od /RTC1`，`-O0 -g`。
- RelWithDebInfo：日常开发用，带符号且优化。
- 警告即错误：`QFT_WERROR=ON` 在 CI 打开，本地可关。
- 不开 `/fp:fast`：会破坏浮点一致性（指标计算需要可复现）。
- 不开 `-ffast-math`。

## 5. 存储：Parquet + DuckDB + SQLite

| 方案 | 写入 | 查询 | 运维 | 结论 |
|---|---|---|---|---|
| **Parquet 文件 + DuckDB** | 顺序追加，分区文件 | 列式扫描极快，SQL | 零运维 | **采用** |
| SQLite 单库 | 事务好 | 行式，百万行后聚合慢 | 零运维 | 只存工作区 |
| ClickHouse | 极快 | 极快 | 要服务、要磁盘规划 | 不用 |
| kdb+/q | 极快 | 极快 | 商业授权贵 | 不用 |
| InfluxDB/TimescaleDB | 一般 | 时间序列好 | 要服务 | 不用 |

结论：**原始行情是不可变文件，查询是无状态计算**。这带来三个好处：备份=复制目录；回测=读文件；换机器=拷硬盘。详见 [存储](../subsystems/storage.md)。

DuckDB 用法：

- 每个进程内**独立**打开内存库（`duckdb::DuckDB(nullptr)`），用 `read_parquet('.../*.parquet')` 建视图。
- 不用持久化 `.duckdb` 文件做主库，避免文件锁与版本迁移问题。
- 写入走独立连接：`Appender` 写入临时表 → `COPY ... TO 'part.parquet'` → 原子 rename。
- 复杂查询放 worker 线程，UI 线程只拿结果。

## 6. 网络与并发

| 需求 | 选择 | 理由 |
|---|---|---|
| WebSocket（Binance） | `QWebSocket`（Qt Network） | 已有依赖；TLS/代理/重连成熟；不引 Boost |
| HTTP（下载/健康检查） | `QNetworkAccessManager` | 同上 |
| CTP | 官方 C API + 自写 C++ 封装 | 无第三方封装，避免版本滞后 |
| 线程 | `std::jthread` + 自写无锁队列 | 标准库足够；不引 TBB |
| 定时器 | 引擎内最小堆（模拟时间）+ `QTimer`（UI） | 回测不能用真实定时器 |

Qt 对象只能在创建它的线程使用；行情适配器在自己的线程里创建 `QWebSocket` 并跑 `QEventLoop`。这是唯一允许"Qt 出现在非 UI 线程"的地方。

## 7. 日志、配置、凭据

- **日志**：spdlog，异步 sink，按天滚动，保留 7 天；格式 `时间 级别 [线程] [run_id] [order_id] 消息`；错误以上同时进通知中心。
- **配置**：TOML（toml++），分层 `config/qfterm.toml` → 用户覆盖 → 环境变量 → 命令行。启动时全量校验，错误定位到文件行号。
- **凭据**：Windows Credential Manager（`CredWrite`/`CredRead`，DPAPI 加密）；Linux 用 libsecret。配置只存"凭据键名"，不存密码。日志与崩溃转储必须过滤密码字段。

## 8. 测试与质量工具

| 工具 | 用途 | 门禁 |
|---|---|---|
| GoogleTest | 单测/集成 | PR 必须全绿 |
| Google Benchmark | 关键路径基准 | 回测/图表/队列性能回归 > 20% 报警 |
| clang-format | 格式 | CI `--dry-run --Werror` |
| clang-tidy | bugprone/performance/modernize | 新增代码零告警 |
| ASan + UBSan | 内存/未定义行为 | 每夜 + PR（Linux） |
| TSan | 数据竞争 | 每夜（队列/桥接测试） |
| libFuzzer | CSV/报文解析 | 每夜 10 分钟 |
| OpenCppCoverage / gcov | 覆盖率 | domain/engine ≥ 80% |

## 9. 开发环境搭建（本机）

已核实：VS 2022 17.14、CMake 4.1.1、vcpkg 2025-09、Qt 6.5.3、MinGW 15.2、无 Ninja。

```powershell
# 1) Ninja
winget install --id Ninja-build.Ninja -e

# 2) Qt 6.12 LTS：Qt Online Installer → msvc2022_64
#    勾选 Qt Base、Qt Network、Qt Svg、Qt Test（Qt Charts 不要勾）

# 3) vcpkg 升级到 2026.10 基线（或项目锁定版本）
git -C "D:\Visual Studio\vcpkg" pull
.\bootstrap-vcpkg.bat

# 4) 验证
cmake --version; ninja --version; cl 2>&1 | Select-Object -First 1
```

环境变量（用户级）：

```
QTDIR=D:\Qt\6.12.0\msvc2022_64
VCPKG_ROOT=D:\Visual Studio\vcpkg
```

Qt 6.5.3 仅用于"先跑起来"的过渡；6.12 的 API 差异很小，但 6.5 已过开源支持期，不应作为长期基线。

## 10. 依赖治理

- 新增一个直接依赖需要回答：能否用标准库/Qt 现有能力替代？维护是否活跃？许可是否兼容？二进制体积增加多少？
- 依赖数量硬上限 10 个（不含 Qt 模块与测试库）；每增加一个，删一个或写 ADR 说明。
- 每月执行一次 `vcpkg upgrade --dry-run`，每季度评估一次升级；升级后跑全量测试 + 黄金回测。
- 所有依赖的许可证写入 `docs/licenses.csv`，随安装包分发。

## 11. 构建时间预算

| 场景 | 目标 | 备注 |
|---|---|---|
| 全量 Release（16 核） | < 10 min | 不含 vcpkg 首次编译 |
| 增量（改 1 个 cpp） | < 30 s | Ninja + 预编译头（可选） |
| CI 冷缓存 | < 25 min | vcpkg 二进制缓存命中后 < 12 min |
| 测试全量 | < 3 min | 黄金回测占大头 |

如果全量超过 15 分钟：先查是否误把 Qt 头文件引入公共头（`Q_OBJECT` 传播），再考虑预编译头与 unity build（仅 Release）。

## 12. 备选与退出路径

| 如果 | 则 |
|---|---|
| Qt 许可/体积不可接受 | 换 wxWidgets 或 ImGui，engine/data 不受影响（UI 是独立模块） |
| DuckDB 在 vcpkg 构建太慢 | 改用官方预编译库，或退化为"只读 Parquet + 自写聚合" |
| CTP 接口不可用 | 换 openctp/其他柜台；只改 `qft_broker_ctp` |
| Windows 专属 API 过多 | 抽象 `platform/` 薄层，Linux 用等价实现 |
| 图表自绘成本超预期 | 先用 QPainter 简化版（折线+蜡烛），性能优化延后，不换 GPL 库 |

## 13. 许可与合规

| 组件 | 许可 | 分发义务 |
|---|---|---|
| Qt 6.12 | LGPLv3 | 动态链接、附许可文本、可替换 DLL |
| DuckDB | MIT | 保留版权声明 |
| spdlog/fmt/toml++/json | MIT | 保留版权声明 |
| SQLite | Public Domain | 无 |
| GoogleTest/Benchmark | BSD-3/Apache-2.0 | 仅测试，不分发 |
| CTP SDK | 上期技术许可 | 随柜台协议，不单独分发 |
| 本项目 | 私有 | — |

禁止引入：GPL/AGPL 代码（Qt Charts、QCustomPlot 的 GPL 模式、部分开源指标库）。引入前查 `SPDX` 标识，拿不准就不用。

---

> 返回 [文档索引](../README.md)
