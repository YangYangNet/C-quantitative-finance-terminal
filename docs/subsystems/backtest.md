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
9. **代码断言（M3 已落地）**：`SimBroker` 在 `Fill` 上同时记录 `signal_ts` 与 `fill_ts`，
   `fill_is_causal()` 要求 `fill_ts > signal_ts`；Debug 用 `assert` 拦截，Release
   仍写入 `lookahead_violations` 并显式终止。单测 `FillsAtNextBarOpenWithSlippageAndNeverAtSignalBar`
   与 525600 根真实数据验收均要求违规数为 0。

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
- M3 CLI 已落地：`qft-cli optimize --fast 3-20 --slow 20-60 --walk` 做网格搜索；
  目标函数为 `total_return - max_drawdown`，`--walk` 默认 2 折扩展窗口，
  输出每折训练参数与样本外收益/回撤/成交数/费用占比表（可 `--out <csv>`）。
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
- `trades.parquet`（M3 CLI 先落地 CSV）：`signal_bar, signal_ts, fill_bar, fill_ts, side, qty, price, fee, pnl, entry_price, slippage`。
- `orders.parquet`：订单全生命周期（含未成交/撤销）。
- HTML 报告（M3，FR-BT-06）：净值曲线、回撤、月度收益表（UTC 自然月）、交易分布、参数表；
  热力图与交易分布图仍未实现。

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

## 15. M3 收尾实现（SimBroker + 事件队列）

上文 §2–§14 是 M3 的完整设计目标；`libs/engine` 当前已按 ADR-017 消除 look-ahead：
不再是"同根 close 成交"，而是严格的"信号在 bar 收口产生、下一根 open ± 滑点成交"。

- `BacktestClock`：单调推进的 UTC ns 时钟，策略不得读系统时间。
- `Strategy` 接口 + `MaCrossStrategy`：每根 bar 收口后调用，只输出目标仓位（空仓/满仓）。
- `ReplayFeed`（已在 `storage/`）：从 Parquet 按 ts 顺序吐出 `BarRow`，即 Feed 端口的 M1 实现。
- `SimBroker`：保存 pending 信号（含 `signal_ts/signal_bar`），在下一根 bar 的 `open`
  按整数基点滑点撮合；买 `open×(1+bps/10000)`，卖 `open×(1-bps/10000)`。
- `run_backtest<FeedT>` / `run_backtest_summary<FeedT>`：前者输出 equity 曲线与成交列表，
  后者供参数扫描且不分配 equity 数组。二者都兼容 `bool next()` 与 `Result<bool> next()`。
- `compute_metrics` + `write_metrics_json` + `write_trades_csv` + `write_equity_html`：
  绩效指标、交易明细与自包含 HTML 净值曲线（叠加 buy & hold 基准）。
- `compute_monthly_returns`：按 UTC 自然月汇总权益；首月期初取初始资金，
  后续月份期初取上月月末，保证逐月衔接不重不漏。HTML 报告以表格呈现（涨红跌绿）。

### 15.1 执行模型（与 §2/§4.3 对齐）

每根 bar 严格按三步处理：

1. 若上一根收口的信号仍在队列，且本根 `open > 0`，在 `bar.open` 施加滑点后成交；
   成交记录同时带 `signal_ts` 与 `fill_ts`。买入数量按**小数手**算：
   `quantity = floor(cash*(1-reserve) / (price*(1+fee)) / step) * step`，
   `quantity`/`position` 均为 1e-8 定点；`--step` 默认 0.0001、`--reserve` 默认 0.01。
2. 用 `bar.close` 调用 `strategy.on_bar`，产生的新信号**只入队，不当根成交**。
3. 用 `bar.close` 盯市，产生 equity 点并计数；`equity_curve.size() == bars_processed` 恒成立。

