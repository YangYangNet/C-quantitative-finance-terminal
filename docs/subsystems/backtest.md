# 回测引擎

> 状态：设计基线 v0.1 · 回测引擎的第一职责是**不骗人**：宁可保守，不可乐观。

## 1. 目标与非目标

目标：

- 与实盘共用同一个 `Engine`、同一套 `Order`/`Position`/`Risk` 代码（见 [架构](../architecture/architecture.md)），只替换 `Clock`、`MarketDataPort`、`BrokerPort`。
- 结果确定：同样输入 + 同样快照 → 逐字节相同的 `trades.parquet` 与 `equity.parquet`。
- 保守：所有"不知道"的路径都按对策略不利的方向假设，并在报告里披露。

非目标：

- 不做纳秒级 HFT 仿真（不做订单簿重建、不做排队位置精确建模）。
- 不做期权定价/希腊字母（v1 不交易期权）。
- 不做多用户并发回测服务（单机单进程）。

## 2. 执行模型

```mermaid
sequenceDiagram
  participant F as HistoricalFeed
  participant C as BacktestClock
  participant E as Engine
  participant B as SimBroker
  participant S as Strategy
  F->>C: advance(ts)  // 按 ts 归并后的下一个事件时间
  C->>E: on_timer(ts)
  E->>S: on_bar(bar) / on_tick(tick)   // 已封口的数据
  S->>E: submit(OrderRequest)
  E->>B: send(order)                    // 进入"待撮合"
  Note over B: 订单在 ts 之后才可见成交
  B-->>E: Fill(ts', px, qty, fee)
  E->>S: on_fill(fill)
  E->>E: mark_to_market(ts)
```

关键约束：**策略在 `ts` 时刻看到的数据，最多到 `ts` 为止；订单在 `ts` 之后才可能成交。** 这是回测最重要的不变量，代码层面由 `SimBroker` 的撮合时间戳强制。

## 3. 时钟与时间推进

```cpp
class BacktestClock final : public Clock {
public:
  Timestamp now() const noexcept override { return now_; }
  void advance_to(Timestamp ts) { now_ = std::max(now_, ts); }
private:
  Timestamp now_{};
};
```

- 事件归并：Feed 产出的 bar/tick 已按 `(ts, seq)` 排序；引擎按时间戳推进，不做"批处理跳过"。
- 同一 `ts` 的多个事件：先处理行情，再处理定时器（如开盘/收盘），最后处理订单超时；顺序固定并写入文档。
- 日切：每个交易日收盘后执行 `end_of_day`：结算、盯市、生成权益点、检查隔夜保证金。
- 集合竞价：09:25–09:30 的行情不产生成交；09:30 第一笔按开盘价撮合。

## 4. 撮合器

### 4.1 接口

```cpp
// engine/ports/broker_port.hpp
class BrokerPort {
public:
  virtual Result<void> send(const Order&) = 0;
  virtual Result<void> cancel(OrderId) = 0;
  virtual void on_market(const Tick&) = 0;    // 由引擎在行情到达时调用
  virtual void on_bar_closed(const Bar&) = 0;
  virtual void on_timer(Timestamp) = 0;
};
```

`SimBroker` 与实盘适配器（`CtpBroker`/`BinanceBroker`）实现同一接口；`SimBroker` 内部持有 `MatchingModel`，便于单测替换。

### 4.2 订单类型（v1）

| 类型 | 语义 | 回测撮合 |
|---|---|---|
| `Market` | 立即成交 | 下一根 bar 开盘价 + 滑点；tick 模式下一笔 tick |
| `Limit` | 限价 | 下一根 bar 内价格触及即成交；成交价取"对策略不利"的一侧 |
| `Stop` | 止损/突破 | 触发价被触及后转为市价 |
| `StopLimit` | 止损限价 | 触发后转为限价 |
| `FAK` | 立即成交剩余撤销 | 只能吃到当前可成交量 |
| `FOK` | 全部成交否则撤销 | 可成交量不足则整单拒绝 |

A 股特有：`Market` 实际按"最优五档剩余量"成交，回测用开盘价 + 保守滑点近似；涨跌停板上的委托不成交。

### 4.3 Bar 模式的保守假设

