# 交易执行与风控

> 状态：设计基线 v0.1 · 实盘代码的第一原则：**假设每一条网络消息都会丢、会重、会迟到**。
>
> CTP 交易侧的账户快照口径与 SimNow 四步联调操作见
> [`docs/engineering/simnow-runbook.md`](../engineering/simnow-runbook.md)：
> 权益/可用/保证金/持仓来自柜台查询，手填参数只允许用于 sim 模式。

## 1. 执行链路

```mermaid
flowchart LR
  S[Strategy] -->|OrderRequest| RE[RiskEngine<br/>事前检查]
  RE -->|通过| OMS[OrderManager<br/>状态机]
  RE -->|拒绝| N[Notify UI]
  OMS -->|send| B[BrokerPort]
  B --> CTP[CTP Trader]
  B --> BIN[Binance REST]
  CTP -->|OnRtnOrder/OnRtnTrade| OMS
  BIN -->|executionReport| OMS
  OMS --> P[Portfolio]
  OMS -->|OrderUpdate/Fill| S
  OMS --> AUDIT[AuditLog]
```

- 引擎线程：策略 → 风控 → OMS（全部在引擎线程，避免锁）。
- Broker 适配器：自有 IO 线程，通过有界队列与引擎通信。
- 任何一层阻塞都不能阻塞引擎线程；队列满时**拒绝新订单**并告警，而不是静默丢弃。

## 2. BrokerPort

```cpp
class BrokerPort {
public:
  virtual Result<void> start() = 0;
  virtual void stop() noexcept = 0;
  virtual Result<void> send_order(const OrderRequest&) = 0;   // 返回本地受理结果，不代表成交
  virtual Result<void> cancel_order(ClientOrderId) = 0;
  virtual Result<void> query_positions() = 0;                 // 启动/对账时用
  virtual void set_sink(ExecutionSink*) = 0;
  [[nodiscard]] virtual BrokerState state() const noexcept = 0;
};
```

`send_order` 必须**幂等**：同一个 `ClientOrderId` 重复提交，适配器返回"已存在"而不是重复下单。

CTP 实现见 `libs/trade_ctp`（[ADR-030/032](../reference/adr.md)）：核心只做**报单字段翻译 + OrderRef 重绑定 + 回报去重**，把 `OnRtnOrder/OnRtnTrade` 翻成 `domain::OrderEventData` 后交给 OMS 的 `apply_event`，**不自带状态机**。关键语义：`OnRtnOrder.VolumeTraded` 是累计量（翻成 `AckFillEvent`），`OnRtnTrade.Volume` 是本次增量（在 `OrderBinding` 里按 `TradeID` 去重后累加再翻成 `FillEvent`）；`OrderSubmitStatus=InsertRejected` 才是拒单权威信号。`OnRtnOrder` 的 `LimitPrice` 是委托价，翻译出的 `AckFillEvent.price` 必须为 0，domain 遇到 0 只推进累计量、不更新均价；均价只由 `OnRtnTrade` / `ReqQryTrade` 的成交价决定。合约代码必须由 `InstrumentRegistry` 提供，不能拿内部 `InstrumentId` 当交易所代码。真实 `TraderApi` 会话层已按 6.7.11 实现认证链，但**尚未做 SimNow 实盘联调**，本模块不可称为"已接通实盘 CTP"。

## 3. CTP 交易适配器

### 3.1 启动流程

```
CreateFtdcTraderApi(flow_path)
  → RegisterFront(tcp://...)
  → RegisterSpi
  → Init()
  → OnFrontConnected
  → ReqAuthenticate( AuthCode, AppID )        // 期货公司要求
  → OnRspAuthenticate
  → ReqUserLogin( BrokerID, UserID, Password )
  → OnRspUserLogin                           // 拿 FrontID, SessionID, MaxOrderRef
  → ReqSettlementInfoConfirm                 // 确认上一交易日结算单
  → ReqQryInstrument (可选，用本地缓存更快)
  → ReqQryTradingAccount / ReqQryInvestorPosition  // 对账
  → 就绪
```

- `flow_path` 必须是**每个进程唯一**的目录，否则多个实例互相踩。
- 断线重连后：重新认证/登录/确认结算单/查询持仓，然后才允许新单。
- `OnRspUserLogin` 返回的 `MaxOrderRef` 是当日已用最大报单引用，本地 `OrderRef` 必须从它之后继续，**不能从 0 开始**。
- 交易日切换（`OnRspUserLogin` 或 `OnRtnTradingNotice`）：重置 `OrderRef`、清理昨仓/今仓标记、重新查询持仓。

### 3.2 报单

