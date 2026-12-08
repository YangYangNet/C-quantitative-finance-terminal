#pragma once

#include <qft/domain/ids.hpp>
#include <qft/domain/order.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// 事前风控：纯函数式前置检查，不做 IO、不持有连接、不读时钟、不写审计。
// 输入只有 request + account_snapshot + limits；输出 Allow 或 Reject{rule, reason}。
// 调用方（OMS）收到 Reject 后才投递 RejectEvent 落 order_events；这样风控本体
// 可单测，且拒单原因始终随事件入审计表（docs/subsystems/execution-risk.md §6.1）。
namespace qft::domain::risk_gate {

// 规则码：与执行风控文档 §6.1 表格逐条对应，便于拒单原因码追溯。
enum class RiskRule : std::uint8_t {
  None = 0,
  LiveTradingDisabled,
  NotionalTooLarge,
  PositionLimitExceeded,
  LeverageTooHigh,
  PriceDeviationTooLarge,
  MaxQtyExceeded,
  OrderRateExceeded,
  DuplicateClientOrderId,
  OutsideTradingSession,
  InsufficientAvailable,
  NoValidPrice,
  SelfTradeRisk,
  InvalidQtyMultiplier,
};

[[nodiscard]] std::string_view risk_rule_name(RiskRule rule) noexcept;

// 账户快照：由调用方从柜台查询结果/模拟账户填充。纯值类型，快照一旦传入
// 检查函数就不会被修改；同一输入必定得到同一决策（无时钟、无随机）。
struct AccountSnapshot {
  Money equity{Decimal{}};       // 权益
  Money available{Decimal{}};    // 可用资金
  Money margin_used{Decimal{}};  // 已占用保证金
  Price last_price{};            // 最新价，用于价格偏离检查；<=0 表示无有效行情
  std::map<InstrumentId, Qty> positions{};       // 当前净持仓（多正空负）
  std::size_t orders_in_window{0};               // 当前窗口已报单数
  bool live_trading_enabled{false};              // 实盘总开关
  bool trading_session_open{true};               // 是否在交易时段
  std::vector<ClientOrderId> active_client_ids{};  // 在途订单号，用于重复单检查

  // 自成交检查：同账户对手方向的挂单价格。空表示无对手挂单。
  // 买入限价 >= 对手卖一 或 卖出限价 <= 对手买一 视为自成交风险。
  Price opposite_best_ask{};
  Price opposite_best_bid{};
};

// 阈值：全部来自配置，不写死在检查逻辑里。
// bps = 万分之一；价格/金额用 1e-8 定点比较，避免 double 累计误差。
struct RiskLimits {
  std::uint32_t max_notional_equity_bps{2000};   // 单笔名义金额 <= 权益 × 20%
  Qty max_position_qty{100};                     // 单合约持仓绝对值上限
  std::uint32_t max_leverage_bps{8000};          // 保证金占用 <= 权益 × 80%
  std::uint32_t max_price_deviation_bps{500};    // 限价偏离最新价 <= 5%
  Qty max_order_qty{500};                        // 单笔最大手数
  std::size_t max_orders_per_window{10};         // 报单频率上限
};

// 下单意图：不做 IO，只描述"想下什么单"。
struct RiskRequest {
  bool live{false};  // true=实盘单，受 live_trading_enabled 开关约束
  ClientOrderId client_id{};
  InstrumentId instrument{kInvalidInstrument};
  Side side{Side::Buy};
  Offset offset{Offset::Auto};
  OrderType type{OrderType::Limit};
  Qty qty{0};
  // 合约乘数：rb=10、i=100 等，必须由调用方从合约表带入（默认 1 只对现货/无乘数品种正确）。
  // 名义金额 = 有效价 × 手数 × 乘数；漏乘会把螺纹/铁矿的风控阈值放大 10~100 倍。
  std::int64_t qty_multiplier{1};
  Price price{};      // 限价（市价单可留 0）
  Price stop_price{}; // 止损价（Stop/StopLimit 用）
};

struct Allow {};

struct Reject {
  RiskRule rule{RiskRule::None};
  std::string reason{};  // 人可读原因，随 RejectEvent 落审计表
  [[nodiscard]] bool operator==(const Reject&) const noexcept = default;
};

using RiskDecision = std::variant<Allow, Reject>;

// 纯前置检查：按固定顺序短路，第一条命中即返回，保证同样输入原因稳定。
// 名义金额 = price × qty × qty_multiplier（合约乘数由调用方从合约表带入）；
// 市价单用 account.last_price 估算（行情无效则拒绝，因为无法做价格保护）。
// 金额比较一律走 core 的定点运算，不引入 double。
[[nodiscard]] RiskDecision check(const RiskRequest& request,
                                 const AccountSnapshot& account,
                                 const RiskLimits& limits = {});

[[nodiscard]] bool is_allowed(const RiskDecision& decision) noexcept;
[[nodiscard]] const Reject* rejected(const RiskDecision& decision) noexcept;

}  // namespace qft::domain::risk_gate
