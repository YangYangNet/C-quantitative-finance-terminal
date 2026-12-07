#include <qft/simtrade/matching_engine.hpp>
#include <qft/simtrade/scenario.hpp>
#include <qft/simtrade/sim_trader.hpp>

#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using namespace qft::domain;
using namespace qft::simtrade;

// OMS 侧镜像：只通过 apply_event 投影 SimTrader 投递的回报。
struct Oms {
  std::map<OrderId, OrderRequest> requests;
  std::map<OrderId, Order> orders;
  std::vector<OrderEvent> received;

  void register_request(OrderId ref, const OrderRequest& req) { requests.emplace(ref, req); }

  void on_report(const OrderEvent& ev) {
    const auto it = requests.find(ev.order_id);
    if (it == requests.end()) {
      throw std::logic_error("OMS 收到未登记的回报: ref=" + std::to_string(ev.order_id));
    }
    auto [order_it, inserted] = orders.try_emplace(
        ev.order_id, make_sim_order(ev.order_id, it->second, ev.ts));
    auto applied = apply_event(order_it->second, ev);
    if (!applied) {
      throw std::logic_error("OMS 拒绝回报: ref=" + std::to_string(ev.order_id) +
                             " seq=" + std::to_string(ev.seq) + " " + applied.error().message);
    }
    received.push_back(ev);
  }
};

template <class T>
std::string render(const T& v) {
  std::ostringstream os;
  if constexpr (std::is_same_v<T, OrderStatus>) {
    os << order_status_name(v);
  } else if constexpr (std::is_same_v<T, Side>) {
    os << static_cast<int>(v);
  } else if constexpr (std::is_same_v<T, Offset>) {
    os << static_cast<int>(v);
  } else if constexpr (std::is_same_v<T, OrderType>) {
    os << static_cast<int>(v);
  } else if constexpr (std::is_same_v<T, TimeInForce>) {
    os << static_cast<int>(v);
  } else if constexpr (std::is_same_v<T, HedgeFlag>) {
    os << static_cast<int>(v);
  } else if constexpr (std::is_same_v<T, Qty>) {
    os << v.v;
  } else if constexpr (std::is_same_v<T, Price>) {
    os << v.v.raw();
  } else if constexpr (std::is_same_v<T, Decimal>) {
    os << v.raw();
  } else if constexpr (std::is_same_v<T, ClientOrderId>) {
    os << v.view();
  } else if constexpr (std::is_same_v<T, Timestamp>) {
    os << v.time_since_epoch().count();
  } else if constexpr (std::is_same_v<T, std::vector<EventSeq>>) {
    for (const EventSeq seq : v) os << seq << ",";
  } else {
    os << v;
  }
  return os.str();
}

std::string describe_events(OrderId ref, const std::vector<OrderEvent>& events) {
  std::ostringstream os;
  for (const OrderEvent& ev : events) {
    if (ev.order_id != ref) continue;
    os << "  seq=" << ev.seq << " ts=" << ev.ts.time_since_epoch().count()
       << " type=" << event_type_name(ev.data);
    std::visit(
        [&](const auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, FillEvent>) {
            os << " cumulative=" << data.cumulative_qty.v
               << " price_raw=" << data.price.v.raw()
               << " trade_id=" << data.broker_trade_id;
          } else if constexpr (std::is_same_v<T, AckFillEvent>) {
            os << " cumulative=" << data.cumulative_qty.v
               << " price_raw=" << data.price.v.raw();
          } else if constexpr (std::is_same_v<T, RejectEvent> ||
                               std::is_same_v<T, SendFailEvent>) {
            os << " reason=" << data.reason;
          } else if constexpr (std::is_same_v<T, QueryEvent>) {
            os << " confirmed=" << order_status_name(data.confirmed)
               << " cumulative=" << data.cumulative_qty.v;
          }
        },
        ev.data);
    os << "\n";
  }
  if (os.str().empty()) os << "  (无事件)\n";
  return os.str();
}

template <class T>
bool check_field(const char* field, const T& expected, const T& actual, OrderId ref,
                 const std::string& history, const char* where) {
  if (expected == actual) return true;
  ADD_FAILURE() << where << " 第一处不一致: order_ref=" << ref << " 字段=" << field
                << " 期望=" << render(expected) << " 实际=" << render(actual)
                << "\n该订单事件序列:\n"
                << history;
  return false;
}

