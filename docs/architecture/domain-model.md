# 领域模型

> 状态：设计基线 v0.1 · 领域模型是整个系统的"宪法"：类型错了，后面全错。本文所有类型位于 `qft::domain`，只依赖标准库。

## 1. 建模原则

1. **钱和价格不用 `double`。** 浮点误差在记账、对账、风控里会累积成事故。统一用定点数。
2. **单位进类型。** `Price`、`Qty`、`Money` 是不同强类型，编译期禁止相加；`Price × Qty → Money` 只提供显式算子。
3. **值语义。** 领域对象可拷贝、可比较、可哈希；不藏指针、不做隐式单例。
4. **无效状态不可构造。** 构造函数校验，或提供返回 `Result<T>` 的工厂；不允许"半初始化"对象在系统里流动。
5. **时间只有一种表示。** UTC 纳秒时间戳；本地时间、交易日历只在边界转换。
6. **标识符用整数。** 热路径不比较字符串；合约在启动时 intern 成 `InstrumentId`。

## 2. 基础类型

```cpp
namespace qft {

// 时间：Unix epoch 起的 UTC 纳秒。范围 ±292 年，足够。
using Timestamp = std::chrono::sys_time<std::chrono::nanoseconds>;
inline constexpr Timestamp kEpoch{};

// 定点小数：值 = raw / 1e8，raw 为 int64。
// 范围约 ±922 亿（以"元"计），精度 1e-8。
class Decimal {
public:
  constexpr Decimal() = default;
  static constexpr Decimal from_raw(int64_t raw) noexcept;
  static Result<Decimal> parse(std::string_view s);   // "3245.50" / "-0.0001"
  [[nodiscard]] constexpr int64_t raw() const noexcept;
  [[nodiscard]] std::string to_string(int decimals = 2) const;
  // + - 比较；* / 只提供"乘整数"与"乘比率"，内部 __int128 检查溢出
private:
  int64_t raw_{0};
};

struct Price { Decimal v; };   // 价格
struct Money { Decimal v; };   // 金额（人民币元 / USDT）
struct Qty   { int64_t v; };   // 数量（股/手/张），整数

Money operator*(Price p, Qty q);          // 名义金额，溢出返回饱和并置错误标志
Money operator*(Money m, double ratio);   // 仅用于费用/滑点，内部定点化
}
```

### 2.1 为什么是 1e-8

- A 股最小价格单位 0.01，期货多数 1，加密货币常见 1e-8（如 BTC 0.00000001）。
- 1e-8 能覆盖全部目标市场，且 `int64` 上限 9.22e18 / 1e8 = 922 亿元，单账户足够。
- 若未来需要 1e-12（某些衍生品），换 `__int128` 或改 scale，属于破坏性变更，走大版本。

### 2.2 舍入规则

- 记账：**只在费用与结算时舍入到 0.01**，用"四舍五入到分"，且每笔独立舍入（与券商一致）。
- 中间计算：不舍入；比较用精确值。
- 展示：按合约 `price_decimals` 格式化，不改变存储值。
- 禁止：用 `double` 参与任何余额、保证金、手续费的累加。

### 2.3 时间与交易日

```cpp
struct TradingDay {
  std::chrono::year_month_day date;
  auto operator<=>(const TradingDay&) const = default;
};

// 夜盘归属：21:00 开始的夜盘属于"下一个交易日"。
// 例：周五 21:00 的夜盘属于下周一（遇节假日顺延）。
TradingDay trading_day_of(Timestamp ts, const TradingCalendar& cal, const Instrument& inst);
```

规则集中实现在 `TradingCalendar`，不在业务代码里写 `if (hour >= 21)`。

## 3. 标识符

```cpp
using InstrumentId = uint32_t;           // 0 = 无效
inline constexpr InstrumentId kInvalidInstrument = 0;

using OrderId = uint64_t;                // 本地单调递增，0 = 无效
using FillId  = uint64_t;                // 本地单调递增
using StrategyId = uint32_t;

// 客户端订单号：幂等键，策略内唯一，≤ 32 字符。
// 格式 "{strategy}-{yyyymmdd}-{seq}"，如 "ma-20261203-0001"。
// 注意：CTP 的 OrderRef 是数字，由适配器单独分配并维护映射（见 08）。
struct ClientOrderId {
  std::string bytes;
  [[nodiscard]] std::string_view view() const noexcept { return bytes; }
};
```

