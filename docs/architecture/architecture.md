# 总体架构

> 状态：设计基线 v0.1 · 本文是整个系统的骨架。任何模块边界、线程归属、依赖方向的改动都必须先改本文并补 ADR。

## 1. 架构风格

**六边形架构（Ports & Adapters）+ 事件驱动内核 + 单进程多线程。**

- 内核（domain + engine）不知道 Qt、不知道 DuckDB、不知道 CTP，只依赖标准库。
- 外部世界（行情、柜台、磁盘、界面）通过端口接入，适配器可替换。
- 回测与实盘是同一内核的两种驱动方式：换 `Clock`、`MarketDataPort`、`ExecutionPort` 三个实现。
- 单进程，不引入 IPC/RPC；模块间用 C++ 接口和值语义通信。

选这个风格不是为了"架构好看"，而是为了三件事：**回测可复现**（内核无系统时钟、无隐式并发）、**实盘可替换**（柜台换一家只改适配器）、**测试可行**（内核不依赖网络和 UI）。

```mermaid
flowchart TB
  subgraph UI["表示层 qft::ui"]
    Terminal[Qt 主窗口 / 面板 / 图表]
  end
  subgraph APP["装配层 apps/desktop（qft::app）"]
    Session[Session 会话与模式]
    Workspace[工作区/布局/自选]
    Commands[命令与快捷键]
    Bridge[UiBridge 快照桥]
  end
  subgraph CORE["内核 qft::engine"]
    Loop[事件循环]
    OMS[订单管理]
    Match[撮合/模拟券商]
    Portfolio[组合会计]
    Risk[事前/事后风控]
    StrategyHost[策略宿主]
    Ports[端口定义 Clock/Feed/Broker]
  end
  subgraph DOMAIN["领域 qft::domain"]
    Types[值类型/订单/持仓/Bar]
  end
  subgraph INFRA["适配器与基础库"]
    Data[qft::storage Parquet/DuckDB/SQLite]
    Feed[qft::feeds Binance/CTP/Replay]
    Broker[qft::brokers Paper/CTP/Binance]
    Base[qft::core 定点数/时间/日志/配置/凭据]
  end

  Terminal --> Session
  Session --> Commands
  Session --> Bridge
  Bridge -.快照.-> Terminal
  Session --> CORE
  Session --> Data
  Session --> Feed
  Session --> Broker
  CORE --> DOMAIN
  Feed -.实现.-> Ports
  Broker -.实现.-> Ports
  Data --> DOMAIN
  CORE -.依赖.-> Base
```

图中实线为运行时调用，虚线为"实现端口"或"依赖基础库"。

**依赖规则（唯一一条）：箭头只能指向 `domain`；`domain` 不依赖任何本项目模块。**

```
ui ──▶ app(装配) ──▶ engine ──▶ domain
                      │
                      ├──▶ storage ──▶ domain
                      ├──▶ feeds ──▶ domain（实现 engine 定义的端口）
                      └──▶ brokers ─▶ domain
core ◀── 所有模块（只被依赖，不反向依赖业务）
```

违反示例（CI 会拦）：

- `engine` 里 `#include <QDateTime>` —— 内核不能依赖 Qt。
- `domain` 里 `#include <duckdb.hpp>` —— 领域不能依赖存储。
- `ui` 里 `#include "feed/binance/websocket.hpp"` —— 界面不能直接碰适配器。

## 2. 模块清单