§8 的防未来函数断言已落地：`fill_is_causal()` 要求 `fill_ts > signal_ts`。违规时
引擎拒收该 fill、以独立原因 `EndReason::LookaheadViolation` **显式终止**（与算术溢出
分开），记录 `lookahead_violations` 与 `termination_bar/ts`，CLI 退出码 1；
`metrics.json` 写 `"ended_reason": "lookahead_violation"`。不使用 `assert` 中止进程，
保证 Debug/Release 行为一致且单测可覆盖。
ADR-016（同根 close）已标记 **Superseded by ADR-017**；不要再按旧口径写回测。

### 15.2 终止原因、挂单有效期与资金下限

终止原因 `EndReason` 有四类，互不复用：

- `EndOfFeed`：正常跑完。
- `ArithmeticSaturated`：定点金额 `int64` + 1e-8 标度（上限约 922 亿元）越界。
  `cash`/`equity` 达到 `INT64_MAX/2` 即**显式终止**（`break`），写入
  `termination_bar/ts`，CLI 打印"第 N 根因定点溢出终止"。**绝不静默 `continue`**。
- `LookaheadViolation`：成交 `ts <= 信号 ts`（未来函数），结果无效，
  `metrics.json` 写 `cagr: null` + `cagr_note`，与溢出分开报告。
- `InsufficientCash`：现金低于 `--min-notional`（默认 10 元），或按当前价格
  可买数量不足一个 `--step`。继续跑只会每根 bar 重复"提交→撤销"，因此**显式终止**
  并写入 `termination_bar/ts`、`cagr: null`。旧版整数手 sizing 因此产生了
  `expired_orders≈498076` 的无效订单、且从 4 月起静默停摆 8 个月。

`open/close<=0` 的 bar 计入 `invalid_bars`，不撮合、不调用策略，用上一有效价盯市，
照常产生 equity 点（`equity_curve.size() == bars_processed` 恒成立）。
所有终止都在本根 equity 点记录之后发生，因此 `termination_bar == bars_processed`。

**挂单有效期（GTC-1）**：`BacktestConfig::max_pending_bars` 默认 1，即信号在 bar 收口
入队后，只在**下一根 open** 尝试撮合一次。若 `fill_on_open` 返回 `nullopt`，
挂单立即撤销并计入 `expired_orders`，按原因拆分到
`expired_insufficient_cash` / `expired_invalid_price` / `expired_already_held`，
CLI 打印分类明细；`metrics.json` 也含这三个字段。
设 `max_pending_bars=0` 可回到"持续有效直到目标变化"的旧语义（不推荐）。

提前终止时，`metrics.json` 的 `cagr` 写 `null` 并附 `cagr_note`，
不再用 `finite()` 静默写成 `0` 冒充年化收益。

**金额乘比率**：`Money × double` / `Decimal::mul_ratio` 用 128 位中间量算
`raw × ratio` 后四舍五入再判饱和。旧实现先 `saturated_mul(raw, ratio×1e8)` 再除
`1e8`，由于 raw 已带 1e-8 标度被放大 1e16 倍，任何 > 922 元的金额乘比率都会
错成 `922.33720369`（滑点/手续费全部失真）。现已修复并有大数回归测试。
`mul_fixed8(a_raw,b_raw)` 把同一套 128 位中间量用于 `价格 × 小数数量 = 名义金额`。

### 15.3 绩效指标口径

`metrics.json` 字段与 §11 的 `Metrics` 对齐；本闭环先落地：
总收益、年化（CAGR，加密按 365 天）、最大回撤、胜率、盈亏比、换手、费用占比。其中：

- 所有比率均为**小数形式**（`0.05 = 5%`），**可以大于 1**
  （例如 `total_return=27.87` 表示 2787%）；不是 0..1 的分数，更不是百分数。
- `max_drawdown`、`win_rate` 仍在 0..1；年化在跨度不足 1 天、权益非正或提前终止时不可用。
- 胜率/盈亏比按**平仓笔**统计；CLI 的 `closed_trades` 也是平仓笔数，
  `trades.csv` 行数约为其两倍（含开仓与平仓）。
