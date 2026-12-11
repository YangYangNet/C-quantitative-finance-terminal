# 模拟柜台与审计恢复（M5）

`libs/simtrade` 是**测试夹具**，不是回测执行器，也不是生产撮合器。它存在的唯一理由：让订单状态机的 A/B/C 验收有一条可复现、可注入脏数据的事件源。边界见 [ADR-027](../reference/adr.md)。

## 1. 撮合模型：只有 tick.last，没有盘口

`MatchingEngine::crosses()` 只看 `Tick::last`，不读 bid/ask、深度或队列位置：

| 订单 | 成交条件 | 成交价 |
|---|---|---|
| 限价买 | `last <= limit` | `last`（必然不劣于限价） |
| 限价卖 | `last >= limit` | `last`（必然不劣于限价） |
| 市价 | 任何 tick 都穿越 | `last ± market_slippage_bps / 10000`，买加卖减；`saturated_add/sub` 防溢出 |

限价单提交时若不穿越则进入挂单簿；后续每个 tick 重新判定 `crosses()`。`cancel()` 把挂单从簿中移除；`finalize()` 对仍挂着的单发 `ExpireEvent`。

**`max_fill_per_tick`（默认 3 手）不是撮合规则，是测试夹具**：限价单每个 tick 最多吃 3 手，剩余留到后续 tick，目的是让 400 笔剧本稳定产生"部分成交"分支供 A/B/C 断言。真实 CTP 的成交手数由柜台决定，不得拿这个常量去推断实盘流动性。`trade_ctp` 接真柜台时不会经过这里。

`MatchingEngine` 只输出**增量** `Trade`；累计成交量与均价一律由 `domain::apply_event` 依据事件里的 cumulative_qty 计算，避免两处各自累计。

## 2. 剧本：固定种子，失败可复现

`make_scenario()` 用固定种子 `mt19937` 生成 160 根 tick + 400 笔请求，覆盖全成/全撤/部分后撤/部分后全成/拒单/过期/拒单后迟到成交。`submit_tick` 必须非降序——曾因前 8 笔 `size_t` 下溢被排到最后一 tick，导致"400 笔全跑完"实际全挤在终局下单，验收 A 仍看似通过。测试已锁死指纹与单调性。

## 3. 验收边界（别把半条当闭环）

| 用例 | 真正证明了什么 | 没证明什么 |
|---|---|---|
| `A_TerminalStateMatchesTradesAndConservation` | 终态逐笔对齐、Σfilled == Σ成交 == Σ\|持仓变化\|、剧本分类真实发生 | — |
| `B1_RefMonotonicAndOldReportsIdempotent` | 重建 SimTrader 后 OrderRef 严格递增；旧回报与更老 seq 重投不改账 | **不是重启恢复**：OMS 始终在内存里复用 |
| `BPrime_*` | 新进程语义：空 OMS + SQLite `order_events` 按 seq 重放 + 与 `orders` 快照逐字段比对 + 重复写幂等 + 不一致拒绝启动 | 在途订单凭柜台回报重绑定要等 `trade_ctp` |
| `C_ReplayEqualsOnlineAndIgnoresDuplicatesOrOutOfOrder` | 排序重放 / 乱序重放 / 重复投递三者与在线终态一致 | — |

失败时 `check_order_equal` 会打印第一处不一致的 order_ref、字段名、期望/实际值，以及该订单完整事件序列；不接受"计数不等"这种查不动的断言。

## 4. 审计表（SQLite）

订单审计落在 `storage/order_store`（属于已有 `qft_storage` 库，不为它单开 lib；用 SQLite 而非 DuckDB 的取舍见 ADR-028）：

