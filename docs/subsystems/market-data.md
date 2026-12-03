# 行情数据

> 状态：设计基线 v0.1 · 行情是终端的血液。本文定义"数据从哪来、长什么样、怎么聚合、坏了怎么办"。

## 1. 数据源矩阵

| 源 | 市场 | 协议 | 延迟量级 | 用途 | 里程碑 |
|---|---|---|---|---|---|
| Binance USDⓈ-M | 加密合约 | WSS + REST | 50–300 ms | 实时行情、模拟盘（无需开户） | M4 |
| CTP 行情 | 中国期货 | TCP + 私有协议 | 5–50 ms（同城） | 实时行情、录制 | M4 |
| 历史文件 | 任意 | CSV / Parquet | 离线 | 回测、补数 | M1 |
| 回放 | 本地录制 | 文件 | 可控 | 回测、调试、演示 | M4 |

v1 不接股票 Level-2、不接期权链、不接外盘（IB/CME）。接口留好，后补。

## 2. 端口定义

```cpp
// engine/ports/market_data_port.hpp
namespace qft::engine {

enum class FeedState : uint8_t { Disconnected, Connecting, Connected, Subscribed, Stale, Failed };

struct Subscription {
  InstrumentId instrument;
  enum class Kind : uint8_t { Tick, Bar1m } kind;
  uint32_t consumer_ref;      // 引用计数，多个面板订阅同一合约只发一次
};

class MarketDataPort {
public:
  virtual ~MarketDataPort() = default;

  virtual Result<void> start() = 0;
  virtual void stop() noexcept = 0;

  // 线程安全：可从任意线程调用；实现内部投递到 IO 线程
  virtual Result<void> subscribe(const Subscription& sub) = 0;
  virtual void unsubscribe(const Subscription& sub) = 0;

  // 由适配器在 IO 线程调用，投递到引擎队列；不得阻塞
  virtual void set_sink(EventSink* sink) = 0;

  [[nodiscard]] virtual FeedState state() const noexcept = 0;
  [[nodiscard]] virtual FeedStats stats() const noexcept = 0;
};

} // namespace qft::engine
```

`FeedStats`：`msgs_total`、`msgs_per_sec`、`last_msg_ts`、`latency_p50/p99`、`gap_count`、`decode_errors`、`reconnect_count`。状态栏直接显示这些数字。

## 3. 归一化规则

适配器负责把各家协议翻译成统一的 `Tick`/`Bar`，规则如下：

| 字段 | 规则 |
|---|---|
| 时间 | 一律转 UTC 纳秒。CTP 只有 `UpdateTime` + `UpdateMillisec`，日期取 `ActionDay`（不是 `TradingDay`），时区 `Asia/Shanghai` |
| 价格 | 转 `Price` 定点；按 `tick_size` 对齐，不对齐则丢弃并 `decode_errors++` |
| 数量 | `volume` 统一为**当日累计成交量**；增量源在适配器内累加（以交易日为界重置） |
| 成交额 | 有则填，无则按 `Σ price×qty` 估算并标记 `turnover_estimated` |
| 持仓量 | 期货必填；加密合约用 `openInterest` 字段，缺失填 0 |
| 五档 | 缺失档位填 0；`depth` 记录有效档数；买价 ≥ 卖价视为异常快照，丢弃 |
| 序号 | 有交易所序号则填，用于缺口检测；无则 0 |
| 合约 | 适配器只产出 `InstrumentId`；映射表在启动时由 `InstrumentRegistry` 建立，未知合约丢弃并计数 |

### 3.1 CTP 细节

- API：`CThostFtdcMdApi`，流程 `Create → RegisterFront → Init → OnFrontConnected → ReqUserLogin → OnRspUserLogin → SubscribeMarketData`。
- 编码：合约代码是 ASCII；错误信息是 **GBK**，落日志前必须转 UTF-8（`MultiByteToWideChar(936)` → `WideCharToMultiByte(65001)`）。
- 重连：CTP 内部会自动重连，但重连后必须**重新登录 + 重新订阅**；`OnFrontDisconnected(reason)` 里记录原因码并置 `Disconnected`。
- 夜盘：`UpdateTime` 的 `21:00:00` 属于下一交易日，日期必须用 `ActionDay`，否则会把夜盘数据写到错误日期。
- 流量控制：CTP 有每秒查询限制；行情订阅本身不限，但不要在每个 tick 里调用查询接口。
- 登录失败常见原因：非交易时段（部分柜台禁止非交易时段登录）、IP 未授权、流控。错误码要原样记录。

