#pragma once

#include <qft/simtrade/scenario.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// 撮合规则：市价立刻全额成交；限价穿越时以 tick.last 成交（不劣于限价），
// 每次最多吃 max_fill_per_tick 手，剩余挂单等后续 tick。未穿越的挂单可撤/过期。
// 引擎只产生增量成交明细，累计量/均价交给 domain::apply_event 计算。
namespace qft::simtrade {

struct Trade {
  OrderId order_ref{kInvalidOrder};
  Qty qty{0};  // 本次增量手数，不是累计量
  Price price{};
  Timestamp ts{};
  std::string trade_id{};
};

struct MatchingConfig {
  Price tick_size{Decimal::from_raw(1'000'000)};  // 0.01
  std::int64_t market_slippage_bps{1};
  Qty max_fill_per_tick{3};
  std::uint32_t seed{20261207};
};

struct SubmitOutcome {
  bool rejected{false};
  std::string reject_reason{};
  std::vector<Trade> fills{};
};

class MatchingEngine {
 public:
  explicit MatchingEngine(MatchingConfig cfg = {});

  void reset();

  [[nodiscard]] SubmitOutcome submit(const Order& order, const Tick& tick);
  [[nodiscard]] std::vector<Trade> on_tick(const Tick& tick);
  void cancel(OrderId order_ref) noexcept;

  [[nodiscard]] std::vector<OrderId> working_orders() const;
  [[nodiscard]] const std::vector<Trade>& trades() const noexcept { return trades_; }

 private:
  struct Working {
    OrderId ref{kInvalidOrder};
    Qty remaining{0};
    Price limit{};
    Side side{Side::Buy};
    OrderType type{OrderType::Limit};
  };

  [[nodiscard]] bool crosses(const Order& order, const Tick& tick) const noexcept;
  [[nodiscard]] std::int64_t fill_price_raw(const Order& order, const Tick& tick) const noexcept;
  [[nodiscard]] std::optional<Trade> make_trade(const Order& order, Qty remaining,
                                                const Tick& tick);

  MatchingConfig cfg_;
  std::vector<Working> working_;
  std::vector<Trade> trades_;
  std::uint64_t next_trade_id_{1};
};

}  // namespace qft::simtrade