`InstrumentId` 由 `InstrumentRegistry` 在启动时分配：`symbol + exchange → id`，同时提供反向查询。ID 在**一次运行内**稳定，不跨进程持久化（持久化用 `symbol+exchange`）。

## 4. 合约与参考数据

```cpp
enum class Exchange : uint8_t { SHFE, DCE, CZCE, CFFEX, INE, GFEX, BINANCE, UNKNOWN };
enum class AssetClass : uint8_t { Future, Option, Equity, Crypto, Fx };
enum class Currency : uint8_t { CNY, USD, USDT, HKD };

struct Instrument {
  InstrumentId id{kInvalidInstrument};
  std::string symbol;            // "rb2601" / "BTCUSDT"
  std::string product;           // "rb" / "BTCUSDT"
  Exchange exchange{Exchange::UNKNOWN};
  AssetClass asset_class{AssetClass::Future};
  Currency currency{Currency::CNY};

  Decimal contract_multiplier;   // 合约乘数，如螺纹钢 10 吨/手
  Decimal tick_size;             // 最小变动价位
  int     price_decimals{2};     // 展示小数位
  int     lot_size{1};           // 最小下单量
  Decimal margin_rate;           // 保证金率（期货）
  Decimal fee_rate;              // 手续费率（按名义金额）
  Decimal fee_per_lot;           // 手续费（按手）
  Decimal min_fee;               // 最低手续费

  std::chrono::year_month_day listing_date{};
  std::chrono::year_month_day expiry_date{};
  bool is_continuous{false};     // 是否主力连续/指数
  TradingSessionId session_id{0};
};
```

参考数据三张表：`instruments`、`calendars`、`fee_schedules`。它们**随数据快照版本化**，回测时锁定，不允许"今天改了费率，历史回测结果变了"。

## 5. 行情类型

```cpp
struct Bar {
  InstrumentId instrument;
  Timestamp    open_time;
  Timestamp    close_time;
  Price open, high, low, close;
  Price settlement;        // 结算价（仅日线有效，其余为 0）
  Qty   volume;
  Money turnover;          // 成交额（无则为 0）
  Qty   open_interest;     // 持仓量（无则为 0）
  uint32_t bar_index{0};   // 快照内序号，便于定位
};

struct Tick {
  InstrumentId instrument;
  Timestamp    ts;             // 交易所时间
  Timestamp    recv_ts;        // 本地接收时间（仅统计）
  Price last;
  Qty   volume;                // 累计成交量（部分源为增量，见 05）
  Money turnover;
  Qty   open_interest;
  Price bid[5], ask[5];
  Qty   bid_qty[5], ask_qty[5];
  uint8_t depth{1};            // 有效档位 1/5
  uint64_t source_seq{0};      // 交易所序号，用于缺口检测
};
```

约定：

- `volume` 统一为**累计值**（CTP 如此）；增量源在适配器里转累计。
- 五档不足时，缺失档位价格为 0、数量为 0，`depth` 标明有效档数。
- 所有价格已按 `tick_size` 对齐；未对齐的 tick 在适配器丢弃并计数（交易所异常数据）。

## 6. 订单