| 模块 | CMake 目标 | 职责 | 允许依赖 | 规模预估 |
|---|---|---|---|---|
| 核心 | `qft_core` | 定点数、时间、`Result`、日志、配置、路径、凭据 | 标准库, spdlog, toml++ | 2–3k 行 |
| 领域 | `qft_domain` | 值类型、单位、订单/成交/持仓/合约、错误码 | core | 3–4k 行 |
| 指标 | `qft_indicators` | 技术指标纯函数（SMA/EMA/MACD/RSI/ATR/BOLL） | core | 1k 行 |
| 工具 | `qft_util` | 字符串、GBK/UTF-8 编码、文件、哈希 | core | 1k 行 |
| 引擎 | `qft_engine` | 事件循环、订单状态机、撮合、组合会计、风控、策略宿主 | domain, indicators | 10–12k 行 |
| 行情适配 | `qft_feed_ctp` / `qft_feed_binance` / `qft_feed_replay` | 连接、解码、归一化、重连、录制 | domain, engine(端口), Qt Network/CTP SDK | 各 1–2k 行 |
| 券商适配 | `qft_broker_paper` / `qft_broker_ctp` / `qft_broker_binance` | 报单、撤单、回报、查询、对账数据源 | domain, engine(端口), CTP/Binance SDK | 各 1–2k 行 |
| 存储 | `qft_storage` | 导入、校验、Parquet 读写、DuckDB 查询、SQLite、快照 | domain, duckdb, sqlite3 | 5–6k 行 |
| 策略 | `qft_strategy` | `Strategy` 接口、注册表、内置示例策略 | domain, engine | 2k 行 |
| 界面 | `qft_ui` | 主窗口、面板、图表、模型/视图、主题 | engine(只读视图), Qt Widgets | 10–15k 行 |
| 终端 | `qfterm` (exe) | `main()`，装配 engine + ui + feed/broker | 以上全部 | < 300 行 |
| 命令行 | `qft_cli` (exe) | 导入、回测、报告、数据检查 | engine, storage | < 1k 行 |

> 规模是设计约束：任何单模块超过预估 1.5 倍，说明职责切错了，停下来拆。

## 3. 运行时拓扑与线程模型

```mermaid
flowchart LR
  subgraph T1["UI 线程（Qt 主线程）"]
    W[窗口/面板/图表]
    VM[ViewModel]
  end
  subgraph T2["引擎线程"]
    EL[Engine::run 事件循环]
    ST[策略回调]
  end
  subgraph T3["行情 IO 线程"]
    WS[WebSocket/CTP 回调]
    DEC[解码/归一化]
    REC[录制缓冲]
  end
  subgraph T4["交易 IO 线程"]
    CTP[CTP TraderApi 回调]
  end
  subgraph T5["存储线程"]
    WR[Parquet 写入/封口]
  end
  subgraph T6["工作线程池"]
    IMP[导入/回测/扫描]
  end

  WS --> DEC --> Q1[(feed 队列<br/>MPSC 64k)]
  Q1 --> EL
  REC --> WR
  EL --> Q2[(UI 快照<br/>30Hz 双缓冲)]
  Q2 --> VM --> W
  W --> Q3[(命令队列<br/>MPSC)]
  Q3 --> EL
  EL --> Q4[(报单队列<br/>SPSC 4k)]
  Q4 --> CTP
  CTP --> Q5[(回报队列<br/>MPSC 8k)]
  Q5 --> EL
  EL --> Q6[(写盘队列<br/>SPSC 64k)]
  Q6 --> WR
```

### 3.1 线程职责

| 线程 | 数量 | 拥有什么 | 禁止做什么 |
|---|---|---|---|
| UI | 1（Qt 强制） | 所有 `QWidget`、`QAbstractItemModel`、`QPixmap` | 阻塞 IO、等锁、直接调用引擎方法 |
| Engine | 1 | `Engine`、`OrderBook`、`Portfolio`、`RiskEngine`、策略实例 | 访问 Qt、读系统时钟、动态分配大量内存 |
| Feed IO | 每源 1 | socket/CTP 会话、解码缓冲 | 直接改引擎状态；只能投递事件 |
| Broker IO | 1 | CTP TraderApi、报单编码 | 直接改组合；只能投递回报 |
| Storage | 1 | Parquet writer、封口定时器 | 阻塞引擎；队列满时丢弃并计数 |
| Worker pool | 2–4 | 导入、回测、参数扫描 | 触碰 UI；结果通过回调回主线程 |

