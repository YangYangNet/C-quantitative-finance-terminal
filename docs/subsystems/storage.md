# 存储与数据湖

> 状态：设计基线 v0.1 · 存储的目标不是"存下来"，而是**任何一次回测都能被精确复现**。

## 1. 三层存储

| 层 | 技术 | 内容 | 可变性 |
|---|---|---|---|
| 数据湖 | Parquet 文件 | 行情、成交、回测结果、参考数据 | 只追加，封口后不可变 |
| 查询层 | DuckDB（嵌入式） | 对 Parquet 做 SQL，不持有主数据 | 只读（除临时表） |
| 工作区 | SQLite | 布局、自选、设置、运行索引、笔记 | 可读写，单文件 |

不引入 PostgreSQL / ClickHouse / 时序数据库。理由是单人终端、数据量在 100 GB 量级、嵌入式零运维；到 TB 级再评估 DuckDB 之外的分层（见 §11）。

## 2. 目录布局

```
<data_root>/                       # 默认 <repo>/data，可在设置中改到外置盘
├── bars/
│   └── tf=1m/exchange=SHFE/year=2026/part-000001.parquet
├── ticks/
│   └── exchange=SHFE/symbol=rb2601/date=2026-12-03/part-000123.parquet
├── reference/
│   ├── instruments.parquet        # 合约主数据快照
│   ├── calendars.parquet          # 交易日历
│   ├── corporate_actions.parquet  # 除权除息
│   └── roll_schedule.parquet      # 主力换月记录
├── runs/
│   └── run_id=20261203-142530-a1b2/metrics.json, equity.parquet, trades.parquet, orders.parquet
├── snapshots/
│   └── snap-0007.json             # 数据集快照清单（含哈希）
├── gaps/
│   └── ctp/2026-12-03.jsonl
├── logs/
│   └── qfterm-2026-12-03.log
└── workspace.db                   # SQLite
```

规则：

- `data_root` 下所有路径**相对化**存储，移动数据盘后只需改一个设置。
- 目录名小写；`exchange=`、`year=` 等 Hive 分区键小写，值用交易所原文（`SHFE`、`binance`）。
- 分区数量控制：单个目录文件数 ≤ 1000，超过则增加分区层级。
- `runs/` 永不删除（除非用户显式清理），是复盘与对比的依据。

## 3. 数据湖 Schema

### 3.1 bars

> 列名与领域类型的对应：`ts` = `Bar::open_time`，`close_ts` = `Bar::close_time`，`symbol` = `InstrumentId`。

| 列 | Parquet 类型 | 说明 |
|---|---|---|
| `ts` | INT64 | bar 开盘时间，UTC 纳秒 |
| `close_ts` | INT64 | 收盘时间，UTC 纳秒 |
| `symbol` | BYTE_ARRAY (dict) | 规范合约代码 |
| `open` `high` `low` `close` | INT64 | 定点 1e-8 |
| `settlement` | INT64 | 结算价，非日线为 0 |
| `volume` | INT64 | 手/张/币 |
| `turnover` | INT64 | 成交额（1e-8 计价货币），未知为 0 |
| `open_interest` | INT64 | 持仓量，未知为 0 |
| `bar_index` | INT32 | 当日序号 |

文件级 metadata：`schema_version`、`tf`、`exchange`、`source`、`created_at`、`row_count`、`min_ts`、`max_ts`、`generator_version`。

分区：`tf=<1m|5m|15m|30m|1h|1d>/exchange=<X>/year=<YYYY>`。1m 一年一文件（约 52 万行、10–20 MB），日线整个历史一个文件。

### 3.2 ticks

| 列 | 类型 | 说明 |
|---|---|---|
| `ts` | INT64 | 交易所时间，UTC ns |
| `recv_ts` | INT64 | 本地接收时间，UTC ns |
| `symbol` | BYTE_ARRAY (dict) | |
| `last` | INT64 | 最新价 |
| `volume` | INT64 | 当日累计成交量 |
| `turnover` | INT64 | 当日累计成交额 |
| `open_interest` | INT64 | |
| `bid_px[5]` `bid_qty[5]` `ask_px[5]` `ask_qty[5]` | INT64 ×5 | 定长 LIST，缺失档位填 0 |
| `depth` | INT8 | 有效档数 0–5 |
| `seq` | INT64 | 交易所序号，无则 0 |
| `flags` | INT32 | 位标记：集合竞价/估算额/重连后首笔等 |

分区：`exchange=/symbol=/date=`（交易所本地日期）。分片 5 分钟或 65536 行。

> 五档用定长 LIST 而非 struct，是为了 Parquet 列裁剪与 DuckDB 查询简单；`bid_px[1]` 这种下标访问在 DuckDB 中可直接用 `list_extract`。

