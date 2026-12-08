#include <qft/trade_ctp/report_translator.hpp>

#include <qft/core/decimal.hpp>
#include <qft/core/overflow.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace qft::trade_ctp {
namespace {

using qft::domain::OrderEventData;

constexpr std::size_t kMaxSeenOrderReports = 4096;

bool is_rejected(const CtpOrderField& field) noexcept {
  // 官方 OrderSubmitStatus：'4' 报单拒、'5' 撤单拒、'6' 改单拒。
  // 上一版把 '2'(ModifySubmitted) 写成 InsertRejected，真拒单 '4' 识别不到。
  return field.order_submit_status == submit_status::kInsertRejected ||
         field.order_submit_status == submit_status::kCancelRejected ||
         field.order_submit_status == submit_status::kModifyRejected;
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

qft::core::Result<CtpInputOrder> ReportTranslator::to_input_order(
    const qft::domain::Order& order, std::string_view order_ref,
    std::string_view instrument_code, std::string_view broker_id,
    std::string_view investor_id) {
  using qft::core::make_error;
  using qft::core::Status;

  // Auto 是业务决策，不能猜成平今或平昨；OMS 必须按持仓拆分后再来翻译。
  const auto offset = offset_flag_of(order.offset);
  if (!offset) {
    return qft::core::Result<CtpInputOrder>::fail(make_error(
        Status::internal_error, "Offset::Auto 必须在 OMS 按持仓拆分平今/平昨后才能翻译"));
  }
  using qft::domain::OrderType;
  const bool is_stop = order.type == OrderType::Stop || order.type == OrderType::StopLimit;
  if (is_stop && order.stop_price.v.raw() <= 0) {
    return qft::core::Result<CtpInputOrder>::fail(
        make_error(Status::internal_error, "Stop/StopLimit 单缺少有效止损价"));
  }

  CtpInputOrder out;
  out.broker_id = broker_id;
  out.investor_id = investor_id;
  out.user_id = investor_id;  // CTP 用户代码与投资者代码在多数柜台相同；可由适配层覆盖
  out.order_ref = order_ref;
  out.instrument = instrument_code;  // 由 InstrumentRegistry 查得，不用内部 InstrumentId 冒充
  out.direction = std::string{direction_of(order.side)};
  out.comb_offset_flag = std::string{*offset};
  out.comb_hedge_flag = std::string{hedge_flag_of(order.hedge)};

  const bool is_limit = order.type == OrderType::Limit || order.type == OrderType::StopLimit;
  // 官方常量：LimitPrice='2'、AnyPrice='1'（上一版写反，限价单会按市价报出）。
  out.order_price_type = std::string{is_limit ? ctp_const::kLimitPrice : ctp_const::kAnyPrice};
  out.limit_price = is_limit ? static_cast<double>(order.price.v.raw()) /
                                   static_cast<double>(qft::domain::Decimal::kScale)
                             : 0.0;
  out.stop_price = is_stop ? static_cast<double>(order.stop_price.v.raw()) /
                                 static_cast<double>(qft::domain::Decimal::kScale)
                           : 0.0;
  out.volume_total_original = static_cast<std::int32_t>(order.qty.v);

  // 官方常量：GFD='3'、GTC='5'、IOC='1'、CV='3'。CTP 无独立 FOK，
  // FOK = IOC + CV（全部成交否则撤单剩余）；AV 只表示数量条件未启用。
  using qft::domain::TimeInForce;
  switch (order.tif) {
    case TimeInForce::Day:
      out.time_condition = std::string{ctp_const::kGFD};
      out.volume_condition = std::string{ctp_const::kAV};
      break;
    case TimeInForce::GTC:
      out.time_condition = std::string{ctp_const::kGTC};
      out.volume_condition = std::string{ctp_const::kAV};
      break;
    case TimeInForce::IOC:
      out.time_condition = std::string{ctp_const::kIOC};
      out.volume_condition = std::string{ctp_const::kAV};
      break;
    case TimeInForce::FOK:
      out.time_condition = std::string{ctp_const::kIOC};
      out.volume_condition = std::string{ctp_const::kCV};
      break;
  }
  out.min_volume = 0;
  // 止损单必须带触发条件，否则 StopPrice 形同虚设、到柜台就按普通限价挂出。
  out.contingent_condition = std::string{stop_contingent_condition(order.side, order.type)};
  out.force_close_reason = std::string{ctp_const::kNotForceClose};
  return qft::core::Result<CtpInputOrder>::ok(std::move(out));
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
  if (seen_order_reports_.size() > kMaxSeenOrderReports) {
    seen_order_reports_.erase(seen_order_report_keys_.front());
    seen_order_report_keys_.pop_front();
  }
  seen_order_report_keys_.push_back(key);

  // 柜台拒单是权威信号，优先于状态字段；reason 带 status_msg 入审计表。
  if (is_rejected(field)) {
    return qft::domain::RejectEvent{field.status_msg.empty() ? "CTP 报单被拒" : field.status_msg};
  }
  if (is_canceled(field)) return qft::domain::CanceledEvent{};

  // OnRtnOrder 的 VolumeTraded 是累计成交量，走 AckFill（不是增量 Fill）。
  // LimitPrice 是委托价而不是成交价：这里必须传 0，domain 遇到 0 只推进
  // 累计量、不污染均价；真实成交价只来自 OnRtnTrade / ReqQryTrade。
  if (field.volume_traded > 0) {
    return qft::domain::AckFillEvent{qft::domain::Qty{field.volume_traded}, qft::domain::Price{}, 0};
  }
  return qft::domain::AckEvent{};
}

}  // namespace qft::trade_ctp
