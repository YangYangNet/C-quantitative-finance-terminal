#include <qft/simtrade/sim_trader.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

namespace qft::simtrade {

namespace {

bool is_reject_kind(ScenarioKind kind) noexcept {
  return kind == ScenarioKind::Reject || kind == ScenarioKind::RejectWithLateFill;
}

bool should_cancel_after_fill(const OrderRequest& req, const Order& order) noexcept {
  return req.kind == ScenarioKind::PartialThenCancel && order.filled.v > 0 &&
         !order.is_terminal();
}

}  // namespace

Order make_sim_order(OrderId ref, const OrderRequest& req, Timestamp ts) {
  return make_order(ref, ClientOrderId{req.client_tag}, req.instrument, req.side, req.offset,
                    req.type, req.qty, req.limit, ts);
}

SimTrader::SimTrader(MatchingConfig cfg, TraderCursor cursor, ReportSink sink)
    : engine_(std::move(cfg)), cursor_(cursor), sink_(std::move(sink)) {}

OrderEvent SimTrader::emit_and_apply(OrderId ref, const Tick& tick, OrderEventData data) {
  OrderEvent ev;
  ev.seq = ++cursor_.last_event_seq;
  ev.order_id = ref;
  ev.ts = tick.ts;
  ev.data = std::move(data);

  auto& order = orders_.at(ref);
  auto applied = qft::domain::apply_event(order, ev);
  if (!applied) {
    // 已知限制：库内抛异常，仅因当前是测试夹具。trade_ctp / RiskGate
    // 复用此模式前必须改成 Result 回传，见 docs/subsystems/simtrade.md §5。
    throw std::logic_error("SimTrader 内部状态机拒绝事件: ref=" + std::to_string(ref) +
                           " seq=" + std::to_string(ev.seq) + " status=" +
                           std::string(order_status_name(order.status)) + " event=" +
                           std::string(event_type_name(ev.data)) + " err=" + applied.error().message);
  }
  events_.push_back(ev);
  if (sink_) sink_(ev);
  return ev;
}

void SimTrader::emit_fill(OrderId ref, const Tick& tick, const Trade& trade) {
  const std::int64_t cumulative = orders_.at(ref).filled.v + trade.qty.v;
  emit_and_apply(ref, tick,
                 FillEvent{Qty{cumulative}, trade.price, trade.trade_id, 1});
}

std::size_t SimTrader::submit_due(const Scenario& scenario, std::size_t tick_index,
                                  std::size_t& next_request) {
  std::size_t count = 0;
  while (next_request < scenario.requests.size() &&
         scenario.requests[next_request].submit_tick <= tick_index) {
    const OrderRequest& req = scenario.requests[next_request];
    const Tick& tick = scenario.ticks[std::min(req.submit_tick, scenario.ticks.size() - 1)];
    (void)submit(req, tick);
    ++next_request;
    ++count;
  }
  return count;
}

OrderId SimTrader::submit(const OrderRequest& req, const Tick& tick) {
  const OrderId ref = ++cursor_.last_order_ref;
  orders_.emplace(ref, make_sim_order(ref, req, tick.ts));
  submitted_.emplace(ref, req);

  emit_and_apply(ref, tick, SubmitEvent{});
  emit_and_apply(ref, tick, SentEvent{});

  if (is_reject_kind(req.kind)) {
    emit_and_apply(ref, tick, RejectEvent{req.reject_reason});
    if (req.kind == ScenarioKind::RejectWithLateFill) {
      // 柜台先拒单后补推成交：domain 只计数并忽略（ADR-026）。
      emit_and_apply(ref, tick,
                     FillEvent{Qty{1}, Price{Decimal::from_raw(1'000'000LL)},
                               "dirty-" + std::to_string(ref), 1});
    }
    return ref;
  }

  const auto outcome = engine_.submit(orders_.at(ref), tick);
  if (outcome.rejected) {
    emit_and_apply(ref, tick, RejectEvent{outcome.reject_reason});
    return ref;
  }
  emit_and_apply(ref, tick, AckEvent{});
  for (const Trade& trade : outcome.fills) emit_fill(ref, tick, trade);

  if (req.kind == ScenarioKind::CancelOnly ||
      should_cancel_after_fill(req, orders_.at(ref))) {
    emit_and_apply(ref, tick, CancelEvent{});
    emit_and_apply(ref, tick, CanceledEvent{});
    engine_.cancel(ref);
  }
  return ref;
}

bool SimTrader::cancel(OrderId order_ref, const Tick& tick) {
  const auto it = orders_.find(order_ref);
  if (it == orders_.end() || it->second.is_terminal()) return false;
  emit_and_apply(order_ref, tick, CancelEvent{});
  emit_and_apply(order_ref, tick, CanceledEvent{});
  engine_.cancel(order_ref);
  return true;
}

const Order* SimTrader::query(OrderId order_ref) const {
  const auto it = orders_.find(order_ref);
  return it == orders_.end() ? nullptr : &it->second;
}

void SimTrader::on_tick(const Tick& tick) {
  for (const Trade& trade : engine_.on_tick(tick)) {
    emit_fill(trade.order_ref, tick, trade);
    const auto it = submitted_.find(trade.order_ref);
    if (it != submitted_.end() && should_cancel_after_fill(it->second, orders_.at(trade.order_ref))) {
      emit_and_apply(trade.order_ref, tick, CancelEvent{});
      emit_and_apply(trade.order_ref, tick, CanceledEvent{});
      engine_.cancel(trade.order_ref);
    }
  }
}

void SimTrader::finalize(const Tick& tick) {
  for (const OrderId ref : engine_.working_orders()) {
    if (orders_.at(ref).is_terminal()) continue;
    emit_and_apply(ref, tick, ExpireEvent{});
  }
}

void SimTrader::set_report_sink(ReportSink sink) { sink_ = std::move(sink); }

}  // namespace qft::simtrade