**对象归属规则（thread confinement）**：每个可变对象在任意时刻只属于一个线程，所有权在构造时确定并写进类注释。跨线程只传**值**或**不可变共享**数据（`shared_ptr<const T>`）。不共享可变状态，就不需要锁。

### 3.2 队列与背压

| 队列 | 类型 | 容量 | 满时策略 | 理由 |
|---|---|---|---|---|
| feed → engine | MPSC，有界 | 65536 | 阻塞 5 ms 后丢弃并 `gap_count++`，标记缺口 | 行情可丢不可堵死 socket；缺口必须可见 |
| engine → UI | 双缓冲快照 | 2 帧 | 覆盖旧帧 | UI 只要最新状态，不排队 |
| UI 命令 → engine | MPSC，有界 | 4096 | 拒绝并提示"引擎繁忙" | 命令不能无声丢失 |
| engine → broker | SPSC，有界 | 4096 | 阻塞（带超时），超时转错误回报 | 报单不能丢 |
| broker → engine | MPSC，有界 | 8192 | 阻塞 | 回报不能丢 |
| engine → storage | SPSC，有界 | 65536 | 丢弃并计数（tick 已有磁盘录制兜底） | 统计写入不关键 |

队列实现：`SpscQueue<T>`（缓存行对齐、无锁、`acquire/release`）与 `MpscQueue<T>`（带自旋 + 条件变量退避）。不使用无界队列，不允许 `std::queue + mutex` 出现在热路径。

### 3.3 UI 快照协议

引擎每 33 ms（30 Hz）把"自上次以来变化的"状态打包成不可变快照：

```cpp
struct UiSnapshot {
  uint64_t version;                 // 单调递增
  Timestamp engine_time;
  std::vector<QuoteRow> quotes;     // 仅变化的合约
  std::vector<OrderRow> orders;     // 仅变化的订单
  std::vector<PositionRow> positions;
  AccountRow account;
  EngineStats stats;                // 队列深度、延迟、丢弃计数
};
```

`UiBridge` 持有两个槽位，引擎写后台槽、原子交换指针，UI 定时器取前台槽。UI 永远不持有引擎对象的指针，也不调用引擎的查询方法——**单向数据流**。

## 4. 事件模型

引擎的一切输入都是事件，按 `(event_time, priority, seq)` 排序，保证确定性。

```cpp
// domain/event.hpp
namespace qft {

enum class EventKind : uint8_t { Tick, Bar, Timer, OrderUpdate, Fill, Command, Shutdown };

struct EventHeader {
  EventKind kind;
  Timestamp ts;        // 事件时间（交易所时间或模拟时间），UTC 纳秒
  Timestamp recv_ts;   // 本地接收时间，仅用于统计，不参与排序
  uint32_t instrument; // InstrumentId，0 表示非合约事件
  uint64_t seq;        // 同一时间戳内的稳定顺序
};

using EventPayload = std::variant<Tick, Bar, TimerEvent, OrderUpdate, Fill, Command>;

struct Event {
  EventHeader header;
  EventPayload payload;
};

} // namespace qft
```

排序键：`ts` 升序 → `priority`（成交回报 > 行情 > 定时器 > 命令）→ `seq`。`seq` 由事件源在**单线程内**分配，跨源合并时由引擎在入队时补一个全局序号；多源同一纳秒的先后不影响结果，因为同一合约的行情来自单一源。

### 4.1 事件循环

```cpp
void Engine::run() {
  while (!stop_requested_) {
    if (auto ev = queue_.pop()) {
      clock_->set(ev->header.ts);        // 模拟时钟跟随事件推进
      dispatch(*ev);
    } else if (mode_ == Mode::Backtest) {
      break;                              // 回测：队列空即结束
    } else {
      queue_.wait_for(1ms);               // 实盘：等待或处理定时器
    }
    if (++iteration_ % 64 == 0) pump_timers();
  }
}
```

关键点：