```cpp
CThostFtdcInputOrderField f{};
std::strncpy(f.BrokerID, cfg.broker_id, ...);
std::strncpy(f.InvestorID, cfg.user_id, ...);
std::strncpy(f.InstrumentID, symbol.ctp_code(), ...);
f.Direction = side == Side::Buy ? THOST_FTDC_D_Buy : THOST_FTDC_D_Sell;
f.CombOffsetFlag[0] = offset_flag(order.offset);   // 开/平/平今
f.CombHedgeFlag[0]  = THOST_FTDC_HF_Speculation;
f.OrderPriceType    = limit ? THOST_FTDC_OPT_LimitPrice : THOST_FTDC_OPT_AnyPrice;
f.LimitPrice        = price.to_double();
f.VolumeTotalOriginal = qty;
f.TimeCondition     = THOST_FTDC_TC_GFD;
f.VolumeCondition   = THOST_FTDC_VC_AV;
f.MinVolume         = 1;
f.ContingentCondition = THOST_FTDC_CC_Immediately;
f.ForceCloseReason  = THOST_FTDC_FCC_NotForceClose;
f.IsAutoSuspend     = 0;
f.UserForceClose    = 0;
std::strncpy(f.OrderRef, next_order_ref(), ...);
```

- 上期所区分平今/平昨：`THOST_FTDC_OF_CloseToday='3'` / `THOST_FTDC_OF_CloseYesterday='4'`；`'2'` 是强平，绝不能当平今。其他交易所用 `Close='1'`。`Offset::Auto` 不是协议值：由 OMS 按持仓拆分后指定，翻译层遇 Auto 直接报错（ADR-031）。
- 所有 CTP 常量集中在 `libs/trade_ctp/include/qft/trade_ctp/ctp_fields.hpp` 的 `ctp_const` 表，来源为 CTP 6.7.11 `ThostFtdcUserApiDataType.h`；`TradeCtpProtocolGolden` 逐条对拍。日历/有效期注意：`LimitPrice='2'`、`AnyPrice='1'`、`GFD='3'`、`GTC='5'`、`IOC='1'`、FOK=`IOC+CV('3')`。
- 报单引用 `OrderRef` 是本地字符串，配合 `FrontID`+`SessionID` 唯一标识一笔单；`OrderSysID` 是交易所编号，成交回报用它关联。
- 流控：CTP 对报单/查询有每秒限制（通常查询 1 次/秒）。适配器内置令牌桶，超限排队，**不要**在回调里直接查询。
- 错误处理：`OnRspOrderInsert` / `OnErrRtnOrderInsert` 返回错误码；`OnRtnOrder` 的 `OrderStatus` 是权威状态；`OnRtnTrade` 是成交。
- 编码：所有 `char*` 错误信息是 GBK，转 UTF-8 后落日志。

**离线闭环**：`qft-trade --feed sim --db data/orders.db` 用固定种子剧本跑「下单 → 回报 → 审计落库」；再次执行同一命令，空 OMS 从 SQLite 按 `event_seq` 重放并与快照逐字段比对后打印终态。该模式不连接柜台，不能替代真实联调。

**CTP 会话与审计闭环**：`--feed ctp` 在 `QFT_BUILD_TRADE_CTP_SDK=ON` 时走真实 SDK 或 CI 桩：先由 `OnFrontConnected` 触发 `ReqAuthenticate`，认证成功才 `ReqUserLogin`，登录成功才 `ReqSettlementInfoConfirm`，收到该应答成功才算 ready。断线即撤销 ready 并告警，CTP 前置由 SDK 自动重连，会话层按退避重走认证链，不在回调里二次 `Init`。入口必须先过 `RiskGate::check`（合约乘数由 `--multiplier` 从合约表带入），再 `Submit/Sent → ReqOrderInsert → Ack/AckFill/Fill → SQLite`，等终态或超时失败；支持 `--cancel-after-ms` 撤单与重启 `ReqQryOrder/ReqQryTrade` 对账。合约、价格、权益、可用、最新价、乘数都必须显式传入，不再用过期合约 rb2601/3500 的假默认值。`release-ctp` preset 用仓库内桩编译并测试这条路径（含成交/撤单/重启/断线重登录）。桩按官方 6.7.11 校验协议顺序与撤单 `ActionFlag='0'`（`'3'` 是改单），并能注入 `OrderSubmitStatus='4'` 真拒单与部分成交；协议常量 golden 在设置 `QFT_CTP_HEADER_DIR` 时逐条对拍厂商头（ADR-033）。`OnRtnOrder` 的零价累计量只推进 `filled`，均价只由 `OnRtnTrade`/查成交补齐；定价进度是显式单调的 `priced_qty`（只增不减，`cumulative <= priced_qty` 的旧回报直接忽略），快照持久化该列供重启恢复，回放旧成交不会把均价撑漂（ADR-034）。但**桩测试不等于 SimNow 联调**：当前本机缺 `thosttraderapi_se.lib`，实盘认证、开/平今/平昨、真实断线恢复仍待权限恢复后实测（ADR-030/031/032/033）。