- `profit_factor`/`payoff_ratio` 在无亏损笔时写 `null`；`cagr` 提前终止时写 `null`。
- 换手 = 累计成交额 / 初始权益；费用占比 = 累计手续费 / 初始权益。
- 真实 BTC 1m 数据在 `--fee 0.0005 --slippage 2` 下 `fee_ratio≈0.696`、
  `total_return≈-0.999947`，6 月因资金低于下限终止；0 滑点基线 `-0.999939`，
  8 月终止。两者都接近亏光，主导因素是万五双边费率下的高频换手，不是滑点。
  **不要再用旧版"整数手 4 月停摆"的 -0.62 与 2bps 做同量级比较**——那是 sizing
  假象。`--fee 0 --slippage 0` 跑到年底为 `-0.37729`，可用于对比纯策略损失。
  （历史上 `mul_ratio` 大数溢出曾虚假亏到 -99.5%，该 bug 已修复并有回归测试。）

### 15.4 复现命令与实测

**真实数据（含真实成本；策略会因费用亏到下限而提前终止）**：

```powershell
qft-cli backtest --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 200000 --fee 0.0005 --slippage 2 `
  --out equity-btcusdt.csv --trades trades-btcusdt.csv `
  --report metrics-btcusdt.json --html equity-btcusdt.html
```

实测：`bars=228045 closed_trades=7265`（trades CSV 14530 行，含双边）、
`final=10.65 total_return=-0.999947 max_drawdown=0.999947 win_rate=0.15031`、
`fee_ratio=0.6959`、`ended_reason=insufficient_cash`、终止于
`2025-06-08T08:44:00Z`、`lookahead_violations=0`、`expired_orders=1`
（资金不足 1 张）。14530 条成交全部满足 `fill_ts > signal_ts`，且每笔成交价相对
当根 `open` 的偏差恰为 2 bps（≤0.02%）。同参数重跑两次，
`trades.csv` 与 `metrics.json` 的 SHA-256 完全一致。

**溶剂样本（验证"全年覆盖不再被 sizing 卡住"）**：

```powershell
qft-cli backtest --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 200000 --fee 0 --slippage 0 --trades trades-nocost.csv
```

实测：`bars=525600 closed_trades=16651`（trades CSV 33302 行，覆盖 2025 年
1~12 月全部 12 个月）、`final=124542.10 total_return=-0.37729`、
`ended_reason=end_of_feed`、`expired_orders=0`。这证明整数手导致的
"4 月后停摆 8 个月"已消除；带成本时提前终止是**策略真的亏到资金下限**，
不是引擎空转。

**合成数据（流程验证，会定点溢出终止）**：

```powershell
qft-cli backtest --tf 1m --symbol BENCH1M --exchange BENCHX --data-dir D:\qfterm-data `
  --fast 5 --slow 20 --cash 1000000 --fee 0.0005 --slippage 2 --report metrics.json
```

实测：第 **434811** 根因定点溢出终止，`bars=434811`（与 equity CSV 行数一致），
`closed_trades=125`、`total_return=46116.9`、`cagr=null`（附 `cagr_note`）、
`max_drawdown=0.0028`、`lookahead_violations=0`、`expired_orders=0`。
BENCH1M 是合成大幅震荡数据，满仓复利撞 `int64` 上限，数字只说明终止显式，
不可当作策略收益展示。终止语义由单测 `SaturationTerminatesExplicitlyWithReasonAndPosition` 覆盖。

**参数扫描与样本外**：

```powershell
qft-cli optimize --tf 1m --symbol BTCUSDT --exchange BINANCE --data-dir D:\qfterm-data `
  --fast 3-20 --slow 20-60 --walk --folds 2 --cash 200000 --fee 0 --slippage 2 `
  --out optimize.csv
