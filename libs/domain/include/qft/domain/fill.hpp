#pragma once

#include <qft/domain/ids.hpp>
#include <qft/domain/order.hpp>

#include <string>

// 成交流水：docs/architecture/domain-model.md §6.2。
// 去重键 broker_trade_id（CTP TradeID）；无该字段的源用
// (order_id, price, qty, ts) 哈希兜底（由适配器生成稳定的合成 ID）。
namespace qft::domain {

struct Fill {
  FillId id{0};
  OrderId order_id{kInvalidOrder};
  InstrumentId instrument{kInvalidInstrument};
  Side side{Side::Buy};
  Offset offset{Offset::Open};
  Price price{};
  Qty qty{0};
  Money fee{};
  Timestamp ts{};
  std::string broker_trade_id;

  [[nodiscard]] std::string dedup_key() const;
};

}  // namespace qft::domain
