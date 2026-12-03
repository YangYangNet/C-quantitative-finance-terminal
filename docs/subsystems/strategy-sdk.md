# 策略 SDK

> 状态：设计基线 v0.1 · 一份策略代码，回测、模拟、实盘**零修改**运行。

## 1. 设计原则

1. **C++ 优先**：策略与引擎同语言、同进程、同线程模型，无跨语言边界、无序列化开销。
2. **无隐藏状态**：策略只能通过 `StrategyContext` 与外界交互；不能直接读文件、发网络请求、拿系统时钟。
3. **可确定性**：给定相同输入序列，输出完全相同的订单序列。
4. **可测试**：策略可以在无引擎的情况下用合成数据单测。
5. **参数即契约**：参数在代码中声明 schema，UI 自动生成表单，回测/实盘共用。

v1 不引入 Python/Lua 脚本层。理由：跨语言调试成本、GIL/线程模型冲突、部署复杂；等核心稳定后再评估（见 [ADR-012](../reference/adr.md)）。

## 2. 接口

```cpp
// sdk/include/qft/strategy/strategy.hpp
namespace qft::strategy {

class Strategy {
public:
  virtual ~Strategy() = default;

  // 生命周期
  virtual void on_start(StrategyContext&) {}
  virtual void on_stop(StrategyContext&) {}

  // 行情
  virtual void on_bar(StrategyContext&, const Bar&) {}
  virtual void on_tick(StrategyContext&, const Tick&) {}

  // 交易回报
  virtual void on_fill(StrategyContext&, const Fill&) {}
  virtual void on_order_update(StrategyContext&, const OrderUpdate&) {}

  // 定时（每个交易日开盘前/收盘后/每分钟）
  virtual void on_timer(StrategyContext&, TimerEvent) {}

  // 参数 schema（UI 据此生成表单、校验、序列化）
  [[nodiscard]] virtual ParamSchema params() const { return {}; }

  // 实盘重启时保存/恢复内部状态（可选）
  virtual void save_state(StateWriter&) const {}
  virtual void load_state(StateReader&) {}
};

} // namespace qft::strategy
```

注册：

```cpp
QFT_REGISTER_STRATEGY("ma_cross", MaCrossStrategy)
```

宏展开为静态注册表项（`id → factory`），`qfterm` 启动时枚举并显示在策略面板。

## 3. StrategyContext

```cpp
class StrategyContext {
public:
  // 时间（回测=逻辑时间，实盘=系统时间；策略不得直接调用 std::chrono）
  [[nodiscard]] Timestamp now() const;
  [[nodiscard]] TradingDay trading_day() const;

  // 下单：内部先过风控；返回本地受理结果
  Result<ClientOrderId> submit(const OrderRequest&);
  Result<void> cancel(ClientOrderId);
  Result<void> cancel_all(std::optional<InstrumentId> = std::nullopt);

  // 查询（只读快照，引擎线程内有效）
  [[nodiscard]] const Position* position(InstrumentId) const;
  [[nodiscard]] const Account& account() const;
  [[nodiscard]] const Instrument& instrument(InstrumentId) const;

  // 历史数据：返回最近 n 根已封口 bar（含当前 bar 之前）
  [[nodiscard]] std::span<const Bar> history(InstrumentId, Timeframe, size_t n) const;

  // 参数（已按 schema 校验）
  [[nodiscard]] Decimal param_decimal(std::string_view key) const;
  [[nodiscard]] int64_t param_int(std::string_view key) const;
  [[nodiscard]] bool    param_bool(std::string_view key) const;

  // 日志：写入运行日志，带策略 id 与时间
  void log(LogLevel, std::string_view msg);

  // 便捷下单：目标仓位（正=多，负=空，0=平）
  Result<void> target_position(InstrumentId, Qty target, OrderType = OrderType::Market);
};
```

约束：

- `history()` 只返回 `close_ts <= now` 的 bar，**不会**泄露未来；调用方拿到的 `span` 在下一次回调前有效。
- `submit()` 在回测中把订单交给 `SimBroker`，在实盘中交给 `CtpBroker`/`BinanceBroker`；策略无感知。
- `target_position()` 是语法糖，内部计算差额并拆单，仍受风控约束。