```sql
CREATE TABLE orders (
  order_ref     INTEGER PRIMARY KEY,
  client_tag    TEXT NOT NULL UNIQUE,
  instrument    TEXT NOT NULL,
  status        INTEGER NOT NULL,
  filled        INTEGER NOT NULL,
  avg_price     INTEGER NOT NULL,
  priced_qty    INTEGER NOT NULL DEFAULT 0,
  updated_ts_ns INTEGER NOT NULL,
  side          INTEGER,               -- 可空：老库没有，UI 显示“未记录”
  offset_kind   INTEGER,
  order_qty     INTEGER,
  limit_price_raw INTEGER,
  created_ts_ns INTEGER
);
CREATE TABLE order_events (
  event_seq   INTEGER PRIMARY KEY,   -- INSERT OR IGNORE 的幂等键
  order_ref   INTEGER NOT NULL,
  event_type  TEXT NOT NULL,
  payload     BLOB NOT NULL,
  ts_ns       INTEGER NOT NULL
);
CREATE INDEX idx_order_events_ref ON order_events(order_ref, event_seq);
CREATE TABLE IF NOT EXISTS instrument_refs (
  instrument_id INTEGER PRIMARY KEY,
  symbol        TEXT NOT NULL,
  exchange      TEXT NOT NULL DEFAULT ''
);
```

- 写入：每 tick 攒一批、单事务提交；WAL + `synchronous=NORMAL`；`event_seq` 冲突直接忽略，所以同一批事件写两次行数不变。
- `payload` 是 `OrderEventData` 的定长/长度前缀二进制编码，解码失败返回错误，不静默跳过。
- 恢复：`SELECT * FROM order_events ORDER BY event_seq` → 按 ref 分组 → `replay_events(make_order(...))` → 与 `orders` 快照逐字段比对；任一不符计 `inconsistent_recovery` 并**拒绝启动**，不静默带病运行。
- 依赖方向：`qft_simtrade` 不引用 SQLite；存储是 simtrade 的消费者，恢复所需的下单请求由调用方提供（测试里来自剧本）。
- UI 只读投影：`storage/trade_store.hpp` 把 `FillEvent` 按“订单级累计量增长”折成逐笔成交（TradeID 去重，同一 TradeID 的重复回报并回原行），不另开库、不改账；老库缺方向/开平等字段时返回 `nullopt`，界面必须显示「未记录」。恢复比对里新字段只在非空时参与，避免老库一升级就被误判成带病账本。
- 合约代码：`qft-trade` 在写入侧登记 `instrument_refs`（sim 夹具用可读代码，CTP 用 `--instrument` 真值）；`orders.instrument` 仍是内部 id，供恢复比对使用。界面只读 `instrument_refs`，没登记时显示 `#<id>`，不把数字当代码。
- 消费者必须走 `OrderStore::open_read_only()`：不建表、不开 WAL、不迁移，配合 SQL 层 `ORDER BY ... DESC LIMIT` 与 `MAX(event_seq)` 水位，避免 UI 每秒抢写锁或全表扫描。老库缺列时由消费者显式迁移一次，之后仍走只读路径。

## 5. 已知限制：库内异常

`SimTrader::emit_and_apply` 在领域拒绝事件时抛 `std::logic_error`。当前仅用于测试夹具，异常不会跨线程边界；但 `trade_ctp` 或 RiskGate 复用"emit_and_apply"模式时，异常会穿透到 UI 线程。到 RiskGate/交易 CTP 适配器落地时统一改成 `Result` 回传，或明确只允许 app 最外层捕获。不要在库内部继续扩散这个模式。

## 6. 后续模块边界（先写下来，避免走偏）

- **RiskGate（④）**：纯函数式前置检查 `check(request, account_snapshot) -> Allow | Reject{reason}`。不做 IO、不持有数据库连接、可单测。拒单原因必须写进 `order_events`（由调用方随 `RejectEvent` 投递），否则事后无法解释"这笔为什么没发"。
- **trade_ctp（⑤）**：只做报文翻译 + 在途订单重绑定 + 回报去重，不再实现第二套状态机。领域状态一律经 `apply_event` 投影；`inconsistent_late_fill` 直接读 `Order` 字段，不在适配器里另造计数。
