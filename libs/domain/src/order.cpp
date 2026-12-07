#include <qft/domain/fill.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace qft::domain {

bool is_terminal(OrderStatus status) noexcept {
  switch (status) {
    case OrderStatus::Filled:
    case OrderStatus::Canceled:
    case OrderStatus::Rejected:
    case OrderStatus::Expired:
      return true;
    default:
      return false;
  }
}

std::string_view order_status_name(OrderStatus status) noexcept {
  switch (status) {
    case OrderStatus::Created: return "Created";
    case OrderStatus::PendingSubmit: return "PendingSubmit";
    case OrderStatus::Submitted: return "Submitted";
    case OrderStatus::Accepted: return "Accepted";
    case OrderStatus::PartiallyFilled: return "PartiallyFilled";
    case OrderStatus::PendingCancel: return "PendingCancel";
    case OrderStatus::Unknown: return "Unknown";
    case OrderStatus::Filled: return "Filled";
    case OrderStatus::Canceled: return "Canceled";
    case OrderStatus::Rejected: return "Rejected";
    case OrderStatus::Expired: return "Expired";
  }
  return "UnknownStatus";
}

std::string_view event_type_name(const OrderEventData& data) noexcept {
  return std::visit(
      [](const auto& event) -> std::string_view {
        using T = std::decay_t<decltype(event)>;
        if constexpr (std::is_same_v<T, SubmitEvent>) return "submit";
        else if constexpr (std::is_same_v<T, SentEvent>) return "sent";
        else if constexpr (std::is_same_v<T, SendFailEvent>) return "send_fail";
        else if constexpr (std::is_same_v<T, AckEvent>) return "ack";
        else if constexpr (std::is_same_v<T, AckFillEvent>) return "ack_fill";
        else if constexpr (std::is_same_v<T, RejectEvent>) return "reject";
        else if constexpr (std::is_same_v<T, TimeoutEvent>) return "timeout";
        else if constexpr (std::is_same_v<T, FillEvent>) return "fill";
        else if constexpr (std::is_same_v<T, CancelEvent>) return "cancel";
        else if constexpr (std::is_same_v<T, CanceledEvent>) return "canceled";
        else if constexpr (std::is_same_v<T, ExpireEvent>) return "expire";
        else if constexpr (std::is_same_v<T, QueryEvent>) return "query";
        else return "unknown";
      },
      data);
}

bool Order::has_seq(EventSeq seq) const noexcept {
  return std::find(applied_seqs.begin(), applied_seqs.end(), seq) != applied_seqs.end();
}

Order make_order(OrderId id, ClientOrderId client_id, InstrumentId instrument, Side side,
                 Offset offset, OrderType type, Qty qty, Price price, Timestamp created_ts) {
  Order order;
  order.id = id;
  order.client_id = std::move(client_id);
  order.instrument = instrument;
  order.side = side;
  order.offset = offset;
  order.type = type;
  order.qty = qty;
  order.price = price;
  order.created_ts = created_ts;
  order.last_update_ts = created_ts;
  return order;
}

namespace {

qft::core::Error bad_transition(OrderStatus from, std::string_view event) {
  return qft::core::make_error(
      qft::core::Status::invalid_transition,
      "非法状态迁移: " + std::string(order_status_name(from)) + " --" + std::string(event) + "--> ?");
}

// 用累计成交量决定成交后的状态；累计量等于委托量即 Filled。
OrderStatus filled_status(const Order& order, Qty cumulative) noexcept {
  return cumulative.v >= order.qty.v ? OrderStatus::Filled : OrderStatus::PartiallyFilled;
}

}  // namespace