## 4. 参数系统

```cpp
ParamSchema MaCrossStrategy::params() const {
  return ParamSchema{}
    .add_int("fast", 5, {.min = 2, .max = 200, .step = 1})
    .add_int("slow", 20, {.min = 3, .max = 500, .step = 1})
    .add_decimal("lots", Decimal::from_int(1), {.min = Decimal::from_double(0.01)})
    .add_enum("price_type", "market", {"market", "limit"})
    .add_bool("allow_short", true);
}
```

- 类型：`int`、`decimal`、`bool`、`enum`、`string`、`symbol`（合约选择器）。
- schema 生成 UI 表单、命令行参数、JSON 序列化；**唯一事实来源**。
- 参数校验失败在启动时拒绝，错误信息指出字段与范围。
- 参数变更影响 `run.json` 与 `snapshot_id`（见 [存储 §7](storage.md)），保证可复现。

## 5. 指标库

`libs/indicators` 提供纯函数：

```cpp
namespace qft::ind {

std::vector<double> sma(std::span<const double>, size_t period);
std::vector<double> ema(std::span<const double>, size_t period);
std::vector<double> rsi(std::span<const double>, size_t period);
std::vector<double> atr(std::span<const Bar>, size_t period);
MacdResult macd(std::span<const double>, int fast, int slow, int signal);
BollResult boll(std::span<const double>, size_t period, double k);
}
```

- 输入输出用 `double`（指标对精度不敏感），价格仍为 `Price`；转换在边界处显式进行。
- 所有函数有单测，与 TA-Lib 对拍（容差 1e-6）；边界（空序列、period > size）有定义。
- 增量版本（`SmaStream`）用于实盘，避免每根 bar 重算全序列。

## 6. 示例：双均线策略

```cpp
// strategies/ma_cross/ma_cross.cpp
class MaCrossStrategy final : public qft::strategy::Strategy {
public:
  void on_start(StrategyContext& ctx) override {
    fast_ = static_cast<size_t>(ctx.param_int("fast"));
    slow_ = static_cast<size_t>(ctx.param_int("slow"));
    lots_ = ctx.param_decimal("lots");
    if (fast_ >= slow_) {
      ctx.log(LogLevel::Error, "fast 必须小于 slow");
      throw StrategyConfigError("fast >= slow");
    }
    ctx.log(LogLevel::Info, std::format("MA cross {} / {}", fast_, slow_));
  }

  void on_bar(StrategyContext& ctx, const Bar& bar) override {
    const auto bars = ctx.history(bar.instrument, Timeframe::M1, slow_ + 1);
    if (bars.size() < slow_ + 1) return;            // 预热不足

    const double f_now = ind::sma_last(bars, fast_, 0);
    const double s_now = ind::sma_last(bars, slow_, 0);
    const double f_prev = ind::sma_last(bars, fast_, 1);
    const double s_prev = ind::sma_last(bars, slow_, 1);

    const bool golden = f_prev <= s_prev && f_now > s_now;
    const bool death  = f_prev >= s_prev && f_now < s_now;

    const auto pos = ctx.position(bar.instrument);
    const Qty cur = pos ? pos->qty() : Qty{0};

    if (golden && cur <= 0) {
      ctx.target_position(bar.instrument, Qty::from_decimal(lots_));
    } else if (death && cur >= 0 && ctx.param_bool("allow_short")) {
      ctx.target_position(bar.instrument, -Qty::from_decimal(lots_));
    } else if (death && cur > 0) {
      ctx.target_position(bar.instrument, Qty{0});
    }
  }

  ParamSchema params() const override { /* 见 §4 */ }

private:
  size_t fast_{5}, slow_{20};
  Decimal lots_{Decimal::from_int(1)};
};
QFT_REGISTER_STRATEGY("ma_cross", MaCrossStrategy)
```

要点：

- 策略**没有**成员变量存行情序列，历史来自 `ctx.history()`，天然避免"攒数据"导致的实盘/回测不一致。
- `target_position` 让策略只关心目标仓位，不关心拆单细节。
- 预热不足直接返回；预热长度 = `slow + 1`，与指标窗口一致。