### 3.2 Binance 细节

- 2026-03 起 WS 基础 URL 拆分，公共行情走 `wss://fstream.binance.com/public/ws/...`；**base URL 必须可配置**，不要硬编码旧地址。
- 订阅：`<symbol>@bookTicker`（最优买卖）、`<symbol>@aggTrade`（成交）、`<symbol>@depth20@100ms`（五档/二十档）、`<symbol>@kline_1m`（可选，用于校验本地聚合）。
- 组合流：`/stream?streams=a/b/c`，一条连接订阅多个合约；单连接上限与消息速率见官方文档，超过则拆连接。
- 事件时间：`E` 事件时间、`T` 成交时间、`u` 深度更新 ID（用于检测丢包）。
- 断线：指数退避重连（1s→2s→4s→…→30s），重连后重新订阅；`depth` 需要重新拉 REST 快照对齐。
- 限频：REST 有 weight 限制，`exchangeInfo` 缓存 24 小时。

## 4. 合约与参考数据同步

启动时：

1. 读本地 `reference/instruments.parquet`（上次同步结果）。
2. CTP：`ReqQryInstrument` 全量拉取（约 1–2 万条，耗时数秒），与本地 diff，新增/退市/乘数变更写入 `instrument_changes` 日志。
3. Binance：`GET /fapi/v1/exchangeInfo`，取 `symbol`、`pricePrecision`、`quantityPrecision`、`contractType`、`onboardDate`、`deliveryDate`。
4. 同步失败时用本地缓存启动，状态栏提示"参考数据可能过期"；**实盘模式禁止使用过期超过 1 天的合约乘数**。

合约代码规范化：

| 市场 | 规则 | 例 |
|---|---|---|
| 上期所 | 小写品种 + 四位年月 | `rb2601` |
| 大商所 | 小写品种 + 四位年月 | `m2605` |
| 郑商所 | **大写**品种 + 三位年月 | `MA605` |
| 中金所 | 大写 + 四位年月 | `IF2603` |
| Binance | 原样大写 | `BTCUSDT` |

郑商所的三位年月是常见坑：`MA605` = 2026 年 5 月，不是 2005 年。解析规则集中在 `symbol_parser.cpp`，有单测覆盖 2000–2099 年。

## 5. 交易日历与交易时段

```cpp
struct SessionSpec {
  std::chrono::minutes start;      // 相对交易日的分钟偏移，可为负（夜盘）
  std::chrono::minutes end;
  bool is_night;
};

struct TradingCalendar {
  Exchange exchange;
  std::vector<TradingDay> holidays;
  std::vector<SessionSpec> sessions;      // 按品种可覆盖
  bool is_trading_day(TradingDay) const;
  std::optional<Timestamp> next_open(Timestamp) const;
  std::optional<Timestamp> next_close(Timestamp) const;
  TradingDay trading_day_of(Timestamp) const;
};
```

规则：

- 夜盘 `21:00–02:30` 属于**下一个交易日**；周五夜盘属于下周一（遇节假日顺延）。
- 节假日前夜通常**没有夜盘**（如春节、国庆），必须按交易所公告维护 `no_night_sessions` 列表。
- 集合竞价：中金所股指期货有开盘集合竞价（09:25–09:30），行情在 09:25 后即有快照，但成交从 09:30 开始；Bar 聚合要能识别"有报价无成交"。
- 日历数据来源：交易所公告手工维护 + 每年初更新；提供 `qft-cli calendar verify` 检查覆盖完整。

## 6. Bar 聚合

### 6.1 时间 Bar

```cpp
class BarAggregator {
public:
  // 输入归一化 tick，输出"已封口"的 bar；当前未走完的 bar 通过 snapshot() 获取
  void on_tick(const Tick& t, std::vector<Bar>& closed_out);
  [[nodiscard]] std::optional<Bar> snapshot(InstrumentId) const;
};
```

规则：