只有 OHLCV 时，**不知道 bar 内部路径**。规则：

| 订单 | 成交判定 | 成交价 |
|---|---|---|
| 市价买 | 下一根 bar 必然成交 | `open × (1 + slippage)` |
| 市价卖 | 同上 | `open × (1 - slippage)` |
| 限价买 `P` | `low <= P` | `min(open, P)`（若 `open < P` 则以更优的开盘价成交） |
| 限价卖 `P` | `high >= P` | `max(open, P)` |
| 止损买 `P` | `high >= P` | `max(open, P) × (1+slippage)` |
| 止损卖 `P` | `low <= P` | `min(open, P) × (1-slippage)` |
| 涨跌停 | 一字板不成交 | 不成交 |
| 成交量上限 | `fill_qty <= participation × bar.volume` | 超出部分留到下根（或按 FAK 撤销） |

`participation` 默认 10%，可配置。**这是回测与实盘差异的最大来源**，报告必须显示"因成交量限制未成交的比例"。

### 4.4 Tick 模式

有 tick 时用更精确的规则：

- 市价单在下一个 tick 的对手价成交（买用 `ask[0]`，卖用 `bid[0]`），并检查该档数量。
- 限价单逐 tick 检查 `bid/ask` 是否穿越；部分成交按档位数量消耗。
- 不建模排队位置（不知道自己前面有多少单），因此限价单成交假设为"价格触及即成交"——**偏乐观**，报告披露。
- 可选择"悲观模式"：限价单必须价格穿越（严格小于/大于）才成交。

### 4.5 滑点模型

```cpp
class SlippageModel {
public:
  virtual Price apply(Side side, Price ref, Qty qty, const MarketContext&) const = 0;
};
```

| 模型 | 公式 | 适用 |
|---|---|---|
| `Fixed` | `ref ± ticks` | 手动设定，最直观 |
| `Proportional` | `ref × (1 ± bps)` | 股/币，默认 5 bps |
| `VolumeImpact` | `ref × (1 ± k × sqrt(qty / adv))` | 大单，`adv` 为日均量 |
| `SpreadBased` | 买 `ask`、卖 `bid` | tick 模式默认 |

默认：股票/期货 `Proportional(2 bps)`，加密 `Proportional(5 bps)`；tick 模式用 `SpreadBased` 叠加 `Proportional`。

### 4.6 手续费

```cpp
struct FeeSchedule {
  Decimal commission_rate;     // 按成交额
  Decimal min_commission;      // 最低佣金（股票 5 元）
  Decimal stamp_duty;          // 印花税，卖出单边
  Decimal transfer_fee;        // 过户费
  Decimal exchange_fee;        // 交易所手续费（期货按手/按额）
  Decimal per_contract;        // 期货每手固定费
  bool    commission_includes_tax;
};
```

- 股票：佣金万 2.5（双边，最低 5 元）+ 卖出印花税 0.05% + 过户费 0.001%。
- 期货：按手数或成交额，平今仓手续费可能更高（`close_today_rate`）。
- 加密：taker 0.04% / maker 0.02%（可配置），资金费率单独处理（§7）。
- 所有费率来自 `FeeSchedule` 配置，**不硬编码在撮合器里**。

## 5. 组合与会计

```cpp
class Portfolio {
public:
  void on_fill(const Fill&);
  void mark(const Instrument&, Price);
  void end_of_day(TradingDay);
  [[nodiscard]] const Account& account() const;
private:
  Money cash_{};
  std::unordered_map<InstrumentId, Position> positions_;
  Money realized_pnl_{};
  Money unrealized_pnl_{};
};
```

恒等式（每个事件后必须成立，Debug 下断言）：

```
equity = cash + Σ(position.qty × mark_price × multiplier)
cash   = initial_cash + Σ(卖出收入) - Σ(买入支出) - Σ(费用) + Σ(分红) - Σ(融资利息)
```

- 持仓成本用**加权平均**（不是 FIFO），与国内券商口径一致；加密货币可配置 FIFO。
- 已实现盈亏在平仓时结算；浮动盈亏按最新价（或结算价）计算。
- 期货：保证金占用 `qty × price × multiplier × margin_ratio`，可用资金 = 权益 − 保证金；不足则触发追保/强平。
- 股票 T+1：当日买入不可卖，`Position.available` 与 `Position.qty` 分开。
- 分红送股：按 `corporate_actions` 在除权日调整持仓与现金。