### 3.3 撤单与查询

- 撤单用 `ReqOrderAction`，需要原单的 `FrontID/SessionID/OrderRef` 或 `OrderSysID`，二者都存。
- 撤单失败常见：已成交、已撤、报单引用错误、非交易时段。
- 持仓查询 `ReqQryInvestorPosition` 返回逐合约逐方向（多头/空头）逐日期（今仓/昨仓）；汇总后与本地持仓对账。
- 资金查询 `ReqQryTradingAccount`：`Available`、`CurrMargin`、`Balance`。

### 3.4 结算单确认

- 每个交易日首次登录必须确认上一日结算单，否则无法交易。
- 结算单内容（`ReqQrySettlementInfo`）保存到 `data/settlements/{date}.txt`，用于对账与税务核对。
- 确认失败（如结算单未生成）时提示用户，**不要**循环重试。

## 4. Binance 交易适配器

- REST：`POST /fapi/v1/order`，参数 `symbol, side, type, quantity, price, timeInForce, newClientOrderId, timestamp, recvWindow`，签名 `HMAC-SHA256(secret, query)`，`X-MBX-APIKEY` 头。
- 用户数据流：`POST /fapi/v1/listenKey` 获取 `listenKey`，连接 `wss://fstream.binance.com/private/ws/<listenKey>`；每 30 分钟 `PUT` 续期（60 分钟过期）。
- 订单更新事件 `ORDER_TRADE_UPDATE`：`c`（clientOrderId）、`X`（状态）、`z`（累计成交量）、`ap`（均价）、`T`（成交时间）。
- 账户更新 `ACCOUNT_UPDATE`：持仓与余额；用于对账。
- 限频：`X-MBX-USED-WEIGHT-1M` 响应头，接近上限时降速；下单权重较高，避免高频撤改。
- 精度：数量/价格按 `exchangeInfo` 的 `stepSize`/`tickSize` 截断（不是四舍五入），否则报 `-1111` 精度错误。
- 测试网：`https://testnet.binancefuture.com`，API key 独立；**模拟盘必须先用测试网**。

## 5. 订单管理（OMS）

- 本地状态机与交易所状态机不完全一致（见 [领域模型 §6](../architecture/domain-model.md)）。OMS 以**交易所回报**为准，本地状态是投影。
- 每个 `ClientOrderId` 全局唯一：`{strategy_id}-{yyyymmdd}-{seq}`，长度 ≤ 36；重启后从 `run.json` 恢复 `seq`。
- 订单超时：`Submitted` 超过 3 秒未收到 `Accepted` → 查询/告警；`PendingCancel` 超过 3 秒 → 查询。
- 部分成交：累计成交量只增不减；若收到减小，视为异常并熔断。
- 重启恢复：启动时 `query_open_orders` + `query_positions`，与本地状态合并；无法确认的订单标记 `Unknown` 并告警，**不允许**盲目重发。

## 6. 风控引擎

### 6.1 事前检查（每单）

| 检查 | 规则（默认） | 违反动作 |
|---|---|---|
| 实盘开关 | 全局开关关闭时只允许模拟 | 拒单 |
| 单笔名义金额 | **价 × 手数 × 合约乘数** ≤ 账户权益 × 20%（乘数由合约表带入，如 rb=10、i=100） | 拒单 |
| 单合约持仓 | ≤ 该合约限额（配置） | 拒单 |
| 总杠杆 | 期货保证金占用 ≤ 权益 × 80% | 拒单 |
| 价格偏离 | 限价与最新价偏离 > 5% | 拒单（防胖手指） |
| 单量 | ≤ 合约最大单笔（如 CTP 500 手） | 拒单 |
| 报单频率 | ≤ 10 笔/秒/账户 | 排队/拒单 |
| 重复单 | 同 `ClientOrderId` 已存在 | 拒绝 |
| 交易时段 | 非交易时段 | 拒单 |
| 可用资金 | 保证金 + 手续费 ≤ 可用 | 拒单 |
| 自成交 | 同账户反方向可成交价 | 拒单/改价 |

所有阈值来自 `RiskLimits` 配置，可按策略/账户覆盖；拒单必须产生 `RiskReject` 事件并可追溯原因码。

