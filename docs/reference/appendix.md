# 附录

> 状态：设计基线 v0.1 · 速查、配置示例、术语、待定项。开发时先翻这里，再翻正文。

## A. 术语表

| 中文 | 英文 / 代码 | 说明 |
|---|---|---|
| 合约 | instrument / symbol | 可交易标的，`rb2601`、`BTCUSDT` |
| 主力连续 | continuous contract | 按持仓量/成交量拼接的连续序列 |
| 换月 | roll | 从近月合约切换到远月 |
| 结算价 | settlement price | 期货每日盯市基准，≠ 收盘价 |
| 保证金 | margin | 期货持仓占用的资金 |
| 强平 | forced liquidation | 保证金不足时被强制平仓 |
| 平今/平昨 | close today / close yesterday | 上期所区分当日与历史持仓 |
| 报单引用 | OrderRef | CTP 本地订单编号 |
| 交易日 | trading day | 夜盘归属下一交易日 |
| 集合竞价 | call auction | 开盘前集中撮合 |
| 涨跌停 | price limit | 当日价格上下限 |
| 滑点 | slippage | 预期价与实际成交价之差 |
| 冲击成本 | market impact | 大单对价格的推动 |
| 未来函数 | lookahead bias | 使用了当时不可得的信息 |
| 样本外 | out-of-sample | 未参与参数优化的数据 |
| 前复权/后复权 | forward/backward adjust | 以最新/最早价格为基准调整 |
| 快照 | snapshot | 引擎周期性输出的 UI 只读视图 |
| 数据湖 | data lake | 本项目的 Parquet 文件集合 |
| 黄金测试 | golden test | 固定输入 → 固定输出哈希的回归测试 |

## B. 配置示例（`config/qfterm.toml`）

```toml
[app]
name = "qfterm"
locale = "zh_CN"
theme = "dark"
density = "standard"          # compact | standard | comfortable

[data]
root = "D:/qfterm-data"       # 行情与回测结果
workspace = "D:/qfterm-data/workspace.db"
record_depth = 5               # 录制档数 1..5
retention_days = 30            # 普通日志保留天数

[engine]
snapshot_hz = 30
queue_capacity = 65536
max_strategies = 8

[feed.ctp]
enabled = false
front = "tcp://180.168.146.187:10131"
broker_id = "9999"
user_id = "000000"
password_ref = "cred://ctp/password"   # 凭据管理器引用，不存明文
flow_path = "D:/qfterm-data/ctp-flow"
reconnect_max = 10

[feed.binance]
enabled = true
ws_public = "wss://fstream.binance.com/public/ws"
rest = "https://fapi.binance.com"
symbols = ["BTCUSDT", "ETHUSDT"]
depth_levels = 5

[broker]
mode = "paper"                 # backtest | paper | live
live_enabled = false           # 双重开关：mode=live 且此项为 true 才允许实盘
max_order_notional = "50000"   # 元/USDT
confirm_live_orders = true

[risk]
max_position_per_instrument = 10
max_leverage = 3.0
max_daily_loss_pct = 0.05
max_drawdown_pct = 0.10
max_order_rate_per_sec = 10
price_band_pct = 0.05
halt_on_reconcile_mismatch = true

[backtest]
default_initial_cash = "1000000"
commission_rate = "0.00025"
min_commission = "5"
stamp_duty = "0.0005"
slippage_bps = 2
participation_rate = 0.10
annualization = 252

[ui.chart]
backend = "opengl"             # opengl | raster
max_bars = 2000000
lod_threshold = 2000
fps_limit = 60

[logging]
level = "info"
dir = "D:/qfterm-data/logs"
audit = true
```

规则：

- 所有键有默认值，缺省即可运行；未知键报错（防拼写错误）。
- 路径用正斜杠或双反斜杠；相对路径相对于配置文件所在目录。
- 凭据只写 `cred://` 引用，真实值存 Windows Credential Manager。
- 环境变量覆盖：`QFT_<SECTION>_<KEY>`，如 `QFT_BROKER_MODE=paper`。

## C. 命令行速查

```powershell
# 构建
cmake --preset release
cmake --build --preset release
ctest --preset release

# 数据
qft-cli import csv --file bars.csv --tf 1m --symbol rb2601 --exchange SHFE
qft-cli verify --dataset ticks --date 2026-12-03
qft-cli export --dataset bars --tf 1m --symbol rb2601 --from 2026-01-01 --to 2026-12-31 --out rb2601.parquet
qft-cli snapshot --create --name baseline-2026
qft-cli backup --out D:\backup\qfterm-20261203.zip

# 回测
qft-cli backtest --strategy ma_cross --symbol rb2601 --tf 1m \
  --from 2023-01-01 --to 2025-12-31 --params fast=5,slow=20 --out runs/

# 运维
qft-cli config check
qft-cli verify --dataset all
qft-cli reconcile --date 2026-12-03
```

## D. 文件与目录速查

| 路径 | 内容 |
|---|---|
| `data/bars/tf=/exchange=/year=/` | K 线 |
| `data/ticks/exchange=/symbol=/date=/` | Tick |
| `data/runs/run_id=/` | 回测结果 |
| `data/reference/` | 合约、日历、除权、换月 |
| `data/snapshots/` | 数据集快照 |
| `data/gaps/` | 行情缺口记录（JSONL，按数据源分目录） |
| `data/logs/` | 普通日志 + 审计日志 |
| `data/workspace.db` | 布局、自选、设置、运行索引 |
| `config/qfterm.toml` | 主配置 |

## E. 错误码

完整表见 [领域模型 §10](../architecture/domain-model.md)。常用：