## 6. 保证金与强平

- 保证金率来自合约主数据，可覆盖。
- 每日收盘按**结算价**盯市（不是收盘价），盈亏计入当日。
- 强平规则：可用资金 < 0 时，次日开盘按市价平掉超出部分；若开盘一字板无法平仓，顺延并在报告标记"穿仓风险"。
- 加密永续：维持保证金率 + 强平价计算，资金费率每 8 小时结算一次（00:00/08:00/16:00 UTC），多头付空头或反之。

## 7. 资金费率（加密永续）

```
funding_payment = position_notional × funding_rate
```

- `funding_rate` 来自历史数据（Binance 提供 `fundingRate` 历史），缺失时填 0 并在报告标记。
- 结算时点：UTC 00:00/08:00/16:00；持仓跨越结算时点才收费。
- 计入现金，不改变持仓成本。

## 8. 防止未来函数（Lookahead）

这是回测最常见的错误来源。检查清单（代码评审必查）：

1. 策略只能通过 `on_bar`/`on_tick` 拿到数据，**不能直接访问数据湖**（编译期隔离：`StrategyContext` 不暴露 `DatasetReader`）。
2. Bar 的 `close_ts` 必须 ≤ 当前 `now`；引擎在投递前断言。
3. 指标计算使用**滚动窗口**，不能用全序列的 `mean()`/`std()`。
4. 复权因子、主力换月、成分股调整必须按"当时已知"的版本；`RunManifest` 记录参考数据快照。
5. 财务数据按**公告日**而非报告期对齐（v1 不接财务数据，但接口留位）。
6. 参数优化必须在样本外验证（§10）。
7. 随机数使用固定种子，种子写入 `run.json`。
8. 回测结束前不允许"偷看"最后一根 bar 的收盘价来下当根 bar 的单。

## 9. 确定性

- 价格、数量、金额全部定点整数，运算顺序固定 → 无浮点误差。
- 容器遍历顺序：`std::map`/有序 `vector`，不用 `unordered_map` 迭代顺序影响结果的地方。
- 多合约事件排序：`(ts, instrument_id, seq)`，明确全序。
- 线程调度不影响结果：引擎单线程，IO 线程只做投递。
- 验证方法：同一 `run.json` 跑两次，`trades.parquet` 的 SHA-256 必须相同（CI 中执行）。

## 10. 参数优化

- 网格搜索：参数笛卡尔积，多进程并行（一个进程一个组合，结果汇总）。
- 目标函数可配置：Sharpe、Calmar、净利、自定义。
- **必须**做样本外：`in_sample` / `out_of_sample` 时间切分；报告并列两组指标。
- 过拟合警告：参数邻域内指标剧烈变化、样本外指标 < 样本内的 50%、交易次数 < 30 时，报告打黄标。
- Walk-forward：滚动窗口训练/验证，输出每段参数与拼接后的净值曲线。
- 蒙特卡洛：对交易序列重排 1000 次，给出最大回撤分布，而不是单一数字。

## 11. 绩效指标

```cpp
struct Metrics {
  Money  initial_equity, final_equity, net_profit;
  double total_return, cagr;
  double volatility, sharpe, sortino, calmar;
  double max_drawdown, max_drawdown_duration_days;
  double win_rate, profit_factor, payoff_ratio;
  int    trade_count, win_count, loss_count;
  double avg_holding_days, turnover;
  double exposure;             // 平均仓位占比
  double alpha, beta;          // 对基准
};
```

口径：

- 收益率序列用**日频**权益（收盘后），年化因子：股票/期货 252，加密 365（可配置）。
- 夏普 = `(mean(r) - rf/252) / std(r) × sqrt(252)`，`rf` 默认 2%。
- 最大回撤用**日频**权益，不用 tick 权益（避免过度乐观的日内回撤掩盖隔夜风险）；另提供日内回撤作为参考。
- 胜率按**平仓交易**统计（一次开平算一笔）；期货逐笔对冲。
- 基准：沪深 300 / 中证 500 / BTC，可配置；alpha/beta 用日收益回归。
- 所有指标带样本量与置信区间（bootstrap），交易次数少时明确标注"统计不显著"。