```cpp
enum class Side : uint8_t { Buy, Sell };
enum class Offset : uint8_t { Open, Close, CloseToday, Auto };
enum class OrderType : uint8_t { Market, Limit, Stop, StopLimit };
enum class TimeInForce : uint8_t { Day, IOC, FOK, GTC };
enum class HedgeFlag : uint8_t { Speculation, Hedge, Arbitrage };

struct Order {
  OrderId       id{0};
  ClientOrderId client_id{};
  InstrumentId  instrument{kInvalidInstrument};
  StrategyId    strategy{0};

  Side      side{Side::Buy};
  Offset    offset{Offset::Auto};
  OrderType type{OrderType::Limit};
  TimeInForce tif{TimeInForce::Day};
  HedgeFlag hedge{HedgeFlag::Speculation};

  Qty     qty{0};
  Qty     filled{0};
  Price   price{};
  Price   stop_price{};
  Decimal avg_fill_price{};

  OrderStatus status{OrderStatus::Created};
  Timestamp   created_ts{};
  Timestamp   submitted_ts{};
  Timestamp   acked_ts{};
  Timestamp   last_update_ts{};
  std::string reject_reason;     // 仅 Rejected 时非空
};
```

### 6.1 订单状态机

```mermaid
stateDiagram-v2
  [*] --> Created
  Created --> PendingSubmit: submit()
  Created --> Rejected: 本地校验失败
  PendingSubmit --> Submitted: 写入 socket/柜台
  PendingSubmit --> Rejected: 发送失败
  Submitted --> Accepted: OnRtnOrder(未成交)
  Submitted --> Rejected: 柜台拒绝
  Submitted --> Unknown: 超时未收到回报
  Accepted --> PartiallyFilled: 部分成交
  Accepted --> PendingCancel: cancel()
  Accepted --> Expired: 收盘/过期
  PartiallyFilled --> PartiallyFilled: 继续成交
  PartiallyFilled --> Filled: 全部成交
  PartiallyFilled --> PendingCancel: cancel()
  PartiallyFilled --> Expired: 收盘/过期
  PendingCancel --> Canceled: 撤单成功
  PendingCancel --> PartiallyFilled: 撤单前又成交
  PendingCancel --> Filled: 撤单前全部成交
  PendingCancel --> Unknown: 撤单超时
  Unknown --> Accepted: 查询确认仍挂
  Unknown --> Filled: 查询确认已成交
  Unknown --> Canceled: 查询确认已撤
  Unknown --> Rejected: 查询确认被拒
  Filled --> [*]
  Canceled --> [*]
  Rejected --> [*]
  Expired --> [*]
```

迁移表（实现与测试都以这张表为准）：

| 当前 | 事件 | 下一状态 | 守卫 |
|---|---|---|---|
| Created | `submit` | PendingSubmit | 风控通过、数量>0、价格对齐 |
| Created | `local_reject` | Rejected | — |
| PendingSubmit | `sent` | Submitted | 编码成功 |
| PendingSubmit | `send_fail` | Rejected | — |
| Submitted | `ack` | Accepted | 回报数量=0 |
| Submitted | `ack_fill` | PartiallyFilled / Filled | 成交量>0 |
| Submitted | `reject` | Rejected | 柜台拒单 |
| Submitted | `timeout(3s)` | Unknown | 无任何回报 |
| Accepted | `fill` | PartiallyFilled / Filled | 累计成交量 ≤ 委托量 |
| Accepted/PartiallyFilled | `cancel` | PendingCancel | 可撤 |
| PendingCancel | `canceled` | Canceled | — |
| PendingCancel | `fill` | PartiallyFilled / Filled | 撤单前成交 |
| PendingCancel | `timeout(3s)` | Unknown | — |
| Unknown | `query` | Accepted/Filled/Canceled/Rejected | 以柜台为准 |

**不变量**：

- `0 ≤ filled ≤ qty`。
- `filled` 等于该订单全部 `Fill` 的数量之和（去重后）。
- 时间戳单调：`created ≤ submitted ≤ acked ≤ last_update`。
- `Filled` 与 `Canceled` 是终态，不可再迁移（迟到回报只更新统计，不改状态）。
- 进入 `Unknown` 必须触发告警，且该策略暂停发新单，直到查询解决。

### 6.2 成交

```cpp
struct Fill {
  FillId     id{0};
  OrderId    order_id{0};
  InstrumentId instrument{};
  Side  side{Side::Buy};
  Offset offset{Offset::Open};
  Price price{};
  Qty   qty{0};
  Money fee{};               // 含交易所+券商费用
  Timestamp ts{};
  std::string broker_trade_id;   // 柜台成交编号，用于去重
};
```

