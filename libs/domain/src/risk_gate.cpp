#include <qft/domain/risk_gate.hpp>

#include <qft/core/decimal.hpp>
#include <qft/core/money.hpp>
#include <qft/core/overflow.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace qft::domain::risk_gate {
namespace {

using qft::core::Decimal;
using qft::core::Money;
using qft::core::mul_overflows;

Reject reject(RiskRule rule, std::string reason) {
  return Reject{rule, std::move(reason)};
}

// bps → 定点比例。引数 bps 来自配置（uint32），转成 double 只用于
// core 的量化入口，比较全程走 int64 定点，不用 double 累加金额。
bool exceeds_by_bps(const Decimal& value, const Decimal& base, std::uint32_t bps) noexcept {
  return value.raw() > base.mul_ratio(static_cast<double>(bps) / 10000.0).raw();
}

}  // namespace

std::string_view risk_rule_name(RiskRule rule) noexcept {
  switch (rule) {
    case RiskRule::None: return "none";
    case RiskRule::LiveTradingDisabled: return "live_trading_disabled";
    case RiskRule::NotionalTooLarge: return "notional_too_large";
    case RiskRule::PositionLimitExceeded: return "position_limit_exceeded";
    case RiskRule::LeverageTooHigh: return "leverage_too_high";
    case RiskRule::PriceDeviationTooLarge: return "price_deviation_too_large";
    case RiskRule::MaxQtyExceeded: return "max_qty_exceeded";
    case RiskRule::OrderRateExceeded: return "order_rate_exceeded";
    case RiskRule::DuplicateClientOrderId: return "duplicate_client_order_id";
    case RiskRule::OutsideTradingSession: return "outside_trading_session";
    case RiskRule::InsufficientAvailable: return "insufficient_available";
    case RiskRule::NoValidPrice: return "no_valid_price";
    case RiskRule::SelfTradeRisk: return "self_trade_risk";
    case RiskRule::InvalidQtyMultiplier: return "invalid_qty_multiplier";
  }
  return "unknown";
}

