#include <qft/domain/fill.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <qft/core/overflow.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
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

std::optional<OrderStatus> transition(OrderStatus current,
                                      const OrderEventData& data) noexcept {
  // 终态不可迁移（迟到的 fill/cancel 只更新统计，不改状态——见 apply_event）。
  if (is_terminal(current)) return std::nullopt;

  // 每个分支只在条件命中时返回候选状态；条件未命中则自然落到链尾的
  // return nullopt。这样编译器能静态证明链尾可达，不会触发 C4702
  // （之前链外还有一个 return illegal()，if-constexpr 链已穷尽所有类型，
  // 它不可达，在 /WX 下被提升为 error）。
  return std::visit(
      [&](const auto& event) -> std::optional<OrderStatus> {
        using T = std::decay_t<decltype(event)>;
        if constexpr (std::is_same_v<T, SubmitEvent>) {
          if (current == OrderStatus::Created) return OrderStatus::PendingSubmit;
        } else if constexpr (std::is_same_v<T, SentEvent>) {
          if (current == OrderStatus::PendingSubmit) return OrderStatus::Submitted;
        } else if constexpr (std::is_same_v<T, SendFailEvent>) {
          if (current == OrderStatus::PendingSubmit) return OrderStatus::Rejected;
        } else if constexpr (std::is_same_v<T, AckEvent>) {
          if (current == OrderStatus::Submitted) return OrderStatus::Accepted;
        } else if constexpr (std::is_same_v<T, AckFillEvent>) {
          // OnRtnOrder 的累计量回报可能出现在 Submitted（成交先于确认），
          // 也可能在 Accepted/PartiallyFilled 之后（正常路径）。与 FillEvent
          // 允许的状态集合保持一致，精确终态仍由 apply_event 按累计量判定。
          if (current == OrderStatus::Submitted || current == OrderStatus::Accepted ||
              current == OrderStatus::PartiallyFilled || current == OrderStatus::PendingCancel) {
            return OrderStatus::PartiallyFilled;
          }
        } else if constexpr (std::is_same_v<T, RejectEvent>) {
          // Created -> Rejected 是领域模型 §6 的 local_reject（事前风控拒单）：
          // reason 由调用方从 risk_gate::Reject.reason 填入，随事件落审计表。
          // Submitted/Unknown -> Rejected 是柜台拒单，语义共用同一事件类型。
          if (current == OrderStatus::Created || current == OrderStatus::Submitted ||
              current == OrderStatus::Unknown) {
            return OrderStatus::Rejected;
          }
        } else if constexpr (std::is_same_v<T, TimeoutEvent>) {
          if (current == OrderStatus::Submitted || current == OrderStatus::PendingCancel) {
            return OrderStatus::Unknown;
          }
        } else if constexpr (std::is_same_v<T, FillEvent>) {
          // Accepted / PartiallyFilled / PendingCancel 都允许成交通知。
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled ||
              current == OrderStatus::PendingCancel || current == OrderStatus::Submitted) {
            return OrderStatus::PartiallyFilled;  // 精确状态由 cumulative 在 apply 中定
          }
        } else if constexpr (std::is_same_v<T, CancelEvent>) {
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled) {
            return OrderStatus::PendingCancel;
          }
        } else if constexpr (std::is_same_v<T, CanceledEvent>) {
          if (current == OrderStatus::PendingCancel || current == OrderStatus::Unknown) {
            return OrderStatus::Canceled;
          }
        } else if constexpr (std::is_same_v<T, ExpireEvent>) {
          if (current == OrderStatus::Accepted || current == OrderStatus::PartiallyFilled) {
            return OrderStatus::Expired;
          }
        } else if constexpr (std::is_same_v<T, QueryEvent>) {
          if (current == OrderStatus::Unknown) return event.confirmed;
        }
        return std::nullopt;
      },
      data);
}