去重键：`broker_trade_id`（CTP 为 `TradeID`）；无此字段的源用 `(order_id, price, qty, ts)` 哈希兜底。

## 7. 持仓

```cpp
struct Position {
  InstrumentId instrument{};
  Side side{Side::Long};      // 多头/空头分开记
  Qty today{0};               // 今仓
  Qty yesterday{0};           // 昨仓
  Qty frozen{0};              // 挂单冻结（平仓单占用）
  Decimal avg_cost{};         // 开仓均价（不含费用）
  Decimal realized_pnl{};     // 已实现盈亏（已扣费用）
  Price   last_price{};       // 最新价，用于盯市

  [[nodiscard]] Qty total() const noexcept { return today + yesterday; }
  [[nodiscard]] Qty available() const noexcept { return total() - frozen; }
  [[nodiscard]] Money unrealized() const;   // (last - avg_cost) * total * multiplier
};
```

### 7.1 中国市场规则

| 市场 | 持仓模式 | 平仓规则 | 备注 |
|---|---|---|---|
| 上期所/能源中心 | 多空分开，今昨分开 | **必须**区分平今/平昨（`CloseToday`） | 平今手续费常不同 |
| 大商所/郑商所/中金所 | 多空分开，今昨合并 | 平仓不区分今昨 | 由柜台自动处理 |
| A 股 | 多头，T+1 | 当日买入不可卖 | `today` 为今买，`yesterday` 为可卖 |
| Binance 合约 | 双向持仓（Hedge）或单向 | 减少仓位即平仓 | 支持 `reduceOnly` |

实现方式：`Instrument` 带 `close_today_required` 标志（按交易所配置）；下单时 `Offset::Auto` 由引擎按规则展开为 `Close`/`CloseToday`；若可用持仓不足则拒单。

### 7.2 开平标志推导

```cpp
Offset resolve_offset(const Instrument& inst, const Position& pos, Side side, Qty qty);
// 规则：
// 1. 无持仓 → Open
// 2. 有持仓且 close_today_required：
//    - 优先平今（若 today >= qty），否则平昨
//    - 今昨都不足 → 拒单（不允许反手，除非显式 Open）
// 3. 有持仓且不要求区分：Close
// 4. 显式指定 Offset 时以指定为准，但仍校验可用量
```

反手（先平后开）必须由策略显式发两笔单，引擎不自动合成——避免"以为平仓实际开仓"的事故。

## 8. 账户与组合

```cpp
struct Account {
  Currency currency{Currency::CNY};
  Decimal balance{};        // 静态权益 = 上日结算 + 出入金 + 已实现盈亏 - 费用
  Decimal equity{};         // 动态权益 = balance + 浮盈
  Decimal margin{};         // 保证金占用
  Decimal frozen{};         // 冻结资金（挂单）
  Decimal available{};      // 可用 = equity - margin - frozen
  Decimal realized_pnl{};
  Decimal unrealized_pnl{};
  Decimal fees{};
};
```

会计恒等式（必须写测试）：

```
equity      = balance + unrealized_pnl
available   = equity - margin - frozen
balance(t)  = balance(t-1) + 入金 - 出金 + realized_pnl(t) - fees(t)
realized_pnl= Σ 平仓盈亏（按 avg_cost 计算）
unrealized  = Σ (last_price - avg_cost) × qty × multiplier × direction
```

约定：

- 期货用**逐日盯市**：每日结算把浮盈转为已实现，`balance` 更新，`avg_cost` 重置为结算价。回测按交易日执行结算。
- 股票用**成本价**：不每日结算，卖出时算已实现。
- 手续费在成交时立即扣减，计入 `fees`，同时减少 `balance`。
- 出入金只允许在非交易时段或回测开始前，记入 `cash_flow` 流水。

## 9. 策略与运行标识

