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

`FeedStats`：`msgs_total`、`msgs_per_sec`、`last_msg_ts`、`decode_errors`、
`reconnect_count`（排定重试次数）、`dropped_ticks`、`timestamp_regressions`、
`snapshots`、`timer_ticks`。延迟 p50/p99 与 `gap_count` 不由端口计算：桌面桥接层
用最近 100 个"本地时间 - 交易所事件时间"样本算 p99，缺口由状态切换判定，
两者一起显示在状态栏（见 §11.1）。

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

**实时写入的硬约束（ADR-023）**：`BarAggregator` 由 bookTicker 驱动，价格取
bid/ask 中点、成交量取 `bid_qty + ask_qty` 挂单量之和，**不是交易所 kline 语义**；
它只允许喂给桌面末根展示，**不得写 `bars/` 分区**。写湖必须订阅
`<symbol>@kline_<interval>`，直接落交易所 `o/h/l/c/v/q`；`close_ts = ts + tf`
（右开区间，不取交易所闭区间末毫秒 `T`）；`x=false` 的未闭合根不落盘。
实时 bar 写到 `<data_root>/live/bars/...`，与官方 `<data_root>/bars/...` 物理隔离，
避免 anti-join 把后来导入的官方 klines 判成"重复"跳过；回测只读官方目录，
**官方数据始终优先**。实时分区用 `qft-cli compact --data-root <root> --tf 1m`
按天合并 `part-*.parquet`，抑制每天 1440 个小文件。

### 6.2 其他周期

5m/15m/30m/1h 由 1m 聚合（保证一致），日线由 tick 或 1m 聚合：

- 日线 `open` = 交易日第一笔成交价（含夜盘）。
- 日线 `close` = 最后一笔成交价。
- 日线 `settlement` = 当日成交量加权均价（期货结算价近似）；**必须与 close 分开存**，回测按结算价盯市。
- 日线 `volume` = 全日累计，`open_interest` = 收盘持仓。