- 1m Bar 的 `open_time` 按 **UTC 分钟对齐**；中国市场用 `Asia/Shanghai` 对齐后再转 UTC（两者对整分钟一致，但夏令时市场不同）。
- Bar 区间 `[open_time, close_time)`；`close_time = open_time + tf`。
- 每日最后一根 Bar 的 `close_time` 截断到收盘时刻，不足一根也封口。
- 无成交但有报价：OHLC 用最新价填充，`volume=0`；完全无数据则**不生成** bar，缺口由质量检查标记。
- 集合竞价：09:25–09:30 的报价归入 09:30 的第一根 bar，或单独生成"竞价 bar"（配置项，默认归入）。
- 夜盘与日盘之间不跨 bar 合并；交易日切换时强制封口。
- `volume` 用累计值差分；检测到累计值回退（新交易日/重置）时，把当前值当作增量。

### 6.2 其他周期

5m/15m/30m/1h 由 1m 聚合（保证一致），日线由 tick 或 1m 聚合：

- 日线 `open` = 交易日第一笔成交价（含夜盘）。
- 日线 `close` = 最后一笔成交价。
- 日线 `settlement` = 当日成交量加权均价（期货结算价近似）；**必须与 close 分开存**，回测按结算价盯市。
- 日线 `volume` = 全日累计，`open_interest` = 收盘持仓。

