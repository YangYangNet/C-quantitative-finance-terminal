#include <qft/simtrade/matching_engine.hpp>

#include <qft/core/decimal.hpp>

#include <algorithm>
#include <utility>

namespace qft::simtrade {

MatchingEngine::MatchingEngine(MatchingConfig cfg) : cfg_(std::move(cfg)) {}

void MatchingEngine::reset() {
  working_.clear();
  trades_.clear();
  next_trade_id_ = 1;
}

// 语义契约见 docs/subsystems/simtrade.md：只看 tick.last，没有盘口/队列。
bool MatchingEngine::crosses(const Order& order, const Tick& tick) const noexcept {
  if (order.type == OrderType::Market) return true;
  if (order.side == Side::Buy) return tick.last.v.raw() <= order.price.v.raw();
  return tick.last.v.raw() >= order.price.v.raw();
}

std::int64_t MatchingEngine::fill_price_raw(const Order& order,
                                            const Tick& tick) const noexcept {
  std::int64_t raw = tick.last.v.raw();
  if (order.type != OrderType::Market || cfg_.market_slippage_bps == 0) return raw;
  const std::int64_t slip = qft::core::saturated_mul(raw, cfg_.market_slippage_bps) / 10'000;
  return order.side == Side::Buy ? qft::core::saturated_add(raw, slip)
                                 : qft::core::saturated_sub(raw, slip);
}

std::optional<Trade> MatchingEngine::make_trade(const Order& order, Qty remaining,
                                                const Tick& tick) {
  if (remaining.v <= 0) return std::nullopt;
  Qty fill = remaining;
  // 市价单立即全额成交；限价单每个 tick 只吃 max_fill_per_tick 段。
  // 这个上限是测试夹具（保证部分成交分支），不是撮合规则，见 simtrade.md。
  if (order.type != OrderType::Market && cfg_.max_fill_per_tick.v > 0 &&
      fill.v > cfg_.max_fill_per_tick.v) {
    fill = cfg_.max_fill_per_tick;
  }
  Trade trade;
  trade.order_ref = order.id;
  trade.qty = fill;
  trade.price = Price{Decimal::from_raw(fill_price_raw(order, tick))};
  trade.ts = tick.ts;
  trade.trade_id = "sim-" + std::to_string(next_trade_id_++);
  trades_.push_back(trade);
  return trade;
}

SubmitOutcome MatchingEngine::submit(const Order& order, const Tick& tick) {
  SubmitOutcome out;
  if (order.qty.v <= 0) {
    out.rejected = true;
    out.reject_reason = "数量非法";
    return out;
  }
  const std::int64_t tick_raw = cfg_.tick_size.v.raw();
  if (tick_raw > 0 && order.price.v.raw() % tick_raw != 0) {
    out.rejected = true;
    out.reject_reason = "价格步长不合法";
    return out;
  }
  if (!crosses(order, tick)) {
    working_.push_back(Working{order.id, order.qty, order.price, order.side, order.type});
    return out;
  }
  auto trade = make_trade(order, order.qty, tick);
  if (trade) out.fills.push_back(*trade);
  const std::int64_t done = trade ? trade->qty.v : 0;
  if (done < order.qty.v) {
    working_.push_back(
        Working{order.id, Qty{order.qty.v - done}, order.price, order.side, order.type});
  }
  return out;
}

std::vector<Trade> MatchingEngine::on_tick(const Tick& tick) {
  std::vector<Trade> fills;
  std::vector<Working> next;
  next.reserve(working_.size());
  for (const Working& work : working_) {
    // Working 不是完整 Order，但撮合只用到 type/side/price/id 四个字段。
    Order probe;
    probe.id = work.ref;
    probe.type = work.type;
    probe.side = work.side;
    probe.price = work.limit;
    if (!crosses(probe, tick)) {
      next.push_back(work);
      continue;
    }
    auto trade = make_trade(probe, work.remaining, tick);
    if (!trade) continue;
    fills.push_back(*trade);
    Working updated = work;
    updated.remaining.v -= trade->qty.v;
    if (updated.remaining.v > 0) next.push_back(updated);
  }
  working_ = std::move(next);
  return fills;
}

void MatchingEngine::cancel(OrderId order_ref) noexcept {
  std::erase_if(working_, [order_ref](const Working& work) { return work.ref == order_ref; });
}

std::vector<OrderId> MatchingEngine::working_orders() const {
  std::vector<OrderId> refs;
  refs.reserve(working_.size());
  for (const Working& work : working_) refs.push_back(work.ref);
  return refs;
}

}  // namespace qft::simtrade