bool check_order_equal(const Order& expected, const Order& actual, OrderId ref,
                       const std::vector<OrderEvent>& events, const char* where) {
  const std::string history = describe_events(ref, events);
  if (!check_field("id", expected.id, actual.id, ref, history, where)) return false;
  if (!check_field("client_id", expected.client_id, actual.client_id, ref, history, where))
    return false;
  if (!check_field("instrument", expected.instrument, actual.instrument, ref, history, where))
    return false;
  if (!check_field("strategy", expected.strategy, actual.strategy, ref, history, where))
    return false;
  if (!check_field("side", expected.side, actual.side, ref, history, where)) return false;
  if (!check_field("offset", expected.offset, actual.offset, ref, history, where)) return false;
  if (!check_field("type", expected.type, actual.type, ref, history, where)) return false;
  if (!check_field("tif", expected.tif, actual.tif, ref, history, where)) return false;
  if (!check_field("hedge", expected.hedge, actual.hedge, ref, history, where)) return false;
  if (!check_field("qty", expected.qty, actual.qty, ref, history, where)) return false;
  if (!check_field("filled", expected.filled, actual.filled, ref, history, where)) return false;
  if (!check_field("price", expected.price, actual.price, ref, history, where)) return false;
  if (!check_field("stop_price", expected.stop_price, actual.stop_price, ref, history, where))
    return false;
  if (!check_field("avg_fill_price", expected.avg_fill_price, actual.avg_fill_price, ref, history,
                   where))
    return false;
  if (!check_field("status", expected.status, actual.status, ref, history, where)) return false;
  if (!check_field("created_ts", expected.created_ts, actual.created_ts, ref, history, where))
    return false;
  if (!check_field("submitted_ts", expected.submitted_ts, actual.submitted_ts, ref, history, where))
    return false;
  if (!check_field("acked_ts", expected.acked_ts, actual.acked_ts, ref, history, where))
    return false;
  if (!check_field("last_update_ts", expected.last_update_ts, actual.last_update_ts, ref, history,
                   where))
    return false;
  if (!check_field("reject_reason", expected.reject_reason, actual.reject_reason, ref, history,
                   where))
    return false;
  if (!check_field("applied_seqs", expected.applied_seqs, actual.applied_seqs, ref, history,
                   where))
    return false;
  if (!check_field("inconsistent_late_fill", expected.inconsistent_late_fill,
                   actual.inconsistent_late_fill, ref, history, where))
    return false;
  return true;
}

void run_range(SimTrader& trader, Oms& oms, const Scenario& scenario, std::size_t begin,
               std::size_t end, std::size_t& next_request) {
  for (std::size_t i = begin; i < end; ++i) {
    for (; next_request < scenario.requests.size() &&
           scenario.requests[next_request].submit_tick <= i;
         ++next_request) {
      const OrderRequest& req = scenario.requests[next_request];
      const OrderId predicted_ref = trader.cursor().last_order_ref + 1;
      oms.register_request(predicted_ref, req);
      const Tick& tick = scenario.ticks[std::min(req.submit_tick, scenario.ticks.size() - 1)];
      (void)trader.submit(req, tick);
    }
    trader.on_tick(scenario.ticks[i]);
  }
}

OrderStatus expected_status(ScenarioKind kind) {
  switch (kind) {
    case ScenarioKind::Reject:
    case ScenarioKind::RejectWithLateFill:
      return OrderStatus::Rejected;
    case ScenarioKind::CancelOnly:
    case ScenarioKind::PartialThenCancel:
      return OrderStatus::Canceled;
    case ScenarioKind::Expire:
      return OrderStatus::Expired;
    case ScenarioKind::FullFill:
    case ScenarioKind::PartialThenFull:
      return OrderStatus::Filled;
  }
  return OrderStatus::Unknown;
}

TEST(SimTradeScenario, FixedSeedIsReproducible) {
  const Scenario a = make_scenario();
  const Scenario b = make_scenario();
  EXPECT_EQ(a.requests.size(), 400U);
  EXPECT_EQ(scenario_fingerprint(a), scenario_fingerprint(b));
  // 提交顺序必须非降序：否则提交循环会被靠后 tick 的请求卡住，
  // 表面"剧本跑完"实际所有订单挤在最后一 tick（已踩过这个坑）。
  for (std::size_t i = 1; i < a.requests.size(); ++i) {
    ASSERT_GE(a.requests[i].submit_tick, a.requests[i - 1].submit_tick)
        << "submit_tick 回退于请求 " << i;
  }
  const Scenario other = make_scenario(ScenarioConfig{20261208, 400, 160});
  EXPECT_NE(scenario_fingerprint(a), scenario_fingerprint(other));
}