qft::core::Result<void> apply_event(Order& order, const OrderEvent& event) {
  // 幂等：seq 已应用或倒退（乱序中较老的重复投递）直接跳过，不改状态也不累计成交量。
  if (order.has_seq(event.seq)) return qft::core::Result<void>::ok();

  const bool terminal = order.is_terminal();
  const bool late_fill = std::holds_alternative<FillEvent>(event.data) ||
                         std::holds_alternative<AckFillEvent>(event.data);
  // 终态下的迟到回报白名单：QueryEvent 只是查询确认，不是成交，
  // 允许它更新统计/记录 seq，但不能算进"脏成交"计数。
  const bool late_report = late_fill || std::holds_alternative<QueryEvent>(event.data);

  // 柜台先拒单、之后又补推成交是真实存在的脏数据。选 domain 层降级：
  // 只有迟到成交计 inconsistent_late_fill 并忽略（状态与成交量都不变），
  // 查询确认同样忽略但不计数——否则"查一次单"会被误报成脏成交。
  // 不返回 5003，避免一条脏事件让整场对账回放失败。策略见 ADR-026。
  if (terminal && order.status == OrderStatus::Rejected && late_report) {
    if (late_fill) ++order.inconsistent_late_fill;
    order.applied_seqs.push_back(event.seq);
    return qft::core::Result<void>::ok();
  }

  const auto next = transition(order.status, event.data);
  if (!next) {
    // 终态下只允许"迟到的成交/确认回报"更新统计（不改状态）；
    // Cancel/Submit/Sent 这类命令必须拒绝，否则等于对已结束订单重复下单。
    if (!terminal || !late_report) {
      return qft::core::Result<void>(bad_transition(order.status, event_type_name(event.data)));
    }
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
    // 定价进度必须是显式单调量：从 filled - cumulative 反推会让重启后回放的
    // 旧成交（cum 小于当前 filled）把未定价量撑大，后续成交只补一部分价，
    // 均价逐笔漂移。priced_qty 只增不减，旧的、已定价的回报直接忽略。
    const std::int64_t priced = order.priced_qty.v;
    if (fill_price.v.raw() > 0) {
      if (cumulative > priced) {
        // 累计量可以大于当前 filled（成交先于 OnRtnOrder 到达），先把 filled 推到位。
        if (cumulative > order.filled.v) order.filled = Qty{cumulative};
        // 只给 (priced, cumulative] 这一段补价；min 防止任何路径把定价进度
        // 推过已确认的成交量。均价分母是新的定价手数，不是 filled。
        const std::int64_t new_priced =
            std::min(order.filled.v, priced + (cumulative - priced));
        const std::int64_t delta = new_priced - priced;
        if (delta > 0) {
          // Price 是 1e-8 定点、Qty 是整数手数：price_raw × 手数仍是 1e-8 定点金额，
          // 统一走 core 的饱和乘；mul_fixed8 会再除一次 1e8 把单位吃掉。
          const std::int64_t notional = qft::core::saturated_mul(fill_price.v.raw(), delta);
          const std::int64_t old_notional = qft::core::saturated_mul(order.avg_fill_price.raw(), priced);
          // 两次饱和乘的积相加仍可能越过 int64：加法同样必须饱和并置粘性溢出标志，
          // 否则 signed overflow 是未定义行为（P2）。覆盖正负两侧。
          const std::int64_t total_notional = qft::core::saturated_add(old_notional, notional);
          if (qft::core::mul_overflows(fill_price.v.raw(), delta) ||
              qft::core::mul_overflows(order.avg_fill_price.raw(), priced) ||
              (notional > 0 &&
               old_notional > std::numeric_limits<std::int64_t>::max() - notional) ||
              (notional < 0 &&
               old_notional < std::numeric_limits<std::int64_t>::min() - notional)) {
            qft::core::set_arithmetic_overflow();
          }
          order.avg_fill_price = Decimal::from_raw(total_notional / new_priced);
          order.priced_qty = Qty{new_priced};  // 单调：只在这里增长
        }
      }
    } else if (cumulative > order.filled.v) {
      // 价格 <= 0：只推进累计量，定价进度不动，绝不拿限价冒充成交价
      // （限价 3490 / 实际 3500 会把均价和 PnL 算错）。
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
    // 成交/确认成交后的精确状态由累计量决定（全成= Filled）。乱序旧成交的
    // cumulative 可能小于已累计 filled，必须按 order.filled 判，不能倒退状态。
    order.status = has_fill ? filled_status(order, order.filled) : next.value();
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
