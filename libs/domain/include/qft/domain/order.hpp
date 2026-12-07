#pragma once

#include <qft/domain/ids.hpp>

#include <cstdint>
#include <string>
#include <vector>

// 订单领域类型：docs/architecture/domain-model.md §6 的代码化。
// 不含任何 Qt / duckdb / CTP / storage 类型；时间用 core 的 UTC 纳秒，
// 金额用 core 的 1e-8 定点，回测侧将来可直接复用（ADR-026）。
namespace qft::domain {

enum class Side : std::uint8_t { Buy, Sell };
enum class Offset : std::uint8_t { Open, Close, CloseToday, Auto };
enum class OrderType : std::uint8_t { Market, Limit, Stop, StopLimit };
enum class TimeInForce : std::uint8_t { Day, IOC, FOK, GTC };
enum class HedgeFlag : std::uint8_t { Speculation, Hedge, Arbitrage };

// 完整状态集：含文档状态图里的 PendingSubmit/Unknown/Expired。
// 终态为 Filled / Canceled / Rejected / Expired，不可再迁移。
enum class OrderStatus : std::uint8_t {
  Created,
  PendingSubmit,
  Submitted,
  Accepted,
  PartiallyFilled,
  PendingCancel,
  Unknown,
  Filled,
  Canceled,
  Rejected,
  Expired,
};

[[nodiscard]] bool is_terminal(OrderStatus status) noexcept;
[[nodiscard]] std::string_view order_status_name(OrderStatus status) noexcept;

struct Order {
  OrderId id{kInvalidOrder};
  ClientOrderId client_id{};
  InstrumentId instrument{kInvalidInstrument};
  StrategyId strategy{0};

  Side side{Side::Buy};
  Offset offset{Offset::Auto};
  OrderType type{OrderType::Limit};
  TimeInForce tif{TimeInForce::Day};
  HedgeFlag hedge{HedgeFlag::Speculation};

  Qty qty{0};
  Qty filled{0};
  // 已累计成交中还没有权威成交价的部分。CTP OnRtnOrder 先推累计量（价格传 0）
  // 再推 OnRtnTrade 时，若只用 filled 当定价进度，后到的成交会因 cum<=filled
  // 被跳过、均价永远是 0。这里单独记"未定价数量"，与 filled 一起构成定价进度。
  Qty unpriced_filled{0};
  Price price{};
  Price stop_price{};
  // 加权均价只覆盖已定价的 (filled - unpriced_filled) 手。
  Decimal avg_fill_price{};

  OrderStatus status{OrderStatus::Created};
  Timestamp created_ts{};
  Timestamp submitted_ts{};
  Timestamp acked_ts{};
  Timestamp last_update_ts{};
  std::string reject_reason;  // 仅 Rejected 时非空

  // 已应用的事件序号：幂等键。重复投递同一 seq 直接跳过，不改状态也不累计成交量。
  // 按 event_seq 排序重放时与在线收敛到同一终态（验收 C）。
  std::vector<EventSeq> applied_seqs{};

  // 已忽略的脏事件数（目前仅"Rejected 后迟到成交"）：计数而不报错，
  // 让单条脏回报不会让整场对账回放中断（ADR-026）。随 applied_seqs 一起回放。
  std::uint64_t inconsistent_late_fill{0};

  [[nodiscard]] bool is_terminal() const noexcept { return qft::domain::is_terminal(status); }
  [[nodiscard]] bool has_seq(EventSeq seq) const noexcept;
};

/// 新订单工厂：qty>0 且价格对齐由调用方/RiskGate 保证；这里只构造 Created 态。
[[nodiscard]] Order make_order(OrderId id, ClientOrderId client_id, InstrumentId instrument,
                               Side side, Offset offset, OrderType type, Qty qty, Price price,
                               Timestamp created_ts);

}  // namespace qft::domain
