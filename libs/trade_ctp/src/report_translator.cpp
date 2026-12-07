#include <qft/trade_ctp/report_translator.hpp>

#include <qft/core/decimal.hpp>
#include <qft/core/overflow.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace qft::trade_ctp {
namespace {

using qft::domain::OrderEventData;

bool is_rejected(const CtpOrderField& field) noexcept {
  return field.order_submit_status == submit_status::kInsertRejected ||
         field.order_submit_status == submit_status::kCancelRejected;
}

bool is_canceled(const CtpOrderField& field) noexcept {
  return field.order_status == order_status::kCanceled;
}

std::string order_report_key(const CtpOrderField& field) {
  return field.order_ref + "|" + field.order_status + "|" +
         std::to_string(field.volume_traded) + "|" + field.order_submit_status + "|" +
         field.status_msg;
}

}  // namespace

CtpInputOrder ReportTranslator::to_input_order(const qft::domain::Order& order,
                                                std::string_view order_ref,
                                                std::string_view instrument_code,
                                                std::string_view broker_id,
                                                std::string_view investor_id) {
  CtpInputOrder out;
  out.broker_id = broker_id;
  out.investor_id = investor_id;
  out.user_id = investor_id;  // CTP 用户代码与投资者代码在多数柜台相同；可由适配层覆盖
  out.order_ref = order_ref;
  out.instrument = instrument_code;  // 由 InstrumentRegistry 查得，不用内部 InstrumentId 冒充
  out.direction = std::string{direction_of(order.side)};
  out.comb_offset_flag = std::string{offset_flag_of(order.offset)};
  out.comb_hedge_flag = std::string{hedge_flag_of(order.hedge)};

  using qft::domain::OrderType;
  const bool is_limit = order.type == OrderType::Limit || order.type == OrderType::StopLimit;
  out.order_price_type = is_limit ? "1" : "2";  // THOST_FTDC_OPT_LimitPrice / AnyPrice
  out.limit_price = is_limit ? static_cast<double>(order.price.v.raw()) /
                                   static_cast<double>(qft::domain::Decimal::kScale)
                             : 0.0;
  out.stop_price = order.type == OrderType::Stop || order.type == OrderType::StopLimit
                       ? static_cast<double>(order.stop_price.v.raw()) /
                             static_cast<double>(qft::domain::Decimal::kScale)
                       : 0.0;
  out.volume_total_original = static_cast<std::int32_t>(order.qty.v);

  using qft::domain::TimeInForce;
  switch (order.tif) {
    case TimeInForce::IOC: out.time_condition = "3"; break;  // THOST_FTDC_TC_IOC
    case TimeInForce::FOK: out.time_condition = "4"; break;  // THOST_FTDC_TC_FOK
    case TimeInForce::Day:
    case TimeInForce::GTC: out.time_condition = "1"; break;  // THOST_FTDC_TC_GFD
  }
  out.volume_condition = "1";           // THOST_FTDC_VC_AV
  out.min_volume = 0;
  out.contingent_condition = "1";       // THOST_FTDC_CC_Immediately
  out.force_close_reason = "0";         // THOST_FTDC_FCC_NotForceClose
  return out;
}

std::optional<qft::domain::Price> ReportTranslator::parse_price(double value) noexcept {
  if (!std::isfinite(value) || value < 0.0) return std::nullopt;
  const double scaled = value * static_cast<double>(qft::domain::Decimal::kScale);
  if (scaled > static_cast<double>(std::numeric_limits<std::int64_t>::max())) return std::nullopt;
  // CTP 报价最多 4 位小数，乘 1e8 后误差极小；llround 定点化，不用 double 累加。
  const std::int64_t raw = static_cast<std::int64_t>(std::llround(scaled));
  return qft::domain::Price{qft::domain::Decimal::from_raw(raw)};
}

std::optional<OrderEventData> ReportTranslator::translate_trade(const CtpTradeField& field) {
  const auto cumulative = binding_.add_trade(field.order_ref, field.trade_id,
                                              qft::domain::Qty{field.volume});
  if (!cumulative) return std::nullopt;  // 重复成交或未绑定
  const auto price = parse_price(field.price);
  if (!price) return std::nullopt;  // 价格非法：消费了去重序号但不投递，避免重复错误回报
  return qft::domain::FillEvent{*cumulative, *price, field.trade_id, 1};
}

std::optional<OrderEventData> ReportTranslator::translate_order(const CtpOrderField& field) {
  const std::string key = order_report_key(field);
  if (!seen_order_reports_.insert(key).second) return std::nullopt;

  // 柜台拒单是权威信号，优先于状态字段；reason 带 status_msg 入审计表。
  if (is_rejected(field)) {
    return qft::domain::RejectEvent{field.status_msg.empty() ? "CTP 报单被拒" : field.status_msg};
  }
  if (is_canceled(field)) return qft::domain::CanceledEvent{};

  // OnRtnOrder 的 VolumeTraded 是累计成交量，走 AckFill（不是增量 Fill）。
  if (field.volume_traded > 0) {
    const auto price = parse_price(field.limit_price);
    if (!price) return std::nullopt;
    return qft::domain::AckFillEvent{qft::domain::Qty{field.volume_traded}, *price, 0};
  }
  return qft::domain::AckEvent{};
}

}  // namespace qft::trade_ctp