| 码 | 含义 | 处理 |
|---|---|---|
| 1001 | 配置解析失败 | 提示行号，拒绝启动 |
| 1002 | 数据目录不可写 | 提示改路径/权限 |
| 2001 | 合约不存在 | 检查代码/刷新参考数据 |
| 2002 | 合约已退市 | 禁止下单 |
| 2003 | 价格未对齐 tick_size | 拒单 |
| 3001 | 行情连接失败 | 重连 + 状态栏 |
| 3002 | 行情缺口 | 标记，图表灰带 |
| 4001 | 资金不足 | 拒单 |
| 4002 | 超过持仓限额 | 拒单 |
| 4003 | 价格偏离过大 | 拒单（胖手指） |
| 4004 | 非交易时段 | 拒单 |
| 5001 | 订单不存在 | 撤单失败提示 |
| 5002 | 订单已成交/已撤 | 幂等返回 |
| 6001 | 风控熔断 | 停止开仓/平仓 |
| 7001 | 对账不一致 | 禁止开仓，弹窗 |
| 8001 | 数据文件损坏 | 跳过并报告 |
| 9001 | 内部断言失败 | 记录并安全退出 |

## F. 常见问题

**Q：为什么不直接用现成的量化平台（vn.py、Backtrader）？**
A：学习目标 + 深度定制（自绘图表、确定性回测、实盘/回测同构）。vn.py 可作为 CTP 适配的参考实现。

**Q：为什么不支持股票？**
A：v1 锁定期货 + 加密合约，股票规则（T+1、涨跌停、除权、Level-2）差异大，避免范围蔓延。端口已留，后续可加。

**Q：一个人做得完吗？**
A：M0–M3（约 20 周）就能得到一个"能看图、能回测"的终端，已经有用。M4–M6 是进阶，可按需止步于模拟盘。

**Q：数据从哪来？**
A：自有录制、公开数据源、券商/交易所授权数据。仓库不含数据文件。

**Q：为什么不用 Python 写策略？**
A：见 [ADR-012](adr.md)。增量编译 < 5 秒，C++ 迭代并不慢。

**Q：图表为什么不用 TradingView 的库？**
A：轻量图表库（Lightweight Charts）是 Web 技术，需要 WebEngine；且许可与定制受限。

**Q：Windows 之外能跑吗？**
A：CMake 与核心库跨平台；Qt 跨平台；CTP 有 Linux 版；但 v1 只保证 Windows，其他平台不测试。

## G. 设计评审清单

在开始编码前，逐条确认（有异议就改文档，不要带着疑问写代码）：

- [ ] 项目边界清楚：v1 做什么、不做什么（[愿景 §5](../overview/vision.md)）
- [ ] 每条需求可验收，有里程碑归属（[需求](../overview/requirements.md)）
- [ ] 依赖方向单一，无循环（[架构 §3](../architecture/architecture.md)）
- [ ] 线程模型与队列背压明确（[架构 §4](../architecture/architecture.md)）
- [ ] 版本全部锁定，许可全部合规（[技术栈](../engineering/tech-stack.md)）
- [ ] 领域类型不可变式、恒等式可断言（[领域模型](../architecture/domain-model.md)）
- [ ] 行情归一化规则覆盖夜盘/集合竞价/缺口（[行情](../subsystems/market-data.md)）
- [ ] 存储可复现、快照可校验（[存储](../subsystems/storage.md)）
- [ ] 回测无未来函数、撮合保守（[回测](../subsystems/backtest.md)）
- [ ] 风控在路径上、不可绕过（[执行与风控](../subsystems/execution-risk.md)）
- [ ] 图表性能有量化目标与回退方案（[界面](../subsystems/ui.md)）
- [ ] 策略接口回测/实盘一致（[策略 SDK](../subsystems/strategy-sdk.md)）
- [ ] CI、测试、发布路径明确（[工程规范](../engineering/engineering.md)）
- [ ] 里程碑有可演示产物与决策点（[路线图](../overview/roadmap.md)）
- [ ] 重大取舍有 ADR（[ADR](adr.md)）

## H. 待定项（需要在开发中决策）

| # | 问题 | 影响 | 建议时点 |
|---|---|---|---|
| O-1 | CTP 用哪家期货公司的仿真环境 | M4/M6 进度 | M3 结束前 |
| O-2 | 是否支持股票（T+1、除权、Level-2） | 范围、工作量 +30% | v1 之后 |
| O-3 | 图表 GL 后端在集显上的实测帧率 | 是否降级到 50 万根 | M2 中 |
| O-4 | 是否引入 Python 策略层 | 部署复杂度 | v1.1 评估 |
| O-5 | 是否做安装包与代码签名 | 分发信任度 | M6 后 |
| O-6 | 多账户/多策略资金分配 | 架构改动大 | v2 |
| O-7 | 是否接期权（定价、希腊字母） | 领域模型扩展 | v2 |

## I. 参考链接

- Qt 6 文档：https://doc.qt.io/qt-6/
- Qt 许可：https://www.qt.io/licensing/open-source-lgpl-obligations
- CMake：https://cmake.org/documentation/
- vcpkg：https://learn.microsoft.com/vcpkg/
- DuckDB：https://duckdb.org/docs/
- Parquet：https://parquet.apache.org/docs/
- CTP 接口文档（openctp 镜像）：https://github.com/openctp/openctp
- Binance USDⓈ-M API：https://developers.binance.com/docs/derivatives/usds-margined-futures
- 上期所交易规则：https://www.shfe.com.cn/
- 中金所交易规则：http://www.cffex.com.cn/
- TA-Lib：https://ta-lib.org/

## J. 版本历史

| 版本 | 日期 | 变更 |
|---|---|---|
| 0.1 | 2026-12-03 | 初版：14 篇文档 + 14 条 ADR |

---

> 返回 [文档索引](../README.md)