- **回测没有"真实时间"**：`BacktestClock` 只随事件前进；策略里 `now()` 必须来自上下文，不允许 `system_clock`。
- **实盘不轮询行情**：行情由 IO 线程投递事件，引擎只等队列。
- **定时器**由引擎维护最小堆，回测中按模拟时间触发（例如每日收盘、每分钟）。

### 4.2 时钟

```cpp
class Clock {
public:
  virtual ~Clock() = default;
  [[nodiscard]] virtual Timestamp now() const noexcept = 0;
};

class LiveClock final : public Clock { /* steady_clock 起点 + 系统时间对齐 */ };
class BacktestClock final : public Clock {
public:
  void set(Timestamp t) noexcept { now_ = std::max(now_, t); }
  [[nodiscard]] Timestamp now() const noexcept override { return now_; }
private:
  Timestamp now_{};
};
```

`BacktestClock` 只前进不后退（`max`），防止乱序事件把时间拉回过去。确定性测试用固定起点 `2000-01-01T00:00:00Z`。

## 5. 回测与实盘的统一

| 关注点 | 回测 | 模拟盘 | 实盘 |
|---|---|---|---|
| `Clock` | `BacktestClock` | `LiveClock` | `LiveClock` |
| 行情源 | `ReplayFeed`（Parquet） | `BinanceFeed`/`CtpFeed` | 同左 |
| 执行 | `SimBroker`（Bar/Tick 撮合） | `SimBroker`（实时 tick 撮合） | `CtpBroker` |
| 风控 | 同一 `RiskEngine`（可放宽） | 同一 | 同一（最严） |
| 策略 | 同一二进制接口 | 同一 | 同一 |
| 组合会计 | 同一 `Portfolio` | 同一 | 同一 |
| UI | 回测进度条 + 报告 | 实时面板 | 实时面板 |

**唯一允许的分支**：`Engine::mode_` 控制"队列空时退出"与"是否允许真实报单"。其它任何 `if (backtest)` 都是设计错误，评审必拒。

## 6. 启动与关闭

### 6.1 启动顺序

1. 解析命令行与 `config/qfterm.toml`，定位数据目录（失败即退出，错误可读）。
2. 初始化日志（文件 + 控制台）、安装崩溃处理器、写 `session_start`。
3. 获取单实例锁（`workspace.lock`），第二个实例提示并退出。
4. 打开 SQLite 工作区，执行 schema 迁移（版本号单调）。
5. 加载参考数据：合约、日历、费率；校验版本与完整性。
6. 装配：构造 `Engine`、`RiskEngine`、选定的 `Feed`/`Broker`（按配置）。
7. 启动存储线程与 IO 线程，引擎进入 `Ready`。
8. 显示主窗口；用户点"启动"或配置自动启动后，引擎进入 `Running`。
9. 写 `session_ready`，状态栏变绿。

启动失败必须**回滚已初始化的部分**（RAII + 逆序析构），不允许半启动状态。

### 6.2 关闭顺序

1. 用户确认（实盘有持仓时提示）。
2. 停止接收新命令；策略 `on_stop()`。
3. 撤销全部挂单（可配置），等待回报最多 3 s。
4. 停止引擎循环，封口存储分片，写 `session_end`。
5. 断开行情/柜台，停止 IO 线程。
6. 保存工作区，释放锁，退出。

强杀（任务管理器）时要能恢复：所有落盘都是"临时文件 + 原子 rename"，启动时扫描 `.tmp` 并丢弃。

## 7. 错误处理

统一用 `Result<T>`（C++23 `std::expected`）：

```cpp
enum class ErrorCode : uint16_t {
  Ok = 0,
  ConfigInvalid, DataMissing, DataCorrupt, SchemaMismatch,
  FeedDisconnected, FeedGap, FeedStale,
  OrderRejected, OrderUnknown, RiskRejected, BrokerTimeout,
  StorageFull, StorageIO, Internal,
};

struct Error {
  ErrorCode code;
  std::string_view context;   // 静态字符串或拥有所有权的 message
  std::string message;
};

template <class T> using Result = std::expected<T, Error>;
```