```

实测：737 个组合（`fast < slow`，已排除 `fast==slow` 零交易退化组合）、
2 折 walk-forward（扩展窗口），输出每折训练参数、`train_return/train_dd`、
`oos_return/oos_dd/oos_trades/oos_fee_ratio` 以及 `train_window/oos_window` 起止日期。
本例两折训练参数均为 `fast=20 slow=60`，但训练区间不同：
fold1 `2025-01-01~2025-05-02` 的 `train_return=-0.4909`、OOS `-0.5162`；
fold2 `2025-01-01~2025-09-01` 的 `train_return=-0.7544`、OOS `-0.5823`，
均 `end_of_feed`。真实费率 `--fee 0.0005 --slippage 2` 的同一 walk 网格仍然有效：
fold1 `-0.9099`/OOS `-0.9112`，fold2 `-0.9920`/OOS `-0.9272`。

### 15.4.1 破产候选的处理

`insufficient_cash` 表示策略在真实成本下亏到无法继续交易，是有效结论而非参数非法。
训练筛选只淘汰 `arithmetic_saturated` / `lookahead_violation`；破产候选保留：
正常结束的组合排在前面，破产组排在后面，组内按 `bars_processed` 降序
（活得久的优先），最后按 `score=return-max_drawdown` 排序。
主表与 `--out` CSV 新增 `ended_reason`、`bars_processed`，样本外对应
`oos_ended_reason`、`oos_bars_processed`。

单区间切分（不带 `--walk`）时训练窗更长，可能全组破产。实测
`--fast 3-6 --slow 20-23 --cash 200000 --fee 0.0005 --slippage 2` 的 16 组
全部在第 192621~264176 根终止：CLI 退出码为 0，主表照常输出
（`return≈-1`、`dd≈1`），另附逐组合诊断表与"建议降低换手或费率"提示。
排序规则由 `tests/test_optimize.cpp` 覆盖。`optimize` 用 `vector<BarRow>` 全量载入
（1M 根约 64MB），网格再大需注意内存。

### 15.5 已知限制与后续

- 当前 `ReplayFeed` 全量入内存（1M 根约 72MB；5 年 1m 约 180 万根会到 130MB+）；
  后续需加流式分页。
- `MaCrossStrategy::bars_` 无界增长（1M 根约 8MB），后续换定长 ring buffer。
- 仍不建模成交量、排队位置、涨跌停、保证金与主力连续；HTML 报告的
  回撤曲线/月度热力图/交易分布图见 §12，尚未实现（月度收益表已落地）。
- 参数扫描是单进程；蒙特卡洛重排与 Sharpe/Calmar 目标见 §10，尚未实现。
- 小数手默认 `--step 0.0001`、`--min-notional 10`；费用高到亏穿下限时以
  `insufficient_cash` 终止，样本不覆盖完整区间。想跑满全年需降低换手/费率，
  或显式调小这两个参数（`--min-notional 0.00000001 --step 0.00000001` 可把
  终止推迟到 11 月，但此时权益已接近 0，只是数值延命，不是有效样本）。

### 15.6 运行归档

`backtest --run-id <id>` 写入 `runs/<id>/`，`--run-dir <dir>` 写入指定目录，
两者都把 equity/trades/metrics/html 四份产物统一命名为
`equity.csv` / `trades.csv` / `metrics.json` / `report.html`，并写
`manifest.json`（run_id、UTC 创建时间、品种/周期/参数、终止原因、每个文件的
字节数与 FNV-1a64 指纹）。归档模式不与四个单文件路径参数混用；
`--run-id` 限制为字母数字、`-`、`_`、`.`，且拒绝 `..`。
`report.html` 除净值曲线外还含月度收益表（UTC 自然月，首月期初=初始资金，
之后接上月月末），涨红跌绿。实测 2025 BTCUSDT 全年零费率回测归档包含
525600 行 equity、33302 行成交和 12 行月度收益。

M3 到此收尾，下一步进入 M4（实时行情）；在此之前还可补
SimBroker 成交约束（participation、涨跌停/一字板）、多合约组合层。

---

> 返回 [文档索引](../README.md)