**M5 实现边界**：事前检查已落地为纯函数 `qft::domain::risk_gate::check(request, account_snapshot, limits) -> Allow | Reject{rule, reason}`（见 ADR-029）。名义金额统一按 **价 × 手数 × 合约乘数** 计算，乘数由调用方填入 `RiskRequest::qty_multiplier`（默认 1 仅适用于无乘数品种），两级乘法分别判溢出；漏乘会把 rb/i 的风险敞口低估 10~100 倍。它不做 IO、不持有连接、不读时钟，同一输入必得同一决策；金额比较走 core 的 1e-8 定点，不引入 double 累加。**拒单原因由调用方 OMS 投递 `RejectEvent{reason}` 写进 `order_events`**，风控本体不碰审计表；`Created --local_reject--> Rejected` 已在订单状态机实现，重放后 `Order::reject_reason` 可复原。表中"报单频率"用快照里的 `orders_in_window` 与 `max_orders_per_window` 表达，时间窗口由调用方维护。§6.2/§6.3 的事中监控与熔断尚未落地，不属于该纯函数。

### 6.2 事中监控（每个 tick / 每秒）

- 权益回撤：日内回撤 > 5% → 停止开仓；> 10% → 全部平仓并锁定。
- 保证金率：< 130% → 告警；< 110% → 自动减仓。
- 持仓集中度：单合约 > 权益 × 50% → 告警。
- 行情延迟：p99 > 5 秒 → 停止开仓。
- 连接状态：Broker 断线 → 停止开仓，恢复后需人工确认。
- 订单异常：拒单率 > 30%（近 5 分钟）→ 熔断。

### 6.3 熔断与急停

```cpp
enum class HaltReason { None, DailyLoss, Drawdown, MarginCall, FeedStale, BrokerDown, Manual, RiskBreach };
```

触发后：撤销全部挂单 → （可选）平掉全部持仓 → 停止策略调度 → 记录 `halt` 事件 → UI 红色横幅 + 声音。解除必须**人工**操作，并记录操作人（本机用户名）与时间。

### 6.4 风控不可绕过

- 风控在引擎线程内、下单路径上，**不是**可选的中间件。
- 策略无法直接持有 `BrokerPort`；只能通过 `StrategyContext::submit(order)`，该函数内部先过风控。
- 任何"临时放宽风控"的配置都需要修改配置文件 + 重启，不支持 UI 热改。

## 7. 审计日志

每个事件追加一行 JSONL：

```json
{"ts":"2026-12-03T09:30:01.123456789+08:00","run_id":"...","kind":"order","client_id":"ma-20261203-0007","symbol":"rb2601","side":"buy","qty":2,"price":"3521.0","status":"accepted","latency_us":842}
```

- 文件：`data/logs/audit-YYYYMMDD.jsonl`，只追加，不修改；每日轮转。
- 内容：订单、成交、撤单、风控拒绝、熔断、配置变更、登录/登出。
- 保留：至少 1 年；实盘账户建议 3 年。
- 敏感信息：不记录密码、API secret、完整 token；账户号脱敏（保留后 4 位）。

## 8. 延迟预算（实盘）

| 环节 | 预算 |
|---|---|
| 行情到达 → 策略决策 | < 5 ms（本地） |
| 决策 → 风控通过 | < 1 ms |
| 风控 → 适配器发出 | < 2 ms |
| 网络到柜台/交易所 | 5–50 ms（CTP 同城）、50–300 ms（Binance） |
| 回报 → 状态更新 → UI | < 16 ms（下一帧） |

端到端（行情到下单）目标 p99 < 100 ms（CTP）、< 500 ms（Binance）。不追求 HFT，追求"人类可感知的及时"。

## 9. 实盘安全清单（上线前逐项打勾）

- [ ] 模拟盘连续运行 ≥ 5 个交易日，无未解释的订单差异
- [ ] 断线重连测试：拔网线、杀进程、柜台重启
- [ ] 对账测试：本地持仓/资金与柜台完全一致
- [ ] 风控测试：每一条规则都有单测，且能触发
- [ ] 熔断测试：手动触发 → 撤单 → 平仓 → 解除
- [ ] 小资金实盘：1 手、单策略、观察 ≥ 20 个交易日
- [ ] 日志/审计可回放：任取一天，能还原每笔订单的完整链路
- [ ] 备份：`data/` 与 `workspace.db` 已备份

## 10. 对账

每日收盘后自动执行：

1. `ReqQryInvestorPosition` + `ReqQryTradingAccount`（CTP）或 `GET /fapi/v2/account` + `/positionRisk`（Binance）。
2. 与本地 `Portfolio` 逐合约对比：数量、均价、保证金、可用资金。
3. 差异 → 生成 `reconciliation-{date}.json`，UI 弹窗，**当日禁止新开仓**直到人工确认。
4. 差异原因分类：漏单、重复单、成交未回报、手续费差异、结算价差异。

---

> 返回 [文档索引](../README.md)