```cpp
struct StrategyId { uint32_t value{0}; };

struct RunId {                 // 回测/模拟/实盘每次运行唯一
  std::array<uint8_t, 16> bytes{};   // UUIDv7，含时间前缀，可排序
};

struct RunManifest {           // 写入 runs/<run_id>/manifest.json
  std::string engine_version;
  std::string git_commit;
  std::string git_dirty;       // 有未提交改动时必须记录
  std::string data_snapshot;   // 数据快照哈希
  std::string config_hash;
  std::string strategy_name;
  std::string strategy_hash;   // 策略源码/二进制的 SHA-256
  std::string params_json;
  uint64_t    seed{0};
  Timestamp   started_at{};
};
```

`RunId` 同时作为日志关联 ID 和报告目录名，任何一笔成交都能反查到 manifest。

## 10. 错误码

| 码 | 名称 | 触发 | UI 行为 |
|---|---|---|---|
| 0 | Ok | — | — |
| 1001 | ConfigInvalid | 配置缺字段/类型错 | 定位文件行，阻止启动 |
| 1002 | DataMissing | 合约/日历/行情缺失 | 提示补数据，可继续只读 |
| 1003 | DataCorrupt | 校验和不符/Parquet 损坏 | 隔离文件，禁止用于回测 |
| 1004 | SchemaMismatch | 数据 schema 版本不兼容 | 提示迁移工具 |
| 2001 | FeedDisconnected | 连接断开 | 黄灯，自动重连 |
| 2002 | FeedGap | 序号/时间缺口 | 图表标灰，回测拒用 |
| 2003 | FeedStale | 超过 N 秒无数据 | 红灯，禁止新开仓 |
| 3001 | OrderRejected | 柜台/本地拒单 | 通知，记录原因 |
| 3002 | OrderUnknown | 回报超时 | 红灯，暂停策略，自动查询 |
| 3003 | RiskRejected | 风控拦截 | 提示具体限额 |
| 3004 | BrokerTimeout | 报单/撤单超时 | 红灯，转 Unknown |
| 4001 | StorageFull | 磁盘满 | 停止录制，告警 |
| 4002 | StorageIO | 读写失败 | 告警，重试 3 次后停 |
| 9001 | Internal | 不变量破坏 | 停止交易，保留现场 |

错误码只增不改；删除或改语义必须走大版本。

## 11. 序列化与版本

| 数据 | 格式 | 版本策略 |
|---|---|---|
| 行情/成交/权益 | Parquet | 只加可空列；不改列类型；不删列 |
| 配置 | TOML | 未知键报错（防拼写错误），保留 `_deprecated` 过渡 |
| manifest/报告 | JSON | `schema_version` 字段，读取端兼容 2 个旧版本 |
| 策略参数 | JSON | 同上 |
| 工作区 | SQLite | 迁移脚本 `V1__init.sql`，只前进 |

每个 Parquet 文件写入 `qft_schema_version` 到文件 metadata；读取时校验，不匹配给出明确迁移提示。

## 12. 必须测试的不变量

写成参数化测试，任何一条失败都阻断合并：

1. `Order.filled == Σ fills.qty`（含重复/乱序回报）。
2. 订单状态迁移只允许上表出现的边。
3. `Position.total() == Σ 买入成交 - Σ 卖出成交`（按 side）。
4. `available() >= 0`（除显式允许的透支场景）。
5. `equity == balance + unrealized`（误差为 0，定点数）。
6. `balance(t) - balance(t-1) == cash_flow + realized - fees`（逐日）。
7. 价格始终是 `tick_size` 的整数倍。
8. `Decimal` 加减乘除在边界值不溢出；溢出返回错误而非静默回绕。
9. 时间戳单调，`BacktestClock` 不回退。
10. 同一 `RunManifest` 重放，成交序列哈希一致。

## 13. 领域模型不做的事

- 不包含 IO、线程、Qt、数据库类型。
- 不包含"策略逻辑"（均线、信号）——那是策略模块的事。
- 不包含交易所协议字段（`OrderRef`、`FrontID` 等）——在适配器里映射。
- 不做通用反射/序列化宏——序列化代码手写，可读可控。

---

> 返回 [文档索引](../README.md)