TEST(SimTradeAcceptance, A_TerminalStateMatchesTradesAndConservation) {
  const Scenario scenario = make_scenario();
  Oms oms;
  SimTrader trader({}, {}, [&](const OrderEvent& ev) { oms.on_report(ev); });
  std::size_t next = 0;
  run_range(trader, oms, scenario, 0, scenario.ticks.size(), next);
  trader.finalize(scenario.ticks.back());

  ASSERT_EQ(oms.orders.size(), 400U);
  ASSERT_EQ(trader.orders().size(), 400U);
  ASSERT_EQ(oms.received.size(), trader.events().size());

  for (const auto& [ref, expected] : trader.orders()) {
    const auto it = oms.orders.find(ref);
    ASSERT_NE(it, oms.orders.end()) << "OMS 缺少订单 ref=" << ref;
    check_order_equal(expected, it->second, ref, oms.received, "A-内存快照对齐");
    EXPECT_TRUE(expected.is_terminal()) << "ref=" << ref << " 剧本结束后仍非终态: "
                                        << order_status_name(expected.status);
  }

  // 剧本分类逐一验证：全成/撤/部分后撤/部分后全成/拒单/过期都真实发生。
  std::map<OrderStatus, std::size_t> status_counts;
  for (const auto& [ref, order] : oms.orders) {
    ++status_counts[order.status];
    const ScenarioKind kind = oms.requests.at(ref).kind;
    EXPECT_EQ(order.status, expected_status(kind))
        << "ref=" << ref << " kind=" << scenario_kind_name(kind)
        << " limit_raw=" << oms.requests.at(ref).limit.v.raw()
        << " type=" << static_cast<int>(oms.requests.at(ref).type)
        << " qty=" << oms.requests.at(ref).qty.v << " filled=" << order.filled.v
        << "\n事件序列:\n" << describe_events(ref, oms.received);
    if (kind == ScenarioKind::PartialThenCancel) {
      EXPECT_GT(order.filled.v, 0) << "ref=" << ref << " 未产生部分成交";
    }
    if (kind == ScenarioKind::RejectWithLateFill) {
      EXPECT_EQ(order.inconsistent_late_fill, 1U);
      EXPECT_EQ(order.filled.v, 0);  // 脏成交不许进入成交量
    }
  }
  EXPECT_GT(status_counts[OrderStatus::Filled], 0U);
  EXPECT_GT(status_counts[OrderStatus::Canceled], 0U);
  EXPECT_GT(status_counts[OrderStatus::Rejected], 0U);
  EXPECT_GT(status_counts[OrderStatus::Expired], 0U);

  // 守恒式：Σ订单成交量 == Σ成交明细增量 == 持仓绝对变化（持仓全部 Open）。
  std::map<OrderId, std::int64_t> traded_by_order;
  std::int64_t sum_trades = 0;
  std::int64_t position_delta = 0;
  std::int64_t abs_position_change = 0;
  for (const Trade& trade : trader.trades()) {
    traded_by_order[trade.order_ref] += trade.qty.v;
    sum_trades += trade.qty.v;
    const OrderRequest& req = oms.requests.at(trade.order_ref);
    const std::int64_t signed_qty = req.side == Side::Buy ? trade.qty.v : -trade.qty.v;
    position_delta += signed_qty;
    abs_position_change += std::abs(signed_qty);
  }
  std::int64_t sum_filled = 0;
  for (const auto& [ref, order] : oms.orders) {
    sum_filled += order.filled.v;
    const std::string history = describe_events(ref, oms.received);
    check_field("filled vs 成交明细累计", order.filled.v, traded_by_order[ref], ref, history,
                "A-守恒逐笔");
  }
  EXPECT_EQ(sum_filled, sum_trades) << "Σfilled=" << sum_filled << " Σ成交手数=" << sum_trades;
  // 买卖混合时净持仓会相互抵消，守恒的是逐笔绝对变化之和。
  EXPECT_EQ(abs_position_change, sum_trades)
      << "Σ|持仓变化|=" << abs_position_change << " Σ成交手数=" << sum_trades
      << " 净持仓变化=" << position_delta;
}

