#include <qft/storage/trade_store.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <utility>

namespace qft::storage {
namespace {

using qft::core::Result;
using qft::domain::FillEvent;
using qft::domain::OrderEvent;
using qft::domain::OrderId;

}  // namespace

Result<std::vector<TradeRow>> load_trades(const OrderStore& store) {
  auto events = store.load_events();
  if (!events) return Result<std::vector<TradeRow>>::fail(events.error());
  auto snapshots = store.load_order_rows();
  if (!snapshots) return Result<std::vector<TradeRow>>::fail(snapshots.error());

  std::map<OrderId, StoredOrderRow> by_ref;
  for (const StoredOrderRow& row : *snapshots) {
    by_ref.emplace(static_cast<OrderId>(row.order_ref), row);
  }

  std::vector<TradeRow> trades;
  // 累计量是订单级的（CTP VolumeTraded），必须按 order_ref 推进；
  // 同一 TradeID 再次带来增长时，把增量并回已有那一行，不能凭空多出一笔。
  std::map<OrderId, std::int64_t> last_cumulative;
  std::map<std::string, std::size_t> row_by_trade_id;
  for (const OrderEvent& event : *events) {
    const auto* fill = std::get_if<FillEvent>(&event.data);
    if (fill == nullptr) continue;
    const std::int64_t previous = last_cumulative[event.order_id];
    const std::int64_t delta = fill->cumulative_qty.v - previous;
    if (delta <= 0) continue;
    last_cumulative[event.order_id] = fill->cumulative_qty.v;

    if (!fill->broker_trade_id.empty()) {
      const auto existing = row_by_trade_id.find(fill->broker_trade_id);
      if (existing != row_by_trade_id.end()) {
        TradeRow& row = trades[existing->second];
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
      row.side = it->second.side;
      row.offset = it->second.offset;
    }
    if (!row.broker_trade_id.empty()) {
      row_by_trade_id.emplace(row.broker_trade_id, trades.size());
    }
    trades.push_back(std::move(row));
  }
  return Result<std::vector<TradeRow>>::ok(std::move(trades));
}

}  // namespace qft::storage