## 12. 报告

每次回测输出：

- `metrics.json`：上述指标 + 数据快照 id + 参数。
- `equity.parquet`：`ts, equity, cash, position_value, drawdown, benchmark`。
- `trades.parquet`：`ts, symbol, side, qty, price, fee, pnl, holding_seconds, reason`。
- `orders.parquet`：订单全生命周期（含未成交/撤销）。
- HTML 报告（M3，FR-BT-06）：净值曲线、回撤、月度收益热力图、交易分布、参数表。

UI 直接读这些文件，不重新计算。

## 13. 验证策略

| 测试 | 方法 | 通过标准 |
|---|---|---|
| 已知答案 | 手工构造 10 根 bar + 1 笔交易，手算权益 | 完全一致 |
| 恒等式 | 每个事件后校验 `equity` 恒等式 | 无断言失败 |
| 无未来函数 | 策略故意读 `bar.close` 下当根单，引擎应拒绝 | 抛出/记录违规 |
| 确定性 | 同输入跑两次 | 哈希一致 |
| 与实盘一致性 | 模拟盘跑 1 周，与回测同区间对比 | 成交价差异 < 滑点假设，PnL 偏差可解释 |
| 极端行情 | 一字板、停牌、负价格（原油）、闪崩 | 不崩溃，结果保守 |
| 性能 | 10 合约 × 5 年 1m | < 30 秒（见 NFR-P-03） |

## 14. 回测/模拟/实盘统一表

| 维度 | 回测 | 模拟盘 | 实盘 |
|---|---|---|---|
| Clock | `BacktestClock` | 系统时钟 | 系统时钟 |
| Feed | 文件回放 | 实时行情 | 实时行情 |
| Broker | `SimBroker` | `SimBroker` + 实时行情 | `CtpBroker`/`BinanceBroker` |
| 撮合 | 本地模型 | 本地模型 | 交易所 |
| 风控 | 同一套 `RiskEngine` | 同一套 | 同一套 |
| 差异 | 滑点/成交量假设 | 真实行情、模拟成交 | 真实成交 |

模拟盘是"用真实行情验证撮合假设"的环节，**必须先跑通模拟盘再上实盘**（见 [路线图](../overview/roadmap.md)）。

## 15. M3 起步最小闭环（当前实现）

上文 §2–§14 是 M3 的完整设计目标；**当前已落地的是能跑通的最小闭环**，位于 `libs/engine`：

- `BacktestClock`：单调推进的 UTC ns 时钟，策略不得读系统时间。
- `Strategy` 接口 + `MaCrossStrategy`：每根 bar 收口后调用，输出目标仓位（空仓/满仓）。
- `ReplayFeed`（已在 `storage/`）：从 Parquet 按 ts 顺序吐出 `BarRow`，就是 Feed 端口的 M1 实现。
- `run_backtest<FeedT>`：模板函数，兼容 `bool next()` 与 `Result<bool> next()` 两种 Feed；
  整数手数、定点 1e-8 金额、单边手续费，输出 equity 曲线与成交列表。
- `compute_metrics` + `write_metrics_json` + `write_equity_html`：绩效指标与自包含 HTML 净值曲线。

### 15.1 撮合口径（重要：与 §2/§4 的完整目标不同）

**当前实现采用"信号同根收盘价成交、无滑点"**，见 ADR-016。
这与上文 §2 的核心不变量（"订单在 ts 之后才可能成交"）和 §4.3（"下一根 open ± 滑点"）
**不一致**，是有意为之的最小闭环简化，必须明确：

- 策略在 bar 收口时以 `bar.close` 得到信号，引擎**立即以同一根 close 撮合**；
- **不含滑点、不建模成交量、不满足 §2 的"ts 之后成交"约束**，因此存在轻微 look-ahead；
- 由此得到的收益（尤其合成数据上的满仓复利）**不可外推到真实交易**，只能验证流程闭环。

完整实现必须按 §2 引入 `SimBroker` + 事件队列、改用下一根 open + 滑点，并补 §8 的防未来函数断言。
在此之前，任何以本闭环数字做的策略评估都是无效的。