### 3.3 runs

```
runs/run_id=.../metrics.json     # 概要：起止、参数哈希、指标、数据快照 id
runs/run_id=.../equity.parquet   # ts, equity, cash, position_value, drawdown
runs/run_id=.../trades.parquet   # 成交明细
runs/run_id=.../orders.parquet   # 订单与状态迁移
runs/run_id=.../run.json         # RunManifest 完整副本
```

`run.json` 与 `metrics.json` 分离：前者是"输入与配置"，后者是"输出"。重跑时只读 `run.json`，指标可重算。

### 3.4 参考数据

- `instruments.parquet`：全量快照，含 `valid_from`、`valid_to`（SCD2），退市合约保留。
  列：`symbol, exchange, name, product, multiplier, tick_size(1e-8 定点), valid_from, valid_to`。
- `calendars.parquet`：列 `exchange, trade_date, is_trading_day, sessions_json, note`；
  `qft-cli calendar check --date YYYY-MM-DD` 查询，日历未覆盖的日期按非交易日处理。
- `corporate_actions.parquet`：列 `symbol, ex_date, kind(split|dividend), value(1e-8 定点), ratio, note`；
  `qft-cli action factor` 汇总截至指定日期的拆分因子与累计现金分红。
- `roll_schedule.parquet`：`continuous_symbol, date, from, to, ratio, method`（待实现）。

三张表均由 `qft-cli reference import --kind instruments|calendar|actions --file <csv>`
从 CSV 全量重建，写 staging 后原子替换；非法行（空键、乘数/报价单位非正、未知
`kind`）直接拒绝，不会提交半张表。

## 4. 写入路径

```cpp
// storage/parquet_writer.hpp
class ParquetWriter {
public:
  ParquetWriter(DuckDB& db, std::filesystem::path target, SchemaId schema);
  Result<void> append(std::span<const Row> rows);   // 进内存 buffer
  Result<void> flush();                             // 落盘为分片
  Result<void> close();                             // 封口 + fsync + rename
};
```

流程（以 ticks 为例）：

1. 行先写入 DuckDB 的 `TEMP TABLE buffer`（`Appender` 批量插入，比逐行 `INSERT` 快一个数量级）。
2. 达到 65536 行或 5 分钟，执行：
   ```sql
   COPY (SELECT * FROM buffer ORDER BY ts, seq)
   TO 'part-000123.tmp.parquet' (FORMAT PARQUET, COMPRESSION ZSTD, ROW_GROUP_SIZE 122880);
   ```
3. `fsync` 文件 → `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` 原子改名为正式文件。
4. `TRUNCATE buffer`，写一条 `data_manifest` 记录（文件路径、行数、min/max ts、xxh3 哈希）。

约束：

- **每个数据集同一时刻只允许一个写者**：启动时对 `data_root/.lock` 加独占锁，第二个进程直接拒绝写入（可只读打开）。
- 分片文件一旦封口**永不修改**；补数生成新分片，查询时按 `ts` 去重（后写入的优先，见 §7）。
- 磁盘剩余空间 < 5 GB 时停止录制并弹窗；< 1 GB 时连回测结果都不写，只保留日志。
- 写失败（磁盘满、权限）必须让 UI 可见，不能静默吞掉。

## 5. 读取路径

DuckDB 以视图方式挂载数据湖，启动时执行一次：

```sql
CREATE VIEW bars_1m AS
  SELECT * FROM read_parquet('data/bars/tf=1m/**/*.parquet', hive_partitioning=1);
CREATE VIEW ticks AS
  SELECT * FROM read_parquet('data/ticks/**/*.parquet', hive_partitioning=1);
```

查询在专用线程执行（DuckDB 连接非线程安全，一连接一线程或连接池）：

```sql
-- 图表：最近 30 天 1m
SELECT ts, open, high, low, close, volume
FROM bars_1m
WHERE symbol = ? AND ts BETWEEN ? AND ?
ORDER BY ts;

-- 回测：某合约全历史
SELECT * FROM bars_1m WHERE symbol = ? ORDER BY ts;

-- 数据健康：每日 bar 数
SELECT symbol, CAST(ts / 86400000000000 AS BIGINT) AS day, COUNT(*)
FROM bars_1m GROUP BY 1, 2 HAVING COUNT(*) < 200;
```

性能预算：

| 查询 | 目标 |
|---|---|
| 单合约 1 年 1m（52 万行）全量 | < 300 ms |
| 单合约 30 天 1m | < 30 ms |
| 全市场某日 tick 扫描（10 GB） | < 5 s（列裁剪 + 分区裁剪后） |
| 回测加载 10 合约 × 5 年 1m | < 2 s |

