#pragma once

#include <qft/simtrade/matching_engine.hpp>
#include <qft/simtrade/scenario.hpp>

#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <vector>

// TraderPort 的模拟实现：submit / cancel / query + 回报投递。
// 只依赖 qft_domain + qft_core；不碰 engine / DuckDB / CTP（ADR-026）。
// OrderRef 与 event_seq 都带游标，重建实例即可模拟断线重启而不回退序号。
namespace qft::simtrade {

struct TraderCursor {
  OrderId last_order_ref{kInvalidOrder};
  EventSeq last_event_seq{0};
};

// OMS 侧拿到回报后，用同一函数重建种子订单再 apply_event，保证重放可比。
[[nodiscard]] Order make_sim_order(OrderId ref, const OrderRequest& req, Timestamp ts);

class SimTrader {
 public:
  using ReportSink = std::function<void(const OrderEvent&)>;

  explicit SimTrader(MatchingConfig cfg = {}, TraderCursor cursor = {}, ReportSink sink = {});

  // 提交剧本中 submit_tick <= tick_index 的订单；next_request 在重启后继续传递。
  [[nodiscard]] std::size_t submit_due(const Scenario& scenario, std::size_t tick_index,
                                       std::size_t& next_request);

  [[nodiscard]] OrderId submit(const OrderRequest& req, const Tick& tick);
  [[nodiscard]] bool cancel(OrderId order_ref, const Tick& tick);
  [[nodiscard]] const Order* query(OrderId order_ref) const;

  // 推进一根行情，撮合挂单并投递成交回报。
  void on_tick(const Tick& tick);
  // 收盘：仍挂单的订单发 ExpireEvent，保证全剧终态。
  void finalize(const Tick& tick);

  void set_report_sink(ReportSink sink);

  [[nodiscard]] const std::map<OrderId, Order>& orders() const noexcept { return orders_; }
  [[nodiscard]] const std::map<OrderId, OrderRequest>& submitted_requests() const noexcept {
    return submitted_;
  }
  [[nodiscard]] const std::vector<OrderEvent>& events() const noexcept { return events_; }
  [[nodiscard]] const std::vector<Trade>& trades() const noexcept { return engine_.trades(); }
  [[nodiscard]] TraderCursor cursor() const noexcept { return cursor_; }

 private:
  OrderEvent emit_and_apply(OrderId ref, const Tick& tick, OrderEventData data);
  void emit_fill(OrderId ref, const Tick& tick, const Trade& trade);

  MatchingEngine engine_;
  TraderCursor cursor_;
  ReportSink sink_;
  std::map<OrderId, Order> orders_;
  std::map<OrderId, OrderRequest> submitted_;
  std::vector<OrderEvent> events_;
};

}  // namespace qft::simtrade
