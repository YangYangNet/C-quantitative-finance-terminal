#include <qft/storage/trade_store.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace qft::storage {
namespace {

using qft::core::Result;
using qft::domain::FillEvent;
using qft::domain::OrderEvent;
using qft::domain::OrderId;

Result<std::map<OrderId, StoredOrderRow>> index_snapshots(const OrderStore& store,
                                                          std::size_t limit) {
  auto snapshots = store.load_order_rows(limit);
  if (!snapshots) return Result<std::map<OrderId, StoredOrderRow>>::fail(snapshots.error());
  std::map<OrderId, StoredOrderRow> by_ref;
  for (const StoredOrderRow& row : *snapshots) {
    by_ref.emplace(static_cast<OrderId>(row.order_ref), row);
  }
  return Result<std::map<OrderId, StoredOrderRow>>::ok(std::move(by_ref));
}

// 把一段（升序）FillEvent 投成成交行；last_cumulative 允许带入窗口前的基线。
void project(const std::vector<OrderEvent>& events,
             const std::map<OrderId, StoredOrderRow>& by_ref,
             std::map<OrderId, std::int64_t>* last_cumulative,
             std::map<std::string, std::size_t>* row_by_trade_id,
             std::vector<TradeRow>* trades) {
  for (const OrderEvent& event : events) {
    const auto* fill = std::get_if<FillEvent>(&event.data);
    if (fill == nullptr) continue;
    const std::int64_t previous = (*last_cumulative)[event.order_id];
    const std::int64_t delta = fill->cumulative_qty.v - previous;
    if (delta <= 0) continue;
    (*last_cumulative)[event.order_id] = fill->cumulative_qty.v;

    if (!fill->broker_trade_id.empty()) {
      const auto existing = row_by_trade_id->find(fill->broker_trade_id);
      if (existing != row_by_trade_id->end()) {
        TradeRow& row = (*trades)[existing->second];
        row.qty += delta;
        row.cumulative_qty = fill->cumulative_qty.v;
        row.price_raw = fill->price.v.raw();
        row.ts_ns = event.ts.time_since_epoch().count();
        continue;
      }
    }

    TradeRow row;
    row.seq = event.seq;
    row.order_id = event.order_id;
    row.ts_ns = event.ts.time_since_epoch().count();
    row.broker_trade_id = fill->broker_trade_id;
    row.qty = delta;
    row.cumulative_qty = fill->cumulative_qty.v;
    row.price_raw = fill->price.v.raw();
    const auto it = by_ref.find(event.order_id);
    if (it != by_ref.end()) {
      row.client_tag = it->second.client_tag;
      row.instrument = it->second.instrument;
      row.instrument_symbol = it->second.instrument_symbol;
      row.side = it->second.side;
      row.offset = it->second.offset;
    }
    if (!row.broker_trade_id.empty()) {
      row_by_trade_id->emplace(row.broker_trade_id, trades->size());
    }
    trades->push_back(std::move(row));
  }
}

}  // namespace

Result<std::vector<TradeRow>> load_trades(const OrderStore& store) {
  auto events = store.load_events();
  if (!events) return Result<std::vector<TradeRow>>::fail(events.error());
  auto by_ref = index_snapshots(store, 0);
  if (!by_ref) return Result<std::vector<TradeRow>>::fail(by_ref.error());

  std::vector<TradeRow> trades;
  std::map<OrderId, std::int64_t> last_cumulative;
  std::map<std::string, std::size_t> row_by_trade_id;
  project(*events, *by_ref, &last_cumulative, &row_by_trade_id, &trades);
  return Result<std::vector<TradeRow>>::ok(std::move(trades));
}

Result<std::vector<TradeRow>> load_recent_trades(const OrderStore& store, std::size_t limit) {
  if (limit == 0) return load_trades(store);
  // 只看最近 limit 条 fill；SQL 层 DESC LIMIT，返回时已经是升序。
  auto events = store.load_event_rows(limit, "fill");
  if (!events) return Result<std::vector<TradeRow>>::fail(events.error());
  auto by_ref = index_snapshots(store, limit);
  if (!by_ref) return Result<std::vector<TradeRow>>::fail(by_ref.error());

  std::vector<OrderEvent> decoded_events;
  decoded_events.reserve(events->size());
  for (const StoredEventRow& row : *events) {
    auto decoded = qft::storage::decode_event_payload(row.payload);
    if (!decoded) return Result<std::vector<TradeRow>>::fail(decoded.error());
    decoded_events.push_back(
        OrderEvent{static_cast<qft::domain::EventSeq>(row.event_seq),
                   static_cast<OrderId>(row.order_ref),
                   qft::core::Timestamp{std::chrono::nanoseconds{row.ts_ns}}, std::move(*decoded)});
  }

  std::map<OrderId, std::int64_t> last_cumulative;
  std::set<OrderId> seen;
  for (const OrderEvent& event : decoded_events) {
    if (!seen.insert(event.order_id).second) continue;
    auto baseline = store.load_event_row_before(event.order_id, event.seq, "fill");
    if (!baseline) return Result<std::vector<TradeRow>>::fail(baseline.error());
    if (!baseline->has_value()) continue;
    auto decoded = qft::storage::decode_event_payload(baseline->value().payload);
    if (!decoded) return Result<std::vector<TradeRow>>::fail(decoded.error());
    const auto* fill = std::get_if<FillEvent>(&*decoded);
    if (fill != nullptr) last_cumulative[event.order_id] = fill->cumulative_qty.v;
  }

  std::vector<TradeRow> trades;
  std::map<std::string, std::size_t> row_by_trade_id;
  project(decoded_events, *by_ref, &last_cumulative, &row_by_trade_id, &trades);
  if (trades.size() > limit) {
    trades.erase(trades.begin(), trades.end() - static_cast<std::ptrdiff_t>(limit));
  }
  return Result<std::vector<TradeRow>>::ok(std::move(trades));
}

}  // namespace qft::storage
