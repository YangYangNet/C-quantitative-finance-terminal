#include <qft/simtrade/matching_engine.hpp>
#include <qft/simtrade/scenario.hpp>
#include <qft/simtrade/sim_trader.hpp>

#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/domain/risk_gate.hpp>
#include <qft/core/result.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/storage/trade_store.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

using namespace qft::domain;
using namespace qft::simtrade;
using qft::storage::OrderStore;
using qft::storage::recover_orders;

struct TempDb {
  std::filesystem::path path;

  TempDb()
      : path(std::filesystem::temp_directory_path() /
             ("qft_order_store_" +
              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
              ".db")) {}

  ~TempDb() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::remove(std::string{path.string()} + "-wal", ec);
    std::filesystem::remove(std::string{path.string()} + "-shm", ec);
  }
};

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

std::string join_problems(const std::vector<std::string>& problems) {
  std::ostringstream os;
  for (const std::string& problem : problems) os << problem << "\n";
  return os.str();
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

// 验收 B 的第一半（B1）：OrderRef 不回退 + 旧回报幂等。
// 这里销毁的是 SimTrader，OMS 仍在内存里复用；它**没有**验证
// "新进程 + 空 OMS + 从 order_events 按 seq 重放 + 与 orders 快照逐字段比对"。
// 恢复路径是 B'，见本文件 BPrime_*，依赖 SQLite order_store 落地后才成立。
TEST(SimTradeAcceptance, B1_RefMonotonicAndOldReportsIdempotent) {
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

TEST(OrderStore, EventPayloadRoundTripAndCorruption) {
  const std::vector<OrderEventData> all{
      SubmitEvent{}, SentEvent{}, SendFailEvent{"send-fail"}, AckEvent{},
      AckFillEvent{Qty{3}, Price{Decimal::from_raw(7)}, 1}, RejectEvent{"rejected"},
      TimeoutEvent{}, FillEvent{Qty{2}, Price{Decimal::from_raw(9)}, "t-2", 2}, CancelEvent{},
      CanceledEvent{}, ExpireEvent{},
      QueryEvent{OrderStatus::Filled, Qty{1}, Price{Decimal::from_raw(11)}, "queried"}};
  for (const OrderEventData& data : all) {
    auto bytes = qft::storage::encode_event_payload(data);
    ASSERT_TRUE(bytes.has_value()) << bytes.error().message;
    auto decoded = qft::storage::decode_event_payload(*bytes);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(decoded->index(), data.index());
    EXPECT_EQ(event_type_name(*decoded), event_type_name(data));
  }
  const std::vector<std::uint8_t> truncated{7, 1, 2};
  EXPECT_FALSE(qft::storage::decode_event_payload(truncated).has_value());
  const std::vector<std::uint8_t> unknown{99};
  EXPECT_FALSE(qft::storage::decode_event_payload(unknown).has_value());
}

// P1 对账表需要方向/开平/数量/限价/创建时间；这些字段以前只在内存 Order 里，
// 重启后界面只能显示“未记录”。写库必须留下真值，老库留 NULL 也不能伪造。
TEST(OrderStore, SnapshotKeepsUiFieldsAndLatestDailyReport) {
  TempDb db;
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  const Timestamp ts{std::chrono::nanoseconds{1000000000}};
  Order order = make_order(7001, ClientOrderId{"ui-1"}, InstrumentId{42}, Side::Sell,
                           Offset::CloseToday, OrderType::Limit, Qty{5},
                           Price{Decimal::from_raw(3500 * Decimal::kScale)}, ts);
  order.filled.v = 2;
  order.status = OrderStatus::PartiallyFilled;
  order.last_update_ts = ts;
  const OrderEvent fill{1, order.id, ts,
                        FillEvent{Qty{2}, Price{Decimal::from_raw(3501 * Decimal::kScale)},
                                  "trade-ui-1", 1}};
  auto written = store.write_batch({fill}, {order});
  ASSERT_TRUE(written.has_value()) << written.error().message;
  auto ref_saved = store.save_instrument_ref(order.instrument, "rb2610", "SHFE");
  ASSERT_TRUE(ref_saved.has_value()) << ref_saved.error().message;

  auto rows = store.load_order_rows();
  ASSERT_TRUE(rows.has_value()) << rows.error().message;
  ASSERT_EQ(rows->size(), 1U);
  ASSERT_TRUE(rows->front().side.has_value());
  EXPECT_EQ(*rows->front().side, static_cast<std::int64_t>(Side::Sell));
  ASSERT_TRUE(rows->front().offset.has_value());
  EXPECT_EQ(*rows->front().offset, static_cast<std::int64_t>(Offset::CloseToday));
  ASSERT_TRUE(rows->front().qty.has_value());
  EXPECT_EQ(*rows->front().qty, 5);
  ASSERT_TRUE(rows->front().limit_price_raw.has_value());
  EXPECT_EQ(*rows->front().limit_price_raw, order.price.v.raw());
  ASSERT_TRUE(rows->front().created_ts_ns.has_value());
  EXPECT_EQ(*rows->front().created_ts_ns, 1000000000);
  ASSERT_TRUE(rows->front().instrument_symbol.has_value());
  EXPECT_EQ(*rows->front().instrument_symbol, "rb2610");

  auto latest = store.load_latest_daily_report();
  ASSERT_TRUE(latest.has_value()) << latest.error().message;
  EXPECT_FALSE(latest->has_value());
  auto saved = store.save_daily_report("20261210", "{\"positions\":[]}");
  ASSERT_TRUE(saved.has_value()) << saved.error().message;
  latest = store.load_latest_daily_report();
  ASSERT_TRUE(latest.has_value()) << latest.error().message;
  ASSERT_TRUE(latest->has_value());
  EXPECT_EQ(latest->value().trading_day, "20261210");
  EXPECT_EQ(latest->value().payload, "{\"positions\":[]}");
}

TEST(TradeStore, ProjectsFillDeltasByOrderAndMergesRepeatedTradeId) {
  TempDb db;
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  const Timestamp ts{std::chrono::nanoseconds{2000000000}};
  Order order = make_order(7101, ClientOrderId{"trade-1"}, InstrumentId{43}, Side::Buy,
                           Offset::Open, OrderType::Limit, Qty{9},
                           Price{Decimal::from_raw(4000 * Decimal::kScale)}, ts);
  order.status = OrderStatus::Filled;
  order.filled.v = 6;
  order.last_update_ts = ts;
  const auto price = Price{Decimal::from_raw(4001 * Decimal::kScale)};
  const std::vector<OrderEvent> events{
      {1, order.id, ts, FillEvent{Qty{2}, price, "t-1", 1}},
      {2, order.id, ts, FillEvent{Qty{4}, price, "t-1", 1}},  // 同一 TradeID 累计量增长
      {3, order.id, ts, FillEvent{Qty{4}, price, "t-1", 1}},  // 迟到重复，无新成交
      {4, order.id, ts, FillEvent{Qty{6}, price, "t-2", 1}},
      {5, order.id, ts, FillEvent{Qty{5}, price, "t-3", 1}},  // 累计量倒退，拒绝
  };
  auto written = store.write_batch(events, {order});
  ASSERT_TRUE(written.has_value()) << written.error().message;

  auto trades = qft::storage::load_trades(store);
  ASSERT_TRUE(trades.has_value()) << trades.error().message;
  ASSERT_EQ(trades->size(), 2U);
  EXPECT_EQ((*trades)[0].broker_trade_id, "t-1");
  EXPECT_EQ((*trades)[0].qty, 4);
  EXPECT_EQ((*trades)[0].cumulative_qty, 4);
  EXPECT_EQ((*trades)[0].instrument, "43");
  ASSERT_TRUE((*trades)[0].side.has_value());
  EXPECT_EQ(*(*trades)[0].side, static_cast<std::int64_t>(Side::Buy));
  EXPECT_EQ((*trades)[1].broker_trade_id, "t-2");
  EXPECT_EQ((*trades)[1].qty, 2);
  EXPECT_EQ((*trades)[1].price_raw, price.v.raw());

  // 窗口查询必须用窗口前的累计量做基线，否则第一笔可见成交的手数会翻倍。
  auto recent = qft::storage::load_recent_trades(store, 2);
  ASSERT_TRUE(recent.has_value()) << recent.error().message;
  ASSERT_EQ(recent->size(), 1U);
  EXPECT_EQ(recent->front().broker_trade_id, "t-2");
  EXPECT_EQ(recent->front().qty, 2);
}

TEST(OrderStore, ReadOnlyOpenNeverCreatesDatabase) {
  TempDb db;
  std::error_code ec;
  EXPECT_FALSE(std::filesystem::exists(db.path, ec));
  auto opened = OrderStore::open_read_only(db.path);
  EXPECT_FALSE(opened.has_value());
  EXPECT_FALSE(std::filesystem::exists(db.path, ec)) << "只读打开竟然创建了数据库文件";
}

// 验收 B 的第二半（B'）：新进程语义——空 OMS、从 SQLite 事件表按 seq 重建、
// 与 orders 快照逐字段比对；重复写幂等；快照被污染时拒绝启动。
TEST(SimTradeAcceptance, BPrime_EmptyOmsRecoversFromSqliteAndRejectsCorruptedSnapshot) {
  const Scenario scenario = make_scenario();
  TempDb db;  // 先声明：析构顺序在 store 之后，避免先删库再关连接
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  Oms oms;
  std::vector<OrderEvent> fresh;
  SimTrader trader({}, {}, [&](const OrderEvent& ev) {
    oms.on_report(ev);
    fresh.push_back(ev);
  });
  auto flush = [&]() {
    if (fresh.empty()) return;
    std::vector<Order> changed;
    changed.reserve(fresh.size());
    for (const OrderEvent& ev : fresh) changed.push_back(oms.orders.at(ev.order_id));
    auto written = store.write_batch(fresh, changed);
    ASSERT_TRUE(written.has_value()) << written.error().message;
    fresh.clear();
  };

  std::size_t next = 0;
  for (std::size_t i = 0; i < scenario.ticks.size(); ++i) {
    for (; next < scenario.requests.size() && scenario.requests[next].submit_tick <= i; ++next) {
      const OrderRequest& req = scenario.requests[next];
      const OrderId predicted = trader.cursor().last_order_ref + 1;
      oms.register_request(predicted, req);
      (void)trader.submit(req,
                          scenario.ticks[std::min(req.submit_tick, scenario.ticks.size() - 1)]);
    }
    trader.on_tick(scenario.ticks[i]);
    flush();
  }
  trader.finalize(scenario.ticks.back());
  flush();

  const std::size_t event_count = oms.received.size();
  auto counted = store.event_count();
  ASSERT_TRUE(counted.has_value()) << counted.error().message;
  EXPECT_EQ(*counted, event_count);
  ASSERT_EQ(oms.orders.size(), 400U);
  ASSERT_EQ(event_count, trader.events().size());

  // 同一批事件与快照再写一次：event_seq 冲突被忽略，行数与在线终态都不变。
  std::vector<Order> all_orders;
  all_orders.reserve(oms.orders.size());
  for (const auto& [ref, order] : oms.orders) {
    (void)ref;
    all_orders.push_back(order);
  }
  auto duplicate = store.write_batch(oms.received, all_orders);
  ASSERT_TRUE(duplicate.has_value()) << duplicate.error().message;
  auto after_duplicate = store.event_count();
  ASSERT_TRUE(after_duplicate.has_value()) << after_duplicate.error().message;
  EXPECT_EQ(*after_duplicate, event_count) << "重复投递改变了事件行数";

  const auto seed = [&](OrderId ref, std::string_view, std::string_view) -> qft::core::Result<Order> {
    const auto it = oms.requests.find(ref);
    if (it == oms.requests.end()) {
      return qft::core::Result<Order>::fail(qft::core::make_error(
          qft::core::Status::internal_error, "剧本缺少 ref=" + std::to_string(ref)));
    }
    const Tick& at = scenario.ticks[std::min(it->second.submit_tick, scenario.ticks.size() - 1)];
    return qft::core::Result<Order>::ok(make_sim_order(ref, it->second, at.ts));
  };

  auto recovered = recover_orders(store, seed);
  ASSERT_TRUE(recovered.has_value()) << recovered.error().message;
  EXPECT_EQ(recovered->inconsistent_recovery, 0U) << join_problems(recovered->problems);
  ASSERT_TRUE(recovered->ok()) << join_problems(recovered->problems);
  ASSERT_EQ(recovered->orders.size(), oms.orders.size());
  for (const auto& [ref, online] : oms.orders) {
    const auto it = recovered->orders.find(ref);
    ASSERT_NE(it, recovered->orders.end()) << "恢复缺少订单 ref=" << ref;
    check_order_equal(online, it->second, ref, oms.received, "B'-空OMS从SQLite重放");
  }

  // 污染 orders 快照表的 filled 字段：恢复必须计数并拒绝启动，不静默带病运行。
  const OrderId first_ref = oms.orders.begin()->first;
  Order corrupted = oms.orders.at(first_ref);
  ++corrupted.filled.v;
  auto poison = store.write_batch({}, {corrupted});
  ASSERT_TRUE(poison.has_value()) << poison.error().message;
  auto bad = recover_orders(store, seed);
  ASSERT_TRUE(bad.has_value()) << bad.error().message;
  EXPECT_GT(bad->inconsistent_recovery, 0U);
  EXPECT_FALSE(bad->ok());
  const bool reported_filled =
      std::any_of(bad->problems.begin(), bad->problems.end(), [](const std::string& problem) {
        return problem.find("filled") != std::string::npos;
      });
  EXPECT_TRUE(reported_filled) << "恢复报告里没有指出不一致字段: " << join_problems(bad->problems);
}

TEST(SimTradeRecovery, DetectsEventsWithoutSnapshotRow) {
  // 反向不一致：事件表有订单、orders 快照缺行。上一版只查“快照有、事件无”，
  // 这种账本会凭空重建并且不参与逐字段比对，审计表少写一行也无人发现。
  TempDb db;
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  const OrderId ref = 8801;
  const Timestamp ts = std::chrono::time_point_cast<std::chrono::nanoseconds>(
      std::chrono::system_clock::now());
  Order seed = make_order(ref, ClientOrderId{"orphan-1"}, InstrumentId{1}, Side::Buy,
                          Offset::Open, qft::domain::OrderType::Limit, Qty{2},
                          Price{Decimal::from_raw(3500 * Decimal::kScale)}, ts);
  const OrderEvent ev{1, ref, ts, qft::domain::SubmitEvent{}};
  auto written = store.write_batch({ev}, {});
  ASSERT_TRUE(written.has_value()) << written.error().message;

  const auto seed_factory = [&](OrderId, std::string_view, std::string_view) {
    return qft::core::Result<Order>::ok(seed);
  };
  auto recovered = recover_orders(store, seed_factory);
  ASSERT_TRUE(recovered.has_value()) << recovered.error().message;
  EXPECT_GT(recovered->inconsistent_recovery, 0U);
  EXPECT_FALSE(recovered->ok());
  const bool reported =
      std::any_of(recovered->problems.begin(), recovered->problems.end(),
                  [](const std::string& problem) {
                    return problem.find("快照无但事件有") != std::string::npos;
                  });
  EXPECT_TRUE(reported) << "没有报告事件有而快照缺失的订单: " << join_problems(recovered->problems);
}

// 风控是纯函数，不写 IO；调用方 OMS 收到 Reject 后投递 RejectEvent，
// 才能把"为什么没发"写进 order_events 并在重启后复原。
TEST(RiskGateAudit, RejectReasonSurvivesAuditReplay) {
  namespace rg = qft::domain::risk_gate;
  TempDb db;
  auto opened = OrderStore::open(db.path);
  ASSERT_TRUE(opened.has_value()) << opened.error().message;
  OrderStore store = std::move(*opened);

  rg::AccountSnapshot account;
  account.equity = qft::core::money_from_raw(10000 * qft::core::Decimal::kScale);
  account.available = account.equity;
  account.last_price = qft::core::price_from_raw(100 * qft::core::Decimal::kScale);
  account.trading_session_open = false;  // 命中"非交易时段"

  rg::RiskRequest request;
  request.client_id = ClientOrderId{"risk-20261207-0001"};
  request.instrument = InstrumentId{1};
  request.qty = Qty{1};
  request.price = account.last_price;

  // 构造拒绝决策：不放宽账户，说明真实被风控拦下。
  const auto decision = rg::check(request, account);
  const rg::Reject* reject = rg::rejected(decision);
  ASSERT_NE(reject, nullptr) << "预期风控拒单";
  EXPECT_EQ(reject->rule, rg::RiskRule::OutsideTradingSession);

  // 调用方：为被拒订单建 Created 种子，投递 RejectEvent。Created -> Rejected
  // 是领域模型的 local_reject 边（事前风控拒单）。
  const OrderId ref = 9001;
  const Timestamp ts = std::chrono::time_point_cast<std::chrono::nanoseconds>(
      std::chrono::system_clock::now());
  Order online = make_order(ref, request.client_id, request.instrument, request.side,
                            request.offset, request.type, request.qty, request.price, ts);
  const OrderEvent reject_event{1, ref, ts, RejectEvent{reject->reason}};
  auto applied = apply_event(online, reject_event);
  ASSERT_TRUE(applied.has_value()) << applied.error().message;
  EXPECT_EQ(online.status, OrderStatus::Rejected);
  EXPECT_EQ(online.reject_reason, reject->reason);

  auto written = store.write_batch({reject_event}, {online});
  ASSERT_TRUE(written.has_value()) << written.error().message;

  // 空 OMS：只有订单种子，从 SQLite 事件重放后必须逐字段复原拒单原因。
  const auto seed = [&](OrderId, std::string_view, std::string_view) -> qft::core::Result<Order> {
    return qft::core::Result<Order>::ok(
        make_order(ref, request.client_id, request.instrument, request.side, request.offset,
                   request.type, request.qty, request.price, ts));
  };
  auto recovered = recover_orders(store, seed);
  ASSERT_TRUE(recovered.has_value()) << recovered.error().message;
  ASSERT_TRUE(recovered->ok()) << join_problems(recovered->problems);
  ASSERT_EQ(recovered->orders.size(), 1U);
  const Order& restored = recovered->orders.at(ref);
  check_order_equal(online, restored, ref, {reject_event}, "风控拒单审计重放");
  EXPECT_EQ(restored.reject_reason, reject->reason);
  EXPECT_FALSE(restored.reject_reason.empty());
}

}  // namespace