配置：`SET memory_limit='2GB'; SET threads=4;` 连接建立时设置；`PRAGMA enable_object_cache=true` 缓存 Parquet footer。

已落地到 `qft_storage` 的接口：

| 接口 | 用途 |
|---|---|
| `list_bar_timeframes(data_root, exchange)` | 列出数据湖中真正有 parquet 的周期，供 UI 下拉填充 |
| `load_recent_bars(options)` | 取最近 N 根；`before_ns > 0` 时取该时间点之前的一页（向前翻页） |
| `load_aggregated_bars(options)` | 从 1m 按 `floor(ts / 周期)` 聚合 5m/15m/1h：open 最早、close 最新、high/low 极值、volume/turnover 求和 |

多周期不落盘，查询时现算，避免 1m 与派生周期两套数据对不上。DuckDB 连接非线程安全，
每次调用各自创建连接；UI 侧通过线程池调用，回调回主线程更新控件。

## 6. SQLite 工作区

```sql
CREATE TABLE schema_info (version INTEGER NOT NULL);

CREATE TABLE workspace (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL,
  layout_json TEXT NOT NULL,          -- 停靠布局
  symbol TEXT, timeframe TEXT,        -- 恢复上次视图
  updated_at INTEGER NOT NULL);

CREATE TABLE watchlist (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, sort_order INTEGER NOT NULL);
CREATE TABLE watchlist_item (
  watchlist_id INTEGER REFERENCES watchlist(id),
  symbol TEXT NOT NULL, sort_order INTEGER, note TEXT,
  PRIMARY KEY (watchlist_id, symbol));

CREATE TABLE setting (key TEXT PRIMARY KEY, value TEXT NOT NULL, updated_at INTEGER);

CREATE TABLE run_index (
  run_id TEXT PRIMARY KEY, strategy_id TEXT, symbol TEXT, timeframe TEXT,
  started_at INTEGER, finished_at INTEGER, snapshot_id TEXT,
  metrics_json TEXT, status TEXT);

CREATE TABLE strategy (
  id TEXT PRIMARY KEY, name TEXT, path TEXT, params_json TEXT, updated_at INTEGER);

CREATE TABLE note (
  id INTEGER PRIMARY KEY, run_id TEXT, body TEXT, created_at INTEGER);
```

- 迁移：`user_version` 递增 + 顺序脚本（`storage/migrations/0001_init.sql`），启动时自动执行，失败则回滚事务并拒绝启动。
- SQLite 用 WAL 模式，`synchronous=NORMAL`；工作区损坏可重建（数据湖不受影响）。
- 凭据**不存 SQLite 明文**，只存引用（见 [技术栈](../engineering/tech-stack.md) 的日志与凭据一节）。

## 7. 数据集快照与可复现性

回测可复现的前提：**输入确定**。每次回测创建快照：

```json
{
  "snapshot_id": "snap-0007",
  "created_at": "2026-12-03T14:25:30Z",
  "bars": [
    {"path": "bars/tf=1m/exchange=SHFE/year=2025/part-000031.parquet",
     "rows": 512340, "min_ts": ..., "max_ts": ..., "xxh3": "9f2c..."}
  ],
  "reference": {"instruments": {"xxh3": "..."}, "calendars": {"xxh3": "..."}},
  "schema_version": 3
}
```

- `snapshot_id` = 规范化 JSON 的 SHA-256 前 12 位，内容寻址：同样的输入必然得到同样的 id。
- 生成代价：首次对全部文件算 xxh3（100 GB 约 1–2 分钟），之后仅对**新增文件**计算，其余从缓存（`snapshots/file_hashes.json`，键为 `path+size+mtime`）复用。文件被外部修改而 mtime 未变的情况极少，可接受。
- 回测启动时：若指定的快照不存在 → 重建并记录"输入已变化"；若存在但文件缺失/哈希不符 → **拒绝运行**，让用户显式选择"接受变化"。
- `run.json` 里同时存 `snapshot_id` 与每个文件的哈希，双保险。

## 8. 导入与导出

CLI（`qft-cli`）承担批量操作，UI 只调用同一库：

```
qft-cli import csv    --file bars.csv --tf 1m --exchange SHFE   # symbol 取自 CSV 列
qft-cli import parquet --file other_bars.parquet --tf 1m --exchange SHFE
qft-cli reference import --kind instruments --file instruments.csv
qft-cli reference import --kind calendar    --file calendar.csv [--force]
qft-cli reference import --kind actions     --file actions.csv
qft-cli reference show   --kind instruments --data-dir D:\qfterm-data
qft-cli calendar check --date 2026-01-05 --exchange SHFE [--strict]
qft-cli action factor --symbol rb2601 --as-of 2026-03-01
qft-cli export        --dataset bars --tf 1m --symbol rb2601 --from 2026-01-01 --to 2026-12-31 --out rb2601.parquet
qft-cli snapshot      --data-dir D:\qfterm-data
```

