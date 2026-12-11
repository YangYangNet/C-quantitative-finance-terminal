#pragma once

#include <qft/core/result.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/storage/order_store.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// 成交只读投影：把 order_events 里的 FillEvent 折成“逐笔成交”行，供桌面端
// 委托/成交表与结算对账共用。它不另开数据库，也不重复记账——OrderStore 仍是
// 唯一权威；这里的 qty 是本次增量（cumulative_qty - 上一次累计量）。
//
// 口径与 ADR-036 一致：TradeID 是跨重启对账键。没有 TradeID 的回报按
// (order_ref, event_seq) 兜底，界面会显示“—”，不能拿 OrderRef 冒充 TradeID。
namespace qft::storage {

struct TradeRow {
  qft::domain::EventSeq seq{0};
  qft::domain::OrderId order_id{0};
  std::int64_t ts_ns{0};
  std::string client_tag;
  std::string instrument;       // 来自 orders 快照；老库可能为空
  std::optional<std::string> instrument_symbol;  // instrument_refs 的可读代码
  std::string broker_trade_id;  // 空 = 柜台未给 TradeID
  std::int64_t qty{0};          // 本次增量手数，>0
  std::int64_t cumulative_qty{0};
  std::int64_t price_raw{0};  // 1e-8 定点成交价
  std::optional<std::int64_t> side;
  std::optional<std::int64_t> offset;
};

// 按 event_seq 升序返回成交行。累计量倒退（重复/迟到回报）不产生新行；
// 同一 TradeID 的累计量增长会更新为新的增量。订单快照缺字段时 side/offset
// 保持 nullopt，调用方必须显示“未记录”。
[[nodiscard]] qft::core::Result<std::vector<TradeRow>> load_trades(const OrderStore& store);
// UI 路径：SQL 层只取最近 limit 条 fill，并为每个订单取窗口前最后一条 fill
// 作为累计量基线，避免“全表读出来再截断”。结果仍是准确的增量手数。
[[nodiscard]] qft::core::Result<std::vector<TradeRow>> load_recent_trades(
    const OrderStore& store, std::size_t limit);

}  // namespace qft::storage