RiskDecision check(const RiskRequest& request, const AccountSnapshot& account,
                   const RiskLimits& limits) {
  // 固定短路顺序：同一输入永远命中同一条规则，拒单原因可复现、可审计。
  if (request.live && !account.live_trading_enabled) {
    return reject(RiskRule::LiveTradingDisabled,
                  "实盘总开关关闭，拒绝实盘单 client=" + request.client_id.bytes);
  }
  if (!account.trading_session_open) {
    return reject(RiskRule::OutsideTradingSession,
                  "非交易时段，拒绝下单 client=" + request.client_id.bytes);
  }
  if (std::find(account.active_client_ids.begin(), account.active_client_ids.end(),
                request.client_id) != account.active_client_ids.end()) {
    return reject(RiskRule::DuplicateClientOrderId,
                  "重复 ClientOrderId client=" + request.client_id.bytes);
  }
  if (request.qty.v <= 0 || request.qty.v > limits.max_order_qty.v) {
    return reject(RiskRule::MaxQtyExceeded,
                  "下单手数 " + std::to_string(request.qty.v) + " 超出上限 " +
                      std::to_string(limits.max_order_qty.v));
  }
  if (account.orders_in_window >= limits.max_orders_per_window) {
    return reject(RiskRule::OrderRateExceeded,
                  "窗口内报单 " + std::to_string(account.orders_in_window) + " 笔，达到上限 " +
                      std::to_string(limits.max_orders_per_window));
  }

  // 市价单用最新价估算名义金额；限价单用限价。没有有效价格就无法做价格保护。
  const bool is_market = request.type == OrderType::Market;
  const Price effective = is_market ? account.last_price : request.price;
  if (effective.v.raw() <= 0) {
    return reject(RiskRule::NoValidPrice,
                  is_market ? "市价单无有效最新价，无法估算名义金额"
                            : "限价单价格无效 client=" + request.client_id.bytes);
  }
  if (!is_market && account.last_price.v.raw() > 0) {
    const std::int64_t deviation = std::max(effective.v.raw(), account.last_price.v.raw()) -
                                   std::min(effective.v.raw(), account.last_price.v.raw());
    if (exceeds_by_bps(Decimal::from_raw(deviation), account.last_price.v,
                       limits.max_price_deviation_bps)) {
      return reject(RiskRule::PriceDeviationTooLarge,
                    "限价 " + effective.v.to_string(2) + " 偏离最新价 " +
                        account.last_price.v.to_string(2) + " 超过 " +
                        std::to_string(limits.max_price_deviation_bps) + "bps");
    }
  }

  if (request.qty_multiplier <= 0) {
    return reject(RiskRule::InvalidQtyMultiplier,
                  "合约乘数 " + std::to_string(request.qty_multiplier) + " 无效，拒绝下单");
  }
  // 名义金额 = 价 × 手数 × 合约乘数。两级乘法都要单独判溢出：
  // 饱和值本身就是错的，不能拿它做风控判定（rb=10，i=100，漏乘会严重低估风险）。
  if (mul_overflows(effective.v.raw(), request.qty.v)) {
    return reject(RiskRule::NotionalTooLarge, "名义金额乘法溢出，拒绝下单");
  }
  const std::int64_t price_times_qty = effective.v.raw() * request.qty.v;
  if (mul_overflows(price_times_qty, request.qty_multiplier)) {
    return reject(RiskRule::NotionalTooLarge, "名义金额乘合约乘数溢出，拒绝下单");
  }
  const Money notional =
      qft::core::money_from_raw(price_times_qty * request.qty_multiplier);
  if (exceeds_by_bps(notional.v, account.equity.v, limits.max_notional_equity_bps)) {
    return reject(RiskRule::NotionalTooLarge,
                  "单笔名义金额 " + qft::core::to_string(notional, 2) + " 超过权益 " +
                      qft::core::to_string(account.equity, 2) + " 的 " +
                      std::to_string(limits.max_notional_equity_bps) + "bps");
  }
  if (notional.v.raw() > account.available.v.raw()) {
    return reject(RiskRule::InsufficientAvailable,
                  "名义金额 " + qft::core::to_string(notional, 2) + " 超过可用资金 " +
                      qft::core::to_string(account.available, 2));
  }

  const std::int64_t signed_delta = request.side == Side::Buy ? request.qty.v : -request.qty.v;
  const auto pos = account.positions.find(request.instrument);
  const std::int64_t current = pos == account.positions.end() ? 0 : pos->second.v;
  const std::int64_t next_position = qft::core::saturated_add(current, signed_delta);
  // abs(INT64_MIN) 在 int64 内无表示，按无符号幅值比较，避免取负时的 UB。
  const std::uint64_t abs_position =
      next_position < 0 ? static_cast<std::uint64_t>(-(next_position + 1)) + 1ULL
                        : static_cast<std::uint64_t>(next_position);
  const std::uint64_t max_position =
      limits.max_position_qty.v < 0 ? 0ULL : static_cast<std::uint64_t>(limits.max_position_qty.v);
  if (abs_position > max_position) {
    return reject(RiskRule::PositionLimitExceeded,
                  "合约持仓达到 " + std::to_string(abs_position) + " 手，超过上限 " +
                      std::to_string(max_position));
  }
  if (exceeds_by_bps(account.margin_used.v, account.equity.v, limits.max_leverage_bps)) {
    return reject(RiskRule::LeverageTooHigh,
                  "保证金占用 " + qft::core::to_string(account.margin_used, 2) + " 超过权益 " +
                      qft::core::to_string(account.equity, 2) + " 的 " +
                      std::to_string(limits.max_leverage_bps) + "bps");
  }

  // 自成交：只检查调用方提供的对手最优价快照；空价格视为无对手挂单。
  if (request.side == Side::Buy && account.opposite_best_ask.v.raw() > 0 &&
      effective.v.raw() >= account.opposite_best_ask.v.raw()) {
    return reject(RiskRule::SelfTradeRisk,
                  "买入限价 " + effective.v.to_string(2) + " 不低于对手卖一 " +
                      account.opposite_best_ask.v.to_string(2));
  }
  if (request.side == Side::Sell && account.opposite_best_bid.v.raw() > 0 &&
      effective.v.raw() <= account.opposite_best_bid.v.raw()) {
    return reject(RiskRule::SelfTradeRisk,
                  "卖出限价 " + effective.v.to_string(2) + " 不高于对手买一 " +
                      account.opposite_best_bid.v.to_string(2));
  }

  return Allow{};
}

bool is_allowed(const RiskDecision& decision) noexcept {
  return std::holds_alternative<Allow>(decision);
}

const Reject* rejected(const RiskDecision& decision) noexcept {
  return std::get_if<Reject>(&decision);
}

}  // namespace qft::domain::risk_gate