TEST(SimTradeAcceptance, B_RestartKeepsRefsIncreasingAndOldReportsAreIdempotent) {
  const Scenario scenario = make_scenario();
  Oms oms;
  std::size_t next = 0;
  const std::size_t split = scenario.ticks.size() / 2;
  TraderCursor saved{};
  OrderId last_first_ref{kInvalidOrder};
  {
    SimTrader first({}, {}, [&](const OrderEvent& ev) { oms.on_report(ev); });
    run_range(first, oms, scenario, 0, split, next);
    first.finalize(scenario.ticks[split - 1]);
    saved = first.cursor();
    last_first_ref = saved.last_order_ref;
    ASSERT_GT(last_first_ref, 0U);
  }

  SimTrader second({}, saved, [&](const OrderEvent& ev) { oms.on_report(ev); });
  const OrderId first_ref_second = second.cursor().last_order_ref + 1;
  run_range(second, oms, scenario, split, scenario.ticks.size(), next);
  second.finalize(scenario.ticks.back());

  EXPECT_GT(first_ref_second, last_first_ref) << "重启后 OrderRef 回退";
  EXPECT_EQ(second.cursor().last_order_ref, 400U);
  for (const OrderId ref : second.events() | std::views::transform([](const OrderEvent& ev) {
                               return ev.order_id;
                             })) {
    ASSERT_GE(ref, first_ref_second);
  }

  // 旧回报整批重投：状态、成交量、事件记录都不变。
  const auto before = oms.orders;
  const auto old_reports = oms.received;  // 必须拷贝：on_report 会向 received 追加
  const std::size_t event_count = old_reports.size();
  for (const OrderEvent& ev : old_reports) oms.on_report(ev);
  EXPECT_EQ(oms.received.size(), event_count * 2);  // 投递了，但账不变
  for (const auto& [ref, snapshot] : before) {
    check_order_equal(snapshot, oms.orders.at(ref), ref, oms.received, "B-旧回报重投");
  }

  // 更老的 seq 也直接跳过。
  OrderEvent stale = oms.received.front();
  stale.seq = 1;
  oms.on_report(stale);
  for (const auto& [ref, snapshot] : before) {
    check_order_equal(snapshot, oms.orders.at(ref), ref, oms.received, "B-过期回报");
  }
}

TEST(SimTradeAcceptance, C_ReplayEqualsOnlineAndIgnoresDuplicatesOrOutOfOrder) {
  const Scenario scenario = make_scenario();
  Oms oms;
  SimTrader trader({}, {}, [&](const OrderEvent& ev) { oms.on_report(ev); });
  std::size_t next = 0;
  run_range(trader, oms, scenario, 0, scenario.ticks.size(), next);
  trader.finalize(scenario.ticks.back());

  // 按 seq 重放：逐订单与在线终态逐字段一致。
  for (const auto& [ref, online] : oms.orders) {
    const OrderRequest& req = oms.requests.at(ref);
    const Tick& at = scenario.ticks[std::min(req.submit_tick, scenario.ticks.size() - 1)];
    std::vector<OrderEvent> own;
    for (const OrderEvent& ev : oms.received) {
      if (ev.order_id == ref) own.push_back(ev);
    }
    auto replayed = replay_events(make_sim_order(ref, req, at.ts), own);
    ASSERT_TRUE(replayed.has_value()) << "ref=" << ref << " " << replayed.error().message;
    check_order_equal(online, replayed.value(), ref, oms.received, "C-在线vs重放");

    // 乱序输入排序后仍一致。
    std::reverse(own.begin(), own.end());
    auto shuffled = replay_events(make_sim_order(ref, req, at.ts), own);
    ASSERT_TRUE(shuffled.has_value()) << "ref=" << ref << " " << shuffled.error().message;
    check_order_equal(online, shuffled.value(), ref, oms.received, "C-乱序重放");

    // 重复投递：同 seq 再放一次不改终态。
    own.push_back(own.back());
    auto duplicated = replay_events(make_sim_order(ref, req, at.ts), own);
    ASSERT_TRUE(duplicated.has_value());
    check_order_equal(online, duplicated.value(), ref, oms.received, "C-重复投递");
  }

  // 在线镜像本身同样幂等。
  const auto before = oms.orders;
  const auto old_reports = oms.received;  // 拷贝后再遍历，避免迭代器失效
  for (const OrderEvent& ev : old_reports) oms.on_report(ev);
  for (const auto& [ref, snapshot] : before) {
    check_order_equal(snapshot, oms.orders.at(ref), ref, oms.received, "C-在线重复投递");
  }
}

}  // namespace