qft::core::Result<OrderStatus> transition(OrderStatus current,
                                          const OrderEventData& data) noexcept {
  const auto illegal = [current, &data] { return qft::core::Result<OrderStatus>(bad_transition(current, event_type_name(data))); };

  // 终态不可迁移（迟到的 fill/cancel 只更新统计，不改状态——见 apply_event）。
  if (is_terminal(current)) return illegal();

  return std::visit(
      [&](const auto& event) -> qft::core::Result<OrderStatus> {
        using T = std::decay_t<decltype(event)>;
        if constexpr (std::is_same_v<T, SubmitEvent>) {
          if (current == OrderStatus::Created) return OrderStatus::PendingSubmit;
          return illegal();
        } else if constexpr (std::is_same_v<T, SentEvent>) {
          if (current == OrderStatus::PendingSubmit) return OrderStatus::Submitted;
          return illegal();
        } else if constexpr (std::is_same_v<T, SendFailEvent>) {
          if (current == OrderStatus::PendingSubmit) return OrderStatus::Rejected;
          return illegal();
        } else if constexpr (std::is_same_v<T, AckEvent>) {
          if (current == OrderStatus::Submitted) return OrderStatus::Accepted;
          return illegal();
        } else if constexpr (std::is_same_v<T, AckFillEvent>) {
          // Submitted 直接收到带成交量的回报（成交先于报单确认到达的乱序场景）。
          if (current == OrderStatus::Submitted) return OrderStatus::PartiallyFilled;
          return illegal();
        } else if constexpr (std::is_same_v<T, RejectEvent>) {
          if (current == OrderStatus::Submitted || current == OrderStatus::Unknown) {
            return OrderStatus::Rejected;
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, TimeoutEvent>) {
          if (current == OrderStatus::Submitted || current == OrderStatus::PendingCancel) {
            return OrderStatus::Unknown;
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, FillEvent>) {
          // Accepted / PartiallyFilled / PendingCancel 都允许成交通知。
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled ||
              current == OrderStatus::PendingCancel || current == OrderStatus::Submitted) {
            return OrderStatus::PartiallyFilled;  // 精确状态由 cumulative 在 apply 中定
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, CancelEvent>) {
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled) {
            return OrderStatus::PendingCancel;
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, CanceledEvent>) {
          if (current == OrderStatus::PendingCancel || current == OrderStatus::Unknown) {
            return OrderStatus::Canceled;
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, ExpireEvent>) {
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled) {
            return OrderStatus::Expired;
          }
          return illegal();
        } else if constexpr (std::is_same_v<T, QueryEvent>) {
          if (current == OrderStatus::Unknown) return event.confirmed;
          return illegal();
        }
        return illegal();
      },
      data);
}

qft::core::Result<void> apply_event(Order& order, const OrderEvent& event) {
  // 幂等：seq 已应用或倒退（乱序中较老的重复投递）直接跳过，不改状态也不累计成交量。
  if (order.has_seq(event.seq)) return qft::core::Result<void>::ok();

  const bool terminal = order.is_terminal();
  const auto next = transition(order.status, event.data);
  if (!next) {
    // 终态下只允许"迟到的成交/确认回报"更新统计（不改状态）；
    // Cancel/Submit/Sent 这类命令必须拒绝，否则等于对已结束订单重复下单。
    const bool late_report = std::holds_alternative<FillEvent>(event.data) ||
                             std::holds_alternative<AckFillEvent>(event.data) ||
                             std::holds_alternative<QueryEvent>(event.data);
    if (!terminal || !late_report) return qft::core::Result<void>(next.error());
  }

  // 时间戳单调：created <= submitted <= acked <= last_update。
  // 终态的迟到回报 ts 可能更早，按不变量它是"已发生的事实"，取 max 保持单调即可。
  const Timestamp effective_ts = event.ts < order.last_update_ts ? order.last_update_ts : event.ts;

  // 从事件取成交累计量/价格，统一走这个 lambda；累计量只认增长，重复回报不重复加账。
  std::int64_t cumulative = -1;
  Price fill_price{};
  bool has_fill = false;
  std::visit(
      [&](const auto& e) {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, AckFillEvent>) {
          cumulative = e.cumulative_qty.v;
          fill_price = e.price;
          has_fill = true;
        } else if constexpr (std::is_same_v<T, FillEvent>) {
          cumulative = e.cumulative_qty.v;
          fill_price = e.price;
          has_fill = true;
        } else if constexpr (std::is_same_v<T, QueryEvent>) {
          if (e.confirmed == OrderStatus::Accepted || e.confirmed == OrderStatus::PartiallyFilled ||
              e.confirmed == OrderStatus::Filled) {
            cumulative = e.cumulative_qty.v;
            fill_price = e.price;
            has_fill = cumulative >= 0;
          }
        }
      },
      event.data);

  if (has_fill) {
    if (cumulative < 0 || cumulative > order.qty.v) {
      return qft::core::Result<void>(qft::core::make_error(
          qft::core::Status::invalid_transition, "累计成交量越界，违反 0<=filled<=qty"));
    }
    if (cumulative > order.filled.v) {
      const std::int64_t increment = cumulative - order.filled.v;
      // notional_raw = price_raw × qty（价格是 1e-8 定点，qty 是整数手数，
      // 不是定点数）——不能用 mul_fixed8，那会再除一次 1e8 把单位吃掉。
      const std::int64_t notional = qft::core::saturated_mul(fill_price.v.raw(), increment);
      const std::int64_t old_notional =
          qft::core::saturated_mul(order.avg_fill_price.raw(), order.filled.v);
      order.avg_fill_price = Decimal::from_raw((old_notional + notional) / cumulative);
      order.filled = Qty{cumulative};
    }
  }

  std::visit(
      [&](const auto& e) {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, SubmitEvent>) {
          order.submitted_ts = effective_ts;
        } else if constexpr (std::is_same_v<T, AckEvent>) {
          order.acked_ts = effective_ts;
        } else if constexpr (std::is_same_v<T, AckFillEvent>) {
          order.acked_ts = effective_ts;
        } else if constexpr (std::is_same_v<T, SendFailEvent> || std::is_same_v<T, RejectEvent>) {
          order.reject_reason = e.reason;
        } else if constexpr (std::is_same_v<T, QueryEvent>) {
          if (!e.reason.empty()) order.reject_reason = e.reason;
        }
      },
      event.data);

  if (!terminal) {
    // 成交/确认成交后的精确状态由累计量决定（全成= Filled）。
    order.status = has_fill ? filled_status(order, Qty{cumulative < 0 ? order.filled.v : cumulative})
                             : next.value();
  }
  order.last_update_ts = effective_ts;
  order.applied_seqs.push_back(event.seq);
  return qft::core::Result<void>::ok();
}

qft::core::Result<Order> replay_events(Order seed, std::vector<OrderEvent> events) {
  std::stable_sort(events.begin(), events.end(),
                   [](const OrderEvent& a, const OrderEvent& b) { return a.seq < b.seq; });
  for (const auto& event : events) {
    if (event.order_id != seed.id) continue;  // 不属于该订单的事件忽略
    auto applied = apply_event(seed, event);
    if (!applied) return qft::core::Result<Order>(applied.error());
  }
  return qft::core::Result<Order>(std::move(seed));
}

std::string Fill::dedup_key() const {
  if (!broker_trade_id.empty()) return broker_trade_id;
  return std::to_string(order_id) + ":" + std::to_string(price.v.raw()) + ":" +
         std::to_string(qty.v) + ":" + std::to_string(ts.time_since_epoch().count());
}

}  // namespace qft::domain