> 因此 `Bar` 增加一个字段：`Price settlement{}`（仅日线有效，其余为 0）。已在 [领域模型 §5](../architecture/domain-model.md#5-行情类型) 中定义。

### 6.3 聚合正确性验证

每个交易日抽样 3 个合约，用交易所公布的 1m Bar 对比：OHLC 完全一致，volume 误差 ≤ 1 手（集合竞价归属差异）。不通过则不允许用于回测。

## 7. 复权与换月

### 7.1 股票复权

- 原始价格永不修改；`corporate_actions` 表存 `ex_date`、`split_ratio`、`cash_dividend`。
- 前复权：以最新价为基准向前调整；后复权：以上市价为基准向后调整。
- 复权因子 = `(前收盘 - 现金分红) / 前收盘 × 拆股比例` 的累积；计算结果缓存，带算法版本号。
- 回测默认用**后复权**（避免未来函数），展示默认前复权（价格连续）。

### 7.2 期货主力连续

- 换月规则：持仓量最大者为主力；若次主力持仓量连续 2 日超过当前主力，则切换（可配置为成交量）。
- 换月点必须记录：`roll_schedule` 表存 `date, from_symbol, to_symbol, ratio`。
- 连续序列的调整方式：
  - `None`：直接拼接，换月处有跳空（适合观察真实价格）。
  - `Difference`：加减价差，保持价格水平连续（适合技术指标）。
  - `Ratio`：按比例调整（适合收益率计算）。
- **回测建议**：期货策略不要直接在连续合约上成交。连续序列只用于信号/筛选；撮合应在具体合约上，并模拟换月成本（见 [回测](backtest.md) 的成本与组合会计模型）。

## 8. 实时链路：连接、缺口、重连

### 8.1 状态机

```mermaid
stateDiagram-v2
  [*] --> Disconnected
  Disconnected --> Connecting: start()
  Connecting --> Connected: TCP/TLS 建立
  Connected --> Subscribed: 登录+订阅成功
  Subscribed --> Stale: 超过 N 秒无数据
  Stale --> Subscribed: 数据恢复
  Subscribed --> Disconnected: 断开
  Stale --> Disconnected: 断开
  Disconnected --> Failed: 重试 10 次仍失败
  Failed --> Connecting: 手动重试
```

- `Stale` 阈值：交易时段内 5 秒（tick 源）或 90 秒（1m bar 源）；非交易时段不判定。
- 断开后指数退避重连，最大 30 秒；连续 10 次失败进入 `Failed`，必须人工介入。
- 重连成功后：重新登录、重新订阅、请求一次快照补齐；标记 `[last_ok_ts, now]` 为缺口。

### 8.2 缺口检测

| 源 | 检测手段 |
|---|---|
| Binance depth | `u`（lastUpdateId）不连续 → 缺口；重新拉 REST 快照 |
| Binance aggTrade | `a`（aggTradeId）不连续 → 缺口 |
| CTP | 无序号；用"时间空洞 + 累计成交量跳变"启发式检测，标记为"疑似缺口" |
| 回放 | 录制文件的 `seq` 必须连续，否则拒绝回放 |

缺口记录写入 `data/gaps/{source}/{date}.jsonl`：`{instrument, start_ts, end_ts, reason, estimated}`。图表在缺口区间画灰色竖带，回测遇到缺口默认**拒绝**（可配置为"按前值填充"并披露）。

### 8.3 行情延迟

每个 tick 记录 `recv_ts - ts`：

- CTP 的 `ts` 只有毫秒精度，延迟统计有 ±1 ms 误差，可接受。
- Binance 用 `E`（事件时间）。
- 统计 p50/p99，显示在状态栏；p99 > 1 秒变黄，> 5 秒变红并暂停策略开仓。

## 9. 录制

### 9.1 文件布局

```
data/ticks/exchange=SHFE/symbol=rb2601/date=2026-12-03/part-000123.parquet
```

- 每个分片最多 5 分钟或 65536 行，先写 `.tmp`，封口时 `fsync` + 原子 rename。
- 文件 metadata 写入：`source`、`schema_version`、`session_start_ts`、`session_end_ts`、`row_count`、`first_seq`、`last_seq`。
- 进程崩溃最多丢最后一个未封口分片（≤ 5 分钟）；启动时扫描 `.tmp` 并删除，同时记录 `recording_lost` 事件。
- 录制与回放共用同一 schema，回放直接读录制文件。

### 9.2 容量估算

| 市场 | 消息率（每合约） | 单合约每日 | 10 合约每年 |
|---|---|---|---|
| 中国期货（五档） | 2–10 条/秒 | 约 30–150 MB | 80–400 GB |
| Binance（bookTicker+aggTrade） | 10–100 条/秒 | 约 100 MB–1 GB | 300 GB–3 TB |

策略：默认只录制**订阅中的合约**；五档可降级为只录一档（配置 `record_depth=1`）；Parquet + zstd 压缩后约为估算的 1/4–1/3。每年做一次冷数据归档（移动到外置盘，保留索引）。

## 10. 回放

```cpp
struct ReplayOptions {
  Timestamp start, end;
  double speed{1.0};            // 0 = 尽快（回测）
  bool merge_by_ts{true};       // 多合约按时间归并
  bool realtime_pacing{false};  // 是否按真实时间间隔投递
  std::vector<InstrumentId> instruments;
};
```

语义：

- 事件按 `(ts, source_seq)` 升序；同一时间戳的多个合约按 `InstrumentId` 排序，保证确定性。
- `speed` 只影响投递节奏，不影响顺序；`0` 表示不睡眠。
- 回放开始前校验：时间范围覆盖、seq 连续、schema 版本；任何一项失败拒绝启动。
- 回放支持"跳到指定时间"，用于调试；跳过后必须重新初始化策略（或明确告知策略发生跳变）。

## 11. 数据质量检查

每次导入/录制封口后执行，输出 `quality_report.json`：

| 检查 | 规则 | 严重级别 |
|---|---|---|
| 重复 | `(instrument, ts, seq)` 重复 | Error（去重） |
| 乱序 | `ts` 小于上一条 | Error（排序并标记） |
| 价格非正 | `price <= 0` | Error（丢弃） |
| 跳变 | 相邻 tick 涨跌幅 > 20%（可配置） | Warning（保留，标记） |
| 买卖价倒挂 | `bid > ask` | Error（丢弃该快照） |
| 成交量回退 | 累计 volume 减小且非交易日切换 | Warning |
| 缺口 | 时间空洞 > 3 个 bar 周期 | Warning |
| OHLC 不一致 | `high < max(open,close)` 等 | Error（拒绝入库） |
| 覆盖不足 | 交易日 bar 数 < 预期的 95% | Warning |

报告在 UI 的"数据健康"面板可见；回测启动时若数据有 Error，直接拒绝；有 Warning 则要求勾选"已知悉"。

## 12. 数据许可

- CTP 行情仅限本人使用，不得转发、不得二次分发。
- Binance 公共行情可自由使用，但需遵守其 API 条款与限频。
- 导入的第三方历史数据（Wind/聚宽/米筐等）受原授权约束，仓库与安装包**不得包含**数据文件；`data/` 已在 `.gitignore`。

---

> 返回 [文档索引](../README.md)