规则：

- `domain`/`engine` **不抛异常**；构造函数失败用工厂函数返回 `Result`。
- 异常只允许出现在启动装配、第三方库边界；在边界处捕获并转 `Error`。
- 错误必须携带**可操作的上下文**：哪个文件、哪一行、哪个订单、哪个合约。
- 引擎遇到 `Internal` 不变量破坏：记录、停止接收新单、进入 `Halted`，不静默继续。
- 所有错误码在 [领域模型](domain-model.md#10-错误码) 有唯一解释与 UI 文案。

## 8. 目录结构

顶层只按"部署单元 vs 库"分一次，库内部再按模块分（完整树与规则见 [工程规范](../engineering/engineering.md#1-仓库结构)）：

```
qfterm/
├─ libs/{core,domain,indicators,util}/    # 基础库 → qft_core / qft_domain / ...
├─ engine/{ports,core,execution,risk,backtest}/
├─ feeds/{ctp,binance,replay}/            # 行情适配器 → qft_feed_*
├─ brokers/{paper,ctp,binance}/           # 券商适配器 → qft_broker_*
├─ storage/                               # Parquet/DuckDB/SQLite → qft_storage
├─ strategy/  strategies/  sdk/include/   # 策略接口 / 示例策略 / 作者 SDK
├─ apps/{desktop,cli}/                    # qfterm / qft_cli
├─ tests/{unit,integration,golden,bench}/
└─ docs/
```

**公共头文件与私有实现分离**：`<lib>/include/qft/<module>/` 只放跨模块可见的类型与接口；`src/` 放实现和内部头。`apps/desktop/ui/` 无公共头，保证没有别的模块能依赖 UI。

## 9. CMake 目标图

```mermaid
flowchart BT
  core[qft_core]
  domain[qft_domain] --> core
  ind[qft_indicators] --> core
  util[qft_util] --> core
  engine[qft_engine] --> domain
  engine --> ind
  storage[qft_storage] --> domain
  strat[qft_strategy] --> engine
  feed_c[qft_feed_ctp] --> engine
  feed_b[qft_feed_binance] --> engine
  feed_r[qft_feed_replay] --> storage
  broker_p[qft_broker_paper] --> engine
  broker_c[qft_broker_ctp] --> engine
  broker_b[qft_broker_binance] --> engine
  ui[qft_ui] --> engine
  ui --> storage
  ui --> strat
  terminal[qfterm] --> ui
  terminal --> feed_c
  terminal --> feed_b
  terminal --> broker_c
  terminal --> broker_p
  terminal --> storage
  terminal --> strat
  cli[qft_cli] --> engine
  cli --> storage
```

每个库：`target_include_directories(... PUBLIC $<BUILD_INTERFACE:include>)`，`target_compile_features(... PUBLIC cxx_std_23)`，别名 `qft::core` 等。UI 不被任何库链接；适配器只被 exe 装配，避免"界面/网络逻辑泄漏"。

## 10. 数据流

### 10.1 回测

```mermaid
sequenceDiagram
  participant CLI
  participant Data as qft::storage
  participant Engine
  participant Strategy
  participant Matcher
  participant Portfolio

  CLI->>Data: open_snapshot(snapshot_id)
  CLI->>Engine: configure(strategy, params, costs)
  Engine->>Data: load_bars(instrument, range)
  Data-->>Engine: Bar 流（惰性分块）
  loop 每个事件
    Engine->>Engine: 推进 BacktestClock
    Engine->>Strategy: on_bar(bar)
    Strategy->>Engine: buy/sell/close
    Engine->>Engine: 风控检查
    Engine->>Matcher: 提交订单
    Matcher-->>Engine: Fill（按模型规则）
    Engine->>Strategy: on_fill(fill)
    Engine->>Portfolio: 记账/盯市
  end
  Engine->>CLI: RunResult(trades, equity, metrics)
  CLI->>CLI: 写 report.html + manifest.json
```

### 10.2 实盘下单

```mermaid
sequenceDiagram
  participant UI
  participant App as qft::app（apps/desktop）
  participant Engine
  participant Risk as RiskEngine
  participant Broker as CtpBroker
  participant Exchange

  UI->>App: SubmitOrder(intent)
  App->>App: 生成 client_order_id
  App->>Engine: Command::Submit
  Engine->>Risk: pre_check(Command)
  alt 拒绝
    Risk-->>Engine: RiskRejected(原因)
    Engine-->>UI: 拒单事件（下一个快照）
  else 通过
    Engine->>Engine: 冻结资金/持仓
    Engine->>Broker: OrderRequest
    Broker->>Exchange: CTP ReqOrderInsert
    Exchange-->>Broker: OnRtnOrder / OnRtnTrade
    Broker-->>Engine: OrderUpdate / Fill
    Engine->>Engine: 状态机 + 组合更新
    Engine-->>UI: 下一个快照
  end
```

## 11. 扩展点

只保留四个扩展点（策略为编译期静态注册），其它一律不做插件化：

| 扩展点 | 机制 | 稳定性要求 |
|---|---|---|
| 策略 | `QFT_REGISTER_STRATEGY` 静态注册，v1 编译进主程序；DLL 热加载（C ABI）列为 M7 可选 | 源码兼容，接口语义不破坏 |
| 行情源 | 实现 `MarketDataPort`，编译期注册 | 内部接口 |
| 券商 | 实现 `ExecutionPort`，编译期注册 | 内部接口 |
| 指标 | 纯函数 + 注册表 | 内部接口 |

## 12. 明确不做的架构

- **不做 DI 容器**：装配在 `apps/desktop/main.cpp` 的 `bootstrap()` 一个函数里，显式构造，读得懂。
- **不做微服务/消息队列**：单进程，事件队列足够。
- **不做通用序列化框架**：配置用 TOML/JSON，数据用 Parquet，没有 protobuf/flatbuffers。
- **不做数据库 ORM**：DuckDB 用 SQL，SQLite 用薄封装。
- **不做跨平台抽象层**：Windows 优先，路径/凭据用 `std::filesystem` + 小段 `#ifdef`。
- **不做异步 Future 链**：回调用队列，协程只在适配器内部（如果确实简化）。

## 13. 架构守护（CI 检查）

1. **依赖检查**：`tools/check_deps.py` 解析 `#include`，比对允许矩阵；违反即失败。
2. **禁用符号检查**：`engine`/`domain` 中 grep `Q[A-Z]`、`std::filesystem::current_path`、`system_clock::now`、`rand()`。
3. **头文件自包含**：每个公共头单独编译（`tests/header_compile`）。
4. **分层链接检查**：`qft_domain` 不链接任何第三方库（`target_link_libraries` 只允许 `qft::warnings`）。
5. **删除线检查**：`git grep TODO(` 必须关联 issue 编号。

## 14. 关键权衡记录

| 权衡 | 选择 | 代价 | 详见 |
|---|---|---|---|
| 单进程 vs 多进程 | 单进程 | 一个模块崩溃全挂；靠测试与异常隔离缓解 | §3 |
| 无锁队列 vs 互斥锁 | 热路径无锁 | 实现复杂，需要 TSan 测试 | ADR-008 |
| 事件驱动 vs 向量化回测 | 事件驱动 | 比向量化慢 5–20 倍；换取真实性与同构 | ADR-013 |
| 自绘图表 vs Qt Charts | 自绘 | 多写 2–3k 行；规避 GPL 且性能可控 | ADR-010 |
| Parquet+DuckDB vs 关系库 | Parquet+DuckDB | 写入不如数据库灵活；分析快、文件可移植 | ADR-005 |

---

> 返回 [文档索引](../README.md)