> 因此 `Bar` 增加一个字段：`Price settlement{}`（仅日线有效，其余为 0）。已在 [领域模型 §5](../architecture/domain-model.md#5-行情类型) 中定义。

### 6.3 聚合正确性验证

每个交易日抽样 3 个合约，用交易所公布的 1m Bar 对比：OHLC 完全一致，volume 误差 ≤ 1 手（集合竞价归属差异）。不通过则不允许用于回测。

实时路径的验证分两层，**不能混为一谈**：

1. **字段映射往返测试**（`tests/test_kline_parse.cpp`，`KlineParseTest`）：设置
   `QFT_KLINE_RECONCILE_ROOT` 指向含官方 BINANCE 1m 的数据湖后，用官方 bar
   反构造 kline WS 事件，经 `parse_kline` 比回原值；本地实测 2025-01-01 起
   3 个交易日约 4320 根一致（turnover 仅在官方非零时比对）。它只证明
   "JSON 字段 → KlineRow 映射"没写错，**不证明实时管道收到的 kline 与官方一致**。
   未设置环境变量时跳过，CI 不依赖外部数据。
2. **交叉流对拍**（`qft-live --streams kline_1m,aggTrade`）：同一分钟同时订阅
   kline 与逐笔成交，用 aggTrade 的成交价重建 O/H/L/C、成交量求和重建 V、
   `price×qty` 累加重建成交额，再与 kline 的 `o/h/l/c/v/q` 比。这一步覆盖
   "解析错、时间桶错、单位错"三类问题，且不需要 REST/API key。
   `CrossFlowValidator` 跳过启动预热分钟与断线分钟，避免覆盖不全误报；
   不一致返回码 3。离线 fixture 见 `tests/test_kline_crossflow.cpp`。
   本地 10 分钟验收 `--duration 600`：**9 个完整分钟、16576 笔成交、9/9 匹配、
   0 不一致**（`crossflow minutes=9 matched=9 mismatches=0 trades=16576`，
   `msgs=18445 decode_errors=0 reconnects=0 dropped=0`，退出码 0）。
   验收门槛：`minutes >= 8 且 matched = minutes 且 mismatches = 0 且 trades > 10000`。

**注意：USD(S)-M 的 `/public/ws` 不提供 kline，未显式指定 `--ws-base` 时自动
切到官方 Spot 端点 `wss://data-stream.binance.vision/ws`；对拍用的是同一市场的
官方数据，跨市场混用不成立。**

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

## 11.1 M4 已落地实现（2026-12-04）

`libs/market` 提供与 `BrokerPort` 对称的 `MarketDataPort`
（`start/stop/state/stats/set_sink/subscribe/unsubscribe/snapshot`）以及
`FeedState`、`FeedStats`、`MarketTick`、`MarketSnapshot`。实现要点：

- `BinanceConfig::base_url` 默认 `wss://fstream.binance.com/public/ws`，可改成 testnet/代理；
  单流走 `/ws/<symbol>@<stream>`，多流走 `/stream?streams=...`（URL 由 `websocket_url` 生成）。
  `--streams` 只写流名即可；写全名（`btcusdt@bookTicker`）会自动剥掉 `symbol@` 前缀，
  避免拼成 `btcusdt@btcusdt@bookTicker`。以 `!` 开头的跨 symbol 流保持原样。
- `libs/market_ws` 承载 Qt 相关的 WS 客户端与 `BinancePort`（PIMPL 藏 Qt 类型），
  `libs/market` 保持 Qt-free，`core-only` 预设仍能无 Qt 构建。`qft-live` 的 `WsClient`
  用 `QSslSocket` 实现 RFC6455 握手与文本帧解析（见 ADR-020）；`ws://` 走明文、`wss://`
  走 TLS，便于本地假服务器测试。
- `Worker` 位于独立 IO 线程。`socketError`（连接被拒/DNS/TLS 失败/非 101 响应）与
  `disconnected`（连上后断开）**都**调用 `schedule_reconnect()`；计时器在跑时不重复排，
  `shutdown()` 置 `stopping_` 阻止主动关闭后重试。退避 1s→2s→…→30s，`FeedState` 与
  `reconnect_count` 可观测。此前只挂 `disconnected`，导致"杀网时连接直接失败"永不重连。
- 握手成功但 5s 内没有有效 tick 时置 `FeedState::Stale`，stderr 打印
  "5s 内未收到数据，检查 streams 名称"及当前 URL；恢复收数后回到 `Subscribed`。
  持续静默到 20s 会主动 `abort()` 连接并排重连——TCP 还活着但没数据时
  `socketError`/`disconnected` 都不会来，30 分钟长稳实测曾因此静默停摆约 17 分钟。
  `stop()` 结束后状态明确为 `Disconnected`，不再停在 `subscribed`。
- `TickRecorder` 每个分片的 `COPY (VALUES ...)` 必须显式 `CAST(... AS BIGINT)`，
  否则 DuckDB 按批次推断类型（小 qty 为 `INTEGER`、大 qty 为 `BIGINT`），
  合并时按首个文件 schema 读取会失败。已有跨数量级分片回归测试。
- `verify --dataset ticks --file` 接受 `part-*.parquet` 通配符。进程被强杀时
  `finish()` 没跑、只剩分片，仍可校验（DuckDB `read_parquet` 原生支持 glob），
  避免整段录制因收口失败而无法验收。
- tick 进有界队列（默认 65536，满则丢并计数 `dropped_ticks`），录制线程批量写
  `part-*.parquet`，`finish()` 合并成目标文件；schema 为
  `ts BIGINT, symbol VARCHAR, bid_price BIGINT, bid_qty BIGINT, ask_price BIGINT, ask_qty BIGINT`
  （价格/数量为 1e-8 定点 raw，`ts` 为 UTC ns）。
- `SnapshotThrottle` 拒绝时间戳回退（`timestamp_regressions` 计数），UI 由 30Hz
  `QTimer` 读最新快照，因此界面不会"闪回"。`--streams` 支持逗号分隔组合流。

```powershell
qft-live --symbol BTCUSDT --ws-base wss://fstream.binance.com/public/ws `
  --streams bookTicker --duration 1800 --record D:\qfterm-data\live\btcusdt.parquet
qft-cli verify --dataset ticks --file D:\qfterm-data\live\btcusdt.parquet --symbol BTCUSDT
```

清 PATH、TLS 插件部署后重测的 8 秒公共行情探针（2026-12-04）：
`msgs=2621 decode_errors=0 reconnects=0 dropped=0 timestamp_regressions=0`；
连接建立后快照节拍约 30Hz；录制 2621 行经 `verify --dataset ticks` 校验通过，
回退/乱序 ts 为 0。旧值 3237 来自部署改动前（当时 Qt 插件前缀仍指向安装目录），已作废。
同一毫秒内的多条 bookTicker 只做报告、不判失败（Binance `E` 为毫秒精度）。

自动化重连测试 `tests/test_market_reconnect.cpp` 用本地 `QTcpServer` 假 WS 服务覆盖
五条路径：连接被拒 6 秒内 `reconnects=3`；连上后断开 → 重连 → 再收一条 tick；
握手后静默 5 秒进入 `Stale`；持续静默 20 秒主动断链重连；**端到端"杀网"
用例**——首连收数后设 3s 拒连窗口（socketError 直接失败路径），窗口结束
重连续收，录制 `finish()` 后 `verify_ticks` 通过、`回退/重复段=0`。这把
"杀网重连补齐"从手动拔网线变成约 8s 的确定性测试，但仍不等于真实网络环境。
Debug/Release 全量测试 111/111（core-only 103/103）。Windows 下 `qft-live.exe`
旁已部署 Qt Core/Network DLL、`tls` 与 `networkinformation` 插件，无需手工设 `PATH`。

**30 分钟长稳（2026-12-04，中断收口）**：清 PATH 的部署版 exe 跑 `--duration 1800`
真实 bookTicker，日志全程 `subscribed`、无 `stale`/`failed`，分片持续写入约 29 分钟；
进程在会话边界被外部终止，`finish()` 未执行，最后约 90 秒未满批次未落盘。
用新增的 glob 校验对 264 个分片验收：`rows=1081344`、
`2026-12-04T11:27:18.067Z~11:54:33.969Z`、空值/合约不符 0、价格非法 0、
回退/乱序 ts 0、同毫秒 ts 802801（仅报告）。**结论：数据连续性通过，但
"进程自然收口 + 杀网 30 秒后补齐"仍未验证**——没有任何一次真实断网发生，
不能用本地假服务的重连用例替代这项指标。

**第三次长稳（2026-12-05，v3）**：`--flush-ms 1000` 跑满 24 分 14 秒后被外部
终止，仍未自然收口；期间经历 3 段真实断线重连并恢复。198 个分片经
`qft-cli merge --parts .../part-*.parquet --out ...` 合并为 794069 行，
`verify --dataset ticks` 给出 `2026-12-05T03:01:39.696Z~03:23:37.728Z`、
空值/合约不符 0、价格非法 0、回退/乱序 ts 0、同毫秒 590079（仅报告）。
作为对照，60 秒优雅收口运行 `msgs=45324 dropped=0`，恰好录制 45324 行：
**收口路径无损**。但 v3 分片的最新 ts 比进程终止时刻早约 83 秒——硬杀会
丢掉端口有界队列里的积压，`--flush-ms` 只约束录制器 buffer，不能据此宣称
"硬杀最坏丢失 ≤1s"；只有 Ctrl+C/`--duration` 收口会排空队列再合并。

### 11.1 1m 实时聚合与桌面实时面板

**已废除 bookTicker 自算 bar 写湖**。原来的 `BarAggregator` 用 bid/ask 中点当
价格、`bid_qty + ask_qty` 挂单量之和当成交量，与交易所 kline 定义不同：对拍必败、
污染回测、且 anti-join 会挡掉后续导入的官方 klines。现在 `qft-live --streams
kline_1m --bars-root <dir>` 只落交易所 `x=true` 的闭合根，字段直接取
`o/h/l/c/v/q`，`close_ts = ts + 60s`，写到 `<dir>/live/bars/...`；官方
`<dir>/bars/...` 不受影响，回测始终读官方数据（见 §6.1 / ADR-023）。
`qft-cli compact --data-root <数据湖根目录> --tf 1m` 把同一天的分片合成一个
文件；`--data-root` 填 lake root（内部固定追加 `/live`，也接受误传的
`...\live` 并给出提示，或用 `--live-root` 显式指定）。compact 幂等：
已合并文件也参与输入，按 `(symbol, ts)` 去重，重复执行不产生重复行，
同一天追加新分片也不会丢旧行；输出先写临时文件再替换。
`BarAggregator` 仅保留给桌面末根展示，不再写数据湖。

桌面 `qfterm --live [--live-symbol BTCUSDT] [--ws-base <url>]` 启用实时面板。
`LiveFeedBridge`（ADR-022）是 UI 线程上的 `QObject`：sink 的 `on_tick` 只做
一次非阻塞入队，33ms 定时器批量喂聚合器后发 `barUpdated`；`CandleWidget`
同 ts 替换末根、新 ts 追加，只重算末尾 `period-1` 个 MA，不触发全量 LOD 重建。
状态栏常驻显示 `feed_state / 延迟 p99 / msgs/s / 丢弃 / 重连 / 缺口`，其中
延迟显示的是 `(arrival - event_time) - 稳态最小值`，消掉本机时钟偏差；
原始值另由 `raw_latency_ms()` 保留诊断。`msgs/s` 由 UI 对端口 `msgs_total`
相邻采样求差（端口字段本身恒为 0），丢弃数同时计入端口队列与桥接队列。
`Stale`/`Failed`/`Disconnected` → `Subscribed` 判定一次缺口，起点取最后一条
有效行情时刻，图上画灰带并追加 `data/gaps/binance/<UTC 日期>.jsonl`；
首次连上、连续 Stale 不重复记缺口。

**真实杀网 30 秒（2026-12-05，连接级）**：`scripts/proxy_outage.py` 把
`ws://127.0.0.1:18765/ws` 转发到 `data-stream.binance.vision:443`，第 10 秒
断开所有连接并拒绝新连接 30 秒。被测进程日志打出 `OUTAGE START/END`，
状态走 `subscribed → disconnected/failed → connecting`（多次退避重试），
窗口结束后交易所 ts 从 `1796444676` 跳到 `1796444720`（约 44 秒空白 =
30 秒断流 + 重连退避）并持续推送至结束。**这是连接级断流，不是物理拔网线**；
由于是 TCP 断链而非"连着但无数据"，不触发 `Stale` 专用日志，缺口靠 kline
时间连续性体现。此前 v3 长稳暴露的"socketError 不排重连"已由此路径覆盖。

**180 秒断网回归（2026-12-05，ADR-025）**：75 秒短跑在 30 秒断流后
`bars_written=0`、实时目录空，结尾 `state=disconnected` 只是收口状态。
`qft-live` 增加带 epoch 的状态事件、60s 心跳、`klines/closed` 计数，并在恢复时
把缺口写入 `<bars-root>/gaps/binance/<UTC 日期>.jsonl`（收口断连不记假缺口）；
对拍同时跳过恢复分钟。用 `--duration 180 --outage-start 40 --outage-duration 30`
复跑：`bars_written` 从断流前 1 增长到恢复后 3，缺口 JSONL 一条，
`msgs=3742 snapshots=1055 bars_written=3`，退出码 0——写盘线程未退出，
75 秒 0 根是窗口未覆盖完整闭合分钟。快照计数改为断连清空 `latest_`、
内容变化才推送，`snapshots <= msgs_total` 纳入离线回归测试。
`minutes=0` 提示改为"尚未收满一个闭合分钟，建议至少跑 3 分钟"。

**30 分钟自然收口（2026-12-05）**：`--duration 1800` 真实 `kline_1m` 跑满，
`EXIT=0` 自然结束，`msgs=906 bars_written=30 reconnects=0 dropped=0`，写出 30
个分片；`qft-cli compact --data-root <root> --tf 1m` 合成单个
`part-2026-12-05.parquet`。`verify --dataset bars --data-dir <root>/live` 给出
30 行、`04:06~04:35Z` 连续 30 根（间隔>周期 0）、空值/OHLC 越界/重复 (symbol,ts)
均为 0；`replay` 回读 OHLCV 一致。此前两轮被会话边界/外部杀导致 `finish()` 未
执行的问题，在自然收口路径上已消除。

**30 分钟收口 + 30 秒断流同轮（最终验收）**：`--duration 1800` 经中继跑满，
`OUTAGE START 1796452629 / END 1796452659`，恢复于 `…661`，`EXIT=0`；
`msgs=54180 decode_errors=0 reconnects=5 dropped=0 snapshots=13614
bars_written=30 gaps=1`，断流前 5 根、恢复后增长到 30 根，缺口 JSONL 一条。
交叉对拍 `minutes=28 matched=28 mismatches=0 trades=51603`；compact 合成单个
`part-2026-12-05.parquet`，verify 30 行、五类质量计数全 0（含间隔>周期 0）。

**尚未完成**：CTP 行情（单独一轮）、`depth20` 归一化、崩溃恢复与回放。路线图 §6 的 4 小时
指标不能据 8 秒探针或中断录制宣称达成；桌面面板也尚未做真实网络长稳验证。

## 12. 数据许可

- CTP 行情仅限本人使用，不得转发、不得二次分发。
- Binance 公共行情可自由使用，但需遵守其 API 条款与限频。
- 导入的第三方历史数据（Wind/聚宽/米筐等）受原授权约束，仓库与安装包**不得包含**数据文件；`data/` 已在 `.gitignore`。

---

> 返回 [文档索引](../README.md)