### 15.2 定点溢出与脏数据的终止语义

- 每根 bar 必定产生一个 equity 点并计入 `bars_processed`，因此
  `equity_curve.size() == bars_processed` **恒成立**。
- 定点金额是 `int64` + 1e-8 标度，上限约 922 亿元。一旦 `cash` 或 `equity` 达到
  `INT64_MAX/2`，回测**显式终止**（`break`，不再读后续 feed），并在结果中写入
  `ended_reason=ArithmeticSaturated`、`termination_bar`、`termination_ts`；
  CLI 打印"第 N 根因定点溢出终止"。**绝不静默 `continue`**——那会造成
  "输出像正常结束、实际只跑了一部分"的假象。
- `price<=0` 的脏数据 bar：计入 `invalid_bars`，不撮合，但用上一有效价盯市，
  照常产生 equity 点与计数，保证曲线连续。

### 15.3 绩效指标口径

`metrics.json` 字段与 §11 的 `Metrics` 对齐；本闭环先落地：
总收益、年化（CAGR，加密按 365 天）、最大回撤、胜率、盈亏比、换手、费用占比。其中：

- `max_drawdown`、`total_return`、`cagr`、`win_rate`、`turnover`、`fee_ratio` 均为
  **0..1 的分数**（如 `0.62` 表示 62%），不是百分数；年化在跨度不足 1 天或权益非正时为 0。
- 胜率/盈亏比按**平仓笔**统计；`profit_factor`/`payoff_ratio` 在无亏损笔时写 `null`。
- 换手 = 累计成交额 / 初始权益；费用占比 = 累计手续费 / 初始权益。
- 真实 BTC 一年 1m 数据的 `fee_ratio≈0.65`（手续费占初始资金约 65%）说明高频
  双均线在真实数据上被费用吞噬，是**合理结果**，不是 bug。

### 15.4 复现命令与实测

**真实数据（推荐，不饱和、可评估撮合结果）**：

```powershell
qft-cli backtest --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 200000 --fee 0.0005 `
  --out equity-btcusdt.csv --report metrics-btcusdt.json --html equity-btcusdt.html
```

实测：`bars=525600 trades=1323`，跑满一年 1m，
`final=75957.77 total_return=-0.62 max_drawdown=0.62 win_rate=0.21 fee_ratio=0.65`，
`ended_reason=end_of_feed`。equity CSV 525600 行、末行权益与 `final_equity` 一致，
`metrics.json` 与曲线完全对得上。同根 close 撮合在真实数据上未出现离谱收益。

**合成数据（仅流程验证，会饱和）**：

```powershell
qft-cli backtest --tf 1m --symbol BENCH1M --exchange BENCHX --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 1000000 --fee 0.0005 --out equity.csv --report metrics.json
```

实测：第 **429921** 根（`2021-10-26T13:20:00Z`）因定点溢出终止，
`bars=429921` 且 equity CSV 429921 行、`termination_bar=429921` 一致。
BENCH1M 是合成数据（33k–37k 大幅震荡），满仓复利约 4.6 万倍撞 `int64` 上限，
`total_return=46116` 只是数值游戏，**不可当作收益展示**。
若要在此数据上跑满 100 万根需降低 `--cash`，但整数手数=1 时太低会买不起，
故"跑满一年 1m"的可成交示例用真实数据 `--cash 200000`。

### 15.5 已知限制与后续

- 当前 `ReplayFeed` 全量入内存（1M 根约 72MB；5 年 1m 约 180 万根会到 130MB+）；
  M3 正式开发需加流式分页。
- `MaCrossStrategy::bars_` 无界增长（1M 根约 8MB），后续换定长 ring buffer。
- 完整 `SimBroker`（下一根 open + 滑点）、保证金、组合会计、主力连续、
  完整 HTML 报告（回撤/月度热力图）、确定性哈希见 §2–§14，尚未实现。

下一步（M3 第二步收尾后进入 M4 实时行情）：按 §2 引入 `SimBroker` 与事件队列，
补齐 §13 黄金测试与绩效归因。

---

> 返回 [文档索引](../README.md)