## 7. 声明式策略（v1 可选）

对"均线交叉、突破、定时再平衡"这类简单逻辑，提供 YAML 描述，由内置解释器执行：

```yaml
id: ma_cross_yaml
symbol: rb2601
timeframe: 1m
params:
  fast: 5
  slow: 20
entry:
  long:  {cross_above: [sma(fast), sma(slow)]}
  short: {cross_below: [sma(fast), sma(slow)]}
exit:
  long:  {cross_below: [sma(fast), sma(slow)]}
sizing: {type: fixed_lots, lots: 1}
```

- 解释器与 C++ 策略走同一个 `Strategy` 接口，回测结果可对齐（同一份数据、同一撮合）。
- 局限：不支持自定义状态机、复杂风控；超出表达能力就写 C++。
- 优先级低于 C++ SDK，放在 M6 之后（若时间不够可砍）。

## 8. 多合约与组合策略

- 策略在 `params()` 中声明 `universe`（合约池），引擎对池内每个合约调用 `on_bar`。
- 组合级逻辑用 `on_timer(TimerEvent::EveryMinute)` 做再平衡。
- 组合策略需要组合级风控（总杠杆、相关性），在 `RiskEngine` 中按 `strategy_id` 聚合。
- v1 支持"单策略多合约"，不支持"多策略共享资金池"（每个策略独立子账户，便于归因）。

## 9. 实盘状态持久化

- `save_state` 在每次成交后与每日收盘调用，写入 `runs/{run_id}/state.bin`（版本化二进制）。
- `load_state` 在实盘重启时调用；`run_id` 相同才允许加载。
- 状态必须**可重建**：如果 `load_state` 失败，策略应能从历史数据重新预热，而不是崩溃。
- 状态不包含订单/持仓（由 OMS 与 Portfolio 负责），只含策略内部变量（如"已入场"标志）。

## 10. 线程与安全规则

| 规则 | 原因 |
|---|---|
| 回调在引擎线程执行，禁止阻塞（sleep、IO、锁等待） | 阻塞会拖慢整个事件循环 |
| 禁止 `std::chrono::system_clock::now()`，用 `ctx.now()` | 回测/实盘一致性 |
| 禁止全局可变状态 | 多策略/多回测并行冲突 |
| 禁止直接持有 `BrokerPort`/`DatasetReader` | 绕过风控与未来函数防护 |
| 异常必须捕获：`on_*` 抛异常 → 策略被禁用 + 告警 | 一个策略不能拖垮引擎 |
| 内存分配在 `on_start` 预热，回调中避免频繁 new | 降低延迟抖动 |

引擎在 Debug 构建下检测回调耗时，超过 5 ms 记录警告（含策略 id）。

## 11. 测试策略

| 层级 | 方法 |
|---|---|
| 指标 | 与 TA-Lib 对拍；边界用例 |
| 策略逻辑 | 合成 bar 序列（手工构造交叉），断言订单序列 |
| 引擎集成 | 用固定数据跑 `ma_cross`，与黄金结果（trades.parquet 哈希）对比 |
| 确定性 | 同输入跑两次，订单序列一致 |
| 实盘一致性 | 模拟盘跑 1 周，对比回测同区间的成交价与 PnL |

黄金结果文件放 `tests/golden/`，数据用合成序列（不入库真实行情），保证 CI 可复现。

## 12. 性能目标

- 单策略 1M 根 bar 回测（含指标）< 10 秒。
- 回调开销 < 10 µs/次（不含指标计算）。
- 指标增量更新 O(1)（`SmaStream` 等）。

## 13. 策略上线清单

- [ ] 参数 schema 完整，边界有校验
- [ ] 单元测试 + 黄金回测通过
- [ ] 样本外验证（至少 1 年）
- [ ] 模拟盘 ≥ 5 个交易日，订单与回测偏差可解释
- [ ] 风控限额已按策略规模设置
- [ ] 状态持久化与重启恢复测试通过
- [ ] 日志足以还原每一次决策

---

> 返回 [文档索引](../README.md)