导入规则：

- CSV 必须带表头，列名映射可配置；时间列支持 `yyyy-MM-dd HH:mm:ss`、epoch ms/ns、ISO8601。
- 导入是**幂等**的：按 `(symbol, ts)` 去重，既去文件内重复，也与目标分区已有数据做
  anti-join；同一文件重复导入不会增加行数，重复行数计入报告，不静默覆盖。
- CSV 价格列是 1e-8 定点整数：`3500.5` 必须写成 `350050000000`；报错时给出该样例。
- `import parquet` 显式按 bars schema 选列，忽略源文件的 Hive 分区列；`export` 也只写
  schema 内的 12 列，因此导出文件拷回数据湖不会造成重复 bar。导入时先按 `(symbol, ts)`
  做源文件内去重，再与目标分区已有数据做 anti-join。
- 质量报告里的 `gap_violations` 只统计相邻 `ts` 的物理间隔，午休、夜盘断开和周末都会
  计入；在交易日历落地前它只是报告指标，不参与 `ok()` / CLI 退出码判定。乱序在导入时
  由 `ORDER BY ts` 规范化，入库后的报告不再判定乱序。
- `reference import` 默认拒绝只有表头的空 CSV，避免误清空已有快照；确需清空传 `--force`。
- `calendar check` 区分“交易日 / 非交易日 / 日历未覆盖”三态；`--strict` 在未覆盖时退出码 3。
- 大批量导入前预估行数与磁盘占用，超阈值要求 `--yes`。
- 导入完成后自动跑质量检查（[行情 §11](market-data.md#11-数据质量检查)），失败则输出错误报告且**不提交**（写临时分区，通过后 rename）。

## 9. 压缩、归档与清理

| 操作 | 触发 | 规则 |
|---|---|---|
| 小文件合并 | 每日凌晨或手动 | 同分区内 < 5 MB 的分片合并；合并后校验行数与哈希 |
| tick 冷归档 | 超过 2 年 | 移动到 `<archive_root>`，保留 `archive_index.parquet`；查询时自动挂载 |
| 运行结果清理 | 用户显式 | 默认保留全部；提供"保留最近 N 次/按策略保留" |
| 日志轮转 | 每日 | 保留 30 天，压缩为 `.zst` |
| 临时文件 | 启动时 | 删除 `*.tmp.parquet`，记录警告 |

不做自动删除原始 tick 数据。空间不够时提示用户归档，而不是悄悄删。

## 10. 备份与恢复

- `backup`：打包 `data/`（除 `logs/`、`*.tmp`）+ `workspace.db`，生成 zip 与 `manifest.json`（含每个文件哈希）。
- `restore`：校验 manifest → 解压到新目录 → 校验哈希 → 切换 `data_root` 设置。**不覆盖**现有数据，避免半途失败毁掉两份。
- 建议节奏：每周一次全量备份到外置盘；重大改动（升级 schema、批量导入）前手动备份。
- 恢复演练：每季度用备份跑一次基准回测，结果哈希应与原运行一致。

## 11. 规模与退出路径

| 数据量 | 方案 | 说明 |
|---|---|---|
| < 500 GB | 当前方案（Parquet + DuckDB） | 单机足够 |
| 0.5–2 TB | 按年分区 + 归档盘 + DuckDB | 查询仍可接受，注意 footer 缓存 |
| > 2 TB 或多人共享 | 引入 DuckDB + 对象存储 / ClickHouse | 需要重写 `DatasetReader` 实现，接口不变 |

`DatasetReader` 是端口，DuckDB 只是默认实现；升级时替换实现，不影响引擎与 UI。

## 12. 失败模式

| 失败 | 检测 | 处理 |
|---|---|---|
| 磁盘满 | 写入返回错误 / 预检查 | 停止录制、保留已封口分片、UI 红色告警 |
| 分片损坏 | 读取时 Parquet 校验失败 | 标记该文件 `corrupt`，跳过并在报告列出；不阻塞其他数据 |
| DuckDB 崩溃 | 进程退出 | 重启后重放未封口 buffer（丢失 ≤ 5 分钟），记录 `recording_lost` |
| 快照文件缺失 | 回测前校验 | 拒绝运行，提示重建快照 |
| SQLite 损坏 | `PRAGMA integrity_check` | 重命名为 `.corrupt`，新建空库，提示用户恢复备份 |
| 并发写 | 锁文件 | 第二个实例只读，UI 明示 |

---

> 返回 [文档索引](../README.md)
