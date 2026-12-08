#include <qft/domain/fill.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace qft::domain;
using qft::core::Status;

constexpr std::int64_t kScale = Decimal::kScale;

Order base_order(OrderId id = 1, Qty qty = Qty{10}) {
  return make_order(id, ClientOrderId{"ma-20261207-0001"}, 7, Side::Buy, Offset::Open,
                    OrderType::Limit, qty, Price{Decimal::from_raw(3'500'000'000LL)},
                    Timestamp{std::chrono::seconds{1'700'000'000}});
}

OrderEvent event(EventSeq seq, OrderId id, OrderEventData data, int second = 2) {
  return OrderEvent{seq, id, Timestamp{std::chrono::seconds{1'700'000'000 + second}},
                    std::move(data)};
}

TEST(DomainOrder, FullHappyPathTransitions) {
  Order o = base_order();
  EXPECT_EQ(o.status, OrderStatus::Created);

  for (const auto& [seq, data, expected] :
       std::vector<std::tuple<EventSeq, OrderEventData, OrderStatus>>{
           {1, SubmitEvent{}, OrderStatus::PendingSubmit},
           {2, SentEvent{}, OrderStatus::Submitted},
           {3, AckEvent{}, OrderStatus::Accepted},
           {4, FillEvent{Qty{4}, Price{Decimal::from_raw(3'500'000'000LL)}, "t1", 1},
            OrderStatus::PartiallyFilled},
           {5, FillEvent{Qty{10}, Price{Decimal::from_raw(3'600'000'000LL)}, "t2", 1},
            OrderStatus::Filled},
       }) {
    auto applied = apply_event(o, event(seq, o.id, data, static_cast<int>(seq)));
    ASSERT_TRUE(applied.has_value()) << applied.error().message;
    EXPECT_EQ(o.status, expected);
  }
  EXPECT_EQ(o.filled.v, 10);
  EXPECT_EQ(o.avg_fill_price.raw(), 3'560'000'000LL);  // (4*3500 + 6*3600)/10 = 3560
  EXPECT_TRUE(o.is_terminal());
}

TEST(DomainOrder, IllegalTransitionsReturnInvalidTransition) {
  // 每个非法事件都必须在当前状态下被拒，且 Order 保持不变。
  const std::vector<OrderEventData> illegal_from_created{
      SentEvent{}, AckEvent{}, FillEvent{Qty{1}, Price{}, "t", 1}, CancelEvent{}, CanceledEvent{}};
  for (const auto& data : illegal_from_created) {
    Order o = base_order();
    const auto before = o.status;
    auto result = apply_event(o, event(1, o.id, data));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, Status::invalid_transition);
    EXPECT_EQ(o.status, before);
  }

  // 终态不可再迁移：用 Fill 把订单推到 Filled，再尝试 Cancel。
  Order filled = base_order();
  ASSERT_TRUE(apply_event(filled, event(1, filled.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(filled, event(2, filled.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(filled, event(3, filled.id, AckEvent{})).has_value());
  ASSERT_TRUE(apply_event(filled, event(4, filled.id,
                                        FillEvent{Qty{10}, Price{Decimal::from_raw(100'000'000LL)}, "t", 1})).has_value());
  EXPECT_EQ(filled.status, OrderStatus::Filled);
  auto late = apply_event(filled, event(5, filled.id, CancelEvent{}));
  EXPECT_FALSE(late.has_value());
  EXPECT_EQ(filled.status, OrderStatus::Filled);
}

TEST(DomainOrder, DuplicateEventIsIdempotent) {
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  const auto cumulative = FillEvent{Qty{6}, Price{Decimal::from_raw(3'500'000'000LL)}, "t1", 1};
  ASSERT_TRUE(apply_event(o, event(4, o.id, cumulative)).has_value());
  const auto filled_before = o.filled.v;
  const auto seq_count = o.applied_seqs.size();

  // 同一 seq 重复投递：状态、成交量、事件记录都不变。
  ASSERT_TRUE(apply_event(o, event(1, o.id, cumulative)).has_value());
  EXPECT_EQ(o.filled.v, filled_before);
  EXPECT_EQ(o.applied_seqs.size(), seq_count);
}

TEST(DomainOrder, RepeatedFillReportDoesNotDoubleCount) {
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  constexpr Price px{Decimal::from_raw(3'500'000'000LL)};
  ASSERT_TRUE(apply_event(o, event(4, o.id, FillEvent{Qty{5}, px, "t1", 1})).has_value());
  ASSERT_TRUE(apply_event(o, event(5, o.id, FillEvent{Qty{5}, px, "t1", 1})).has_value());
  EXPECT_EQ(o.filled.v, 5);  // 柜台重发同一累计量，不能变成 10
  EXPECT_EQ(o.avg_fill_price.raw(), px.v.raw());
}

TEST(DomainOrder, OutOfOrderReplayConvergesToSameTerminal) {
  // 投递顺序乱序，但 event_seq 符合因果（确认 seq < 成交 seq）：
  // 这里把成交回报先投递、确认后投递，验证 replay 按 seq 排序后收敛。
  std::vector<OrderEvent> events{
      event(4, 1, FillEvent{Qty{10}, Price{Decimal::from_raw(3'500'000'000LL)}, "t1", 5},
            5),  // 先投递
      event(1, 1, SubmitEvent{}, 2),
      event(3, 1, AckEvent{}, 4),
      event(2, 1, SentEvent{}, 3),
  };
  auto replayed = replay_events(base_order(), events);
  ASSERT_TRUE(replayed.has_value()) << replayed.error().message;
  EXPECT_EQ(replayed.value().status, OrderStatus::Filled);
  EXPECT_EQ(replayed.value().filled.v, 10);

  // 按 seq 排序重放两次结果一致（不依赖输入顺序）。
  auto shuffled = events;
  std::reverse(shuffled.begin(), shuffled.end());
  auto replayed2 = replay_events(base_order(), shuffled);
  ASSERT_TRUE(replayed2.has_value());
  EXPECT_EQ(replayed2.value().status, replayed.value().status);
  EXPECT_EQ(replayed2.value().filled.v, replayed.value().filled.v);
  EXPECT_EQ(replayed2.value().avg_fill_price.raw(), replayed.value().avg_fill_price.raw());
}

TEST(DomainOrder, CancelAfterPartialFillEndsCanceled) {
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(4, o.id, FillEvent{Qty{3}, Price{Decimal::from_raw(100'000'000LL)}, "t", 1})).has_value());
  ASSERT_TRUE(apply_event(o, event(5, o.id, CancelEvent{})).has_value());
  EXPECT_EQ(o.status, OrderStatus::PendingCancel);
  ASSERT_TRUE(apply_event(o, event(6, o.id, CanceledEvent{})).has_value());
  EXPECT_EQ(o.status, OrderStatus::Canceled);
  EXPECT_EQ(o.filled.v, 3);  // 已成交部分保留
}

TEST(DomainOrder, RejectReasonIsKept) {
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, RejectEvent{"价格越界"})).has_value());
  EXPECT_EQ(o.status, OrderStatus::Rejected);
  EXPECT_EQ(o.reject_reason, "价格越界");
}

TEST(DomainOrder, CumulativeQuantityBeyondQtyIsRejected) {
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  auto bad = apply_event(o, event(4, o.id, FillEvent{Qty{11}, Price{}, "t", 1}));
  ASSERT_FALSE(bad.has_value());
  EXPECT_EQ(o.filled.v, 0);  // 拒绝后订单不变
}

TEST(DomainOrder, TransitionReturnsNulloptForIllegal) {
  // transition 只回答"合法否"，nullopt = 非法；不再返回带错误码的 Result，
  // 避免调用方（尤其 trade_ctp 适配器）把候选状态误当最终状态。
  EXPECT_EQ(transition(OrderStatus::Created, SubmitEvent{}), OrderStatus::PendingSubmit);
  EXPECT_FALSE(transition(OrderStatus::Created, FillEvent{Qty{1}, Price{}, "t", 1}).has_value());
  EXPECT_FALSE(transition(OrderStatus::Rejected, FillEvent{Qty{1}, Price{}, "t", 1}).has_value());
}

TEST(DomainOrder, RejectedOrderCountsLateFillAndIgnores) {
  // 决策见 ADR-026：拒单后迟到成交是脏数据，domain 层计数并忽略，
  // 不返回 5003，否则一条脏事件就能中断整场对账回放。
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, RejectEvent{"无权限"})).has_value());
  ASSERT_EQ(o.status, OrderStatus::Rejected);

  auto late = apply_event(o, event(4, o.id, FillEvent{Qty{5}, Price{Decimal::from_raw(100'000'000LL)},
                                                     "late", 1}));
  ASSERT_TRUE(late.has_value()) << late.error().message;
  EXPECT_EQ(o.inconsistent_late_fill, 1U);
  EXPECT_EQ(o.filled.v, 0);
  EXPECT_EQ(o.status, OrderStatus::Rejected);

  // 同一 seq 重投不重复计数；换 seq 的脏事件各自计一次。
  ASSERT_TRUE(apply_event(o, event(4, o.id, FillEvent{Qty{5}, Price{}, "late", 1})).has_value());
  EXPECT_EQ(o.inconsistent_late_fill, 1U);
  ASSERT_TRUE(apply_event(o, event(5, o.id, AckFillEvent{Qty{5}, Price{}, 1})).has_value());
  EXPECT_EQ(o.inconsistent_late_fill, 2U);

  // 重放相同事件序列得到同一计数与终态（验收 C 的领域层前提）。
  std::vector<OrderEvent> events{
      event(3, o.id, RejectEvent{"无权限"}),
      event(5, o.id, AckFillEvent{Qty{5}, Price{}, 1}),
      event(1, o.id, SubmitEvent{}),
      event(4, o.id, FillEvent{Qty{5}, Price{}, "late", 1}),
      event(2, o.id, SentEvent{}),
  };
  auto replayed = replay_events(base_order(), events);
  ASSERT_TRUE(replayed.has_value()) << replayed.error().message;
  EXPECT_EQ(replayed.value().inconsistent_late_fill, o.inconsistent_late_fill);
  EXPECT_EQ(replayed.value().status, o.status);
}

TEST(DomainOrder, RejectedOrderIgnoresQueryWithoutDirtyFillCount) {
  // 查询确认不是成交：Rejected 后收到 QueryEvent 只记 seq 并忽略，
  // 不能把 inconsistent_late_fill 污染成"脏成交"。
  Order o = base_order();
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, RejectEvent{"无权限"})).has_value());

  auto queried = apply_event(
      o, event(4, o.id, QueryEvent{OrderStatus::Rejected, Qty{0}, Price{}, "查询确认"}));
  ASSERT_TRUE(queried.has_value()) << queried.error().message;
  EXPECT_EQ(o.inconsistent_late_fill, 0U);
  EXPECT_TRUE(o.has_seq(4));
  EXPECT_EQ(o.filled.v, 0);

  // 同 seq 重投仍幂等；随后真正的迟到成交照旧计数。
  ASSERT_TRUE(apply_event(
                  o, event(4, o.id, QueryEvent{OrderStatus::Rejected, Qty{0}, Price{}, "重复"}))
                  .has_value());
  EXPECT_EQ(o.inconsistent_late_fill, 0U);
  ASSERT_TRUE(apply_event(o, event(5, o.id, FillEvent{Qty{2}, Price{}, "late", 1})).has_value());
  EXPECT_EQ(o.inconsistent_late_fill, 1U);
  EXPECT_EQ(o.filled.v, 0);
}

TEST(DomainOrder, NotionalOverflowSaturatesWithoutUndefinedBehavior) {
  // P2：old_notional + notional 曾直接相加，int64 溢出是 UB。
  // 现在走 saturated_add 并置粘性标志，均价是有限的饱和值。
  qft::core::clear_arithmetic_overflow();
  Order o = base_order(2, Qty{2});
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  const Price huge{Decimal::from_raw(std::numeric_limits<std::int64_t>::max())};
  ASSERT_TRUE(apply_event(o, event(4, o.id, FillEvent{Qty{1}, huge, "big-1", 1})).has_value());
  ASSERT_TRUE(apply_event(o, event(5, o.id, FillEvent{Qty{2}, huge, "big-2", 1})).has_value());
  EXPECT_TRUE(qft::core::arithmetic_overflow());
  EXPECT_EQ(o.filled.v, 2);
  EXPECT_EQ(o.status, OrderStatus::Filled);
  qft::core::clear_arithmetic_overflow();
}

TEST(DomainOrder, ZeroPriceFillOnlyAdvancesQuantity) {
  // CTP OnRtnOrder 的 AckFill 只有累计量，没有成交价；限价 3490、实际成交
  // 3500 时若用限价累进，均价会偏低。price<=0 必须只推进 filled。
  Order o = base_order(9, Qty{10});
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  ASSERT_TRUE(apply_event(
                  o, event(4, o.id, FillEvent{Qty{2}, Price{Decimal::from_raw(3'500'000'000LL)},
                                              "t-real", 1}))
                  .has_value());
  ASSERT_TRUE(apply_event(o, event(5, o.id, AckFillEvent{Qty{4}, Price{}, 0})).has_value());
  EXPECT_EQ(o.filled.v, 4);
  EXPECT_EQ(o.avg_fill_price.raw(), 3'500'000'000LL) << "量推进了，均价不能被限价覆盖";
  EXPECT_EQ(o.status, OrderStatus::PartiallyFilled);
}

TEST(DomainOrder, ZeroPriceAckFillThenTradeWithSameCumulativePricesAverage) {
  // CTP 常见乱序：OnRtnOrder 先把累计量推上来（无成交价），OnRtnTrade 随后
  // 带同一个累计量和真实成交价。若拿 filled 当定价进度，这笔成交会被跳过，
  // 均价恒为 0、PnL 全错。未定价数量必须单独记账。
  Order o = base_order(10, Qty{10});
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(4, o.id, AckFillEvent{Qty{4}, Price{}, 0})).has_value());
  EXPECT_EQ(o.filled.v, 4);
  EXPECT_EQ(o.priced_qty.v, 0);  // 零价只推进累计量，定价进度不动
  EXPECT_EQ(o.avg_fill_price.raw(), 0);

  ASSERT_TRUE(apply_event(o,
                          event(5, o.id, FillEvent{Qty{4},
                                                   Price{Decimal::from_raw(3500 * kScale)},
                                                   "t-1", 1}))
                  .has_value());
  EXPECT_EQ(o.filled.v, 4);
  EXPECT_EQ(o.priced_qty.v, 4);
  EXPECT_EQ(o.avg_fill_price.raw(), 3500 * kScale);
  EXPECT_EQ(o.status, OrderStatus::PartiallyFilled);

  // 再走一遍：零价推进到 6 手，后到的 6 手成交价 3600 只补 2 手，均价按 6 手加权重算。
  ASSERT_TRUE(apply_event(o, event(6, o.id, AckFillEvent{Qty{6}, Price{}, 0})).has_value());
  EXPECT_EQ(o.priced_qty.v, 4);
  ASSERT_TRUE(apply_event(o,
                          event(7, o.id, FillEvent{Qty{6},
                                                   Price{Decimal::from_raw(3600 * kScale)},
                                                   "t-2", 1}))
                  .has_value());
  EXPECT_EQ(o.priced_qty.v, 6);
  EXPECT_EQ(o.avg_fill_price.raw(), 353'333'333'333LL);
}

TEST(DomainOrder, RestartReplayKeepsAveragePrice) {
  // 重启后 query_trades 会把历史成交再推一遍，累计量可能都小于当前 filled。
  // 这些旧回报只能当对账确认：定价进度不回退、均价不重算。
  // 回归：曾用 filled - cumulative 反推未定价量，T1(cum=1) 就把定价进度
  // 撑回 1，T2/T3 再逐笔补价，均价从 3550 漂到 3566（PnL 跟着错）。
  Order o = base_order(11, Qty{10});
  ASSERT_TRUE(apply_event(o, event(1, o.id, SubmitEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(2, o.id, SentEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(3, o.id, AckEvent{})).has_value());
  ASSERT_TRUE(apply_event(o, event(4, o.id, AckFillEvent{Qty{3}, Price{}, 0})).has_value());
  ASSERT_TRUE(apply_event(o,
                          event(5, o.id, FillEvent{Qty{3},
                                                   Price{Decimal::from_raw(3550 * kScale)},
                                                   "t-3", 1}))
                  .has_value());
  ASSERT_EQ(o.filled.v, 3);
  ASSERT_EQ(o.priced_qty.v, 3);
  ASSERT_EQ(o.avg_fill_price.raw(), 3550 * kScale);

  const std::int64_t expected_avg = o.avg_fill_price.raw();
  // 旧成交回放：cum=1/2/3 全都 <= priced_qty=3，必须整段忽略。
  ASSERT_TRUE(apply_event(o,
                          event(6, o.id, FillEvent{Qty{1},
                                                   Price{Decimal::from_raw(3500 * kScale)},
                                                   "old-1", 1}))
                  .has_value());
  ASSERT_TRUE(apply_event(o,
                          event(7, o.id, FillEvent{Qty{2},
                                                   Price{Decimal::from_raw(3600 * kScale)},
                                                   "old-2", 1}))
                  .has_value());
  ASSERT_TRUE(apply_event(o,
                          event(8, o.id, FillEvent{Qty{3},
                                                   Price{Decimal::from_raw(3550 * kScale)},
                                                   "old-3", 1}))
                  .has_value());
  EXPECT_EQ(o.filled.v, 3);
  EXPECT_EQ(o.priced_qty.v, 3) << "旧回报不许把定价进度撑大";
  EXPECT_EQ(o.avg_fill_price.raw(), expected_avg) << "旧成交回放不得重算均价";

  // 真新成交仍只补 (priced, cum] 那一段，均价按 3 手旧价 + 1 手新价加权。
  ASSERT_TRUE(apply_event(o,
                          event(9, o.id, FillEvent{Qty{4},
                                                   Price{Decimal::from_raw(3400 * kScale)},
                                                   "new-4", 1}))
                  .has_value());
  EXPECT_EQ(o.filled.v, 4);
  EXPECT_EQ(o.priced_qty.v, 4);
  EXPECT_EQ(o.avg_fill_price.raw(), (3550 * 3 + 3400) * kScale / 4);
}

TEST(DomainOrder, FillDedupKeyPrefersBrokerTradeId) {
  Fill f;
  f.order_id = 1;
  f.broker_trade_id = "CTP-TRADE-123";
  EXPECT_EQ(f.dedup_key(), "CTP-TRADE-123");
  f.broker_trade_id.clear();
  EXPECT_NE(f.dedup_key().find("1:"), std::string::npos);  // 合成键含 order_id
}

}  // namespace
