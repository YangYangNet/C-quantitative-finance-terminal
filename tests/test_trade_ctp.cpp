#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <variant>

namespace tc = qft::trade_ctp;
using qft::domain::AckEvent;
using qft::domain::AckFillEvent;
using qft::domain::CanceledEvent;
using qft::domain::ClientOrderId;
using qft::domain::Decimal;
using qft::domain::FillEvent;
using qft::domain::Offset;
using qft::domain::Order;
using qft::domain::OrderStatus;
using qft::domain::Price;
using qft::domain::Qty;
using qft::domain::RejectEvent;
using qft::domain::Side;
using qft::domain::TimeInForce;

namespace {

constexpr std::int64_t kScale = Decimal::kScale;

tc::CtpTradeField trade_field(std::string trade_id, std::int32_t volume, double price) {
  tc::CtpTradeField f;
  f.order_ref = "1000001";
  f.order_sys_id = "SYS-1";
  f.trade_id = std::move(trade_id);
  f.instrument = "rb2601";
  f.price = price;
  f.volume = volume;
  f.trading_day = "20261207";
  return f;
}

tc::CtpOrderField order_field(std::string_view status, std::int32_t traded,
                              std::string_view submit = tc::submit_status::kInsertAccepted) {
  tc::CtpOrderField f;
  f.order_ref = "1000001";
  f.order_sys_id = "SYS-1";
  f.instrument = "rb2601";
  f.order_status = status;
  f.order_submit_status = submit;
  f.volume_total_original = 10;
  f.volume_traded = traded;
  f.volume_total = 10 - traded;
  f.limit_price = 3521.0;
  f.front_id = 1;
  f.session_id = 42;
  return f;
}

}  // namespace

TEST(TradeCtpBinding, AllocatorStartsAfterMaxOrderRef) {
  tc::OrderRefAllocator allocator{1000000};
  EXPECT_EQ(allocator.next(), "1000001");
  EXPECT_EQ(allocator.next(), "1000002");
  EXPECT_EQ(allocator.last_ref(), 1000002U);
}

TEST(TradeCtpBinding, BindAndRebindFromReport) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  EXPECT_FALSE(binding.bind("1000001", 8, ClientOrderId{"ma-20261207-0002"}))
      << "同一 OrderRef 不得覆盖";

  EXPECT_TRUE(binding.rebind_from_report("1000001", "SYS-1", 1, 42));
  const tc::BindingEntry* entry = binding.find_by_ref("1000001");
  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(entry->local_id, 7U);
  EXPECT_EQ(entry->order_sys_id, "SYS-1");
  EXPECT_EQ(entry->front_id, 1);
  EXPECT_EQ(entry->session_id, 42);
  EXPECT_EQ(binding.find_by_sys_id("SYS-1"), entry);
  EXPECT_EQ(binding.find_by_ref("9999999"), nullptr);
}

TEST(TradeCtpBinding, DuplicateTradeIdDoesNotAccumulate) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  auto first = binding.add_trade("1000001", "T-1", Qty{3});
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(first->v, 3);
  auto duplicate = binding.add_trade("1000001", "T-1", Qty{3});
  EXPECT_FALSE(duplicate.has_value());
  auto second = binding.add_trade("1000001", "T-2", Qty{2});
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(second->v, 5);
  EXPECT_FALSE(binding.add_trade("unknown", "T-3", Qty{1}).has_value());
}

TEST(TradeCtpTranslator, PriceDoubleToFixedPoint) {
  const auto price = tc::ReportTranslator::parse_price(3521.05);
  ASSERT_TRUE(price.has_value());
  EXPECT_EQ(price->v.raw(), 3521.05 * kScale);
  EXPECT_FALSE(tc::ReportTranslator::parse_price(-1.0).has_value());
}

TEST(TradeCtpTranslator, TradeIsTranslatedWithCumulativeQuantity) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  tc::ReportTranslator translator{binding};

  auto first = translator.translate_trade(trade_field("T-1", 3, 3521.0));
  ASSERT_TRUE(first.has_value());
  const auto* fill = std::get_if<FillEvent>(&*first);
  ASSERT_NE(fill, nullptr);
  EXPECT_EQ(fill->cumulative_qty.v, 3);
  EXPECT_EQ(fill->price.v.raw(), 3521 * kScale);
  EXPECT_EQ(fill->broker_trade_id, "T-1");

  auto second = translator.translate_trade(trade_field("T-2", 2, 3522.0));
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(std::get<FillEvent>(*second).cumulative_qty.v, 5);

  EXPECT_FALSE(translator.translate_trade(trade_field("T-1", 3, 3521.0)).has_value())
      << "重复成交编号不得再投递";
}

TEST(TradeCtpTranslator, OnRtnOrderUsesAckFillWithCumulativeVolume) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  tc::ReportTranslator translator{binding};

  auto ack = translator.translate_order(order_field(tc::order_status::kNoTradeQueueing, 0));
  ASSERT_TRUE(ack.has_value());
  EXPECT_TRUE(std::holds_alternative<AckEvent>(*ack));

  auto partial = translator.translate_order(order_field(tc::order_status::kPartTradedQueueing, 3));
  ASSERT_TRUE(partial.has_value());
  const auto* ack_fill = std::get_if<AckFillEvent>(&*partial);
  ASSERT_NE(ack_fill, nullptr);
  EXPECT_EQ(ack_fill->cumulative_qty.v, 3);     // CTP VolumeTraded 是累计量
  EXPECT_EQ(ack_fill->price.v.raw(), 0) << "OnRtnOrder 的限价不能当成交价";
}

TEST(TradeCtpTranslator, RepeatedOrderStatusIsDeduplicated) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  tc::ReportTranslator translator{binding};

  const auto field = order_field(tc::order_status::kNoTradeQueueing, 0);
  EXPECT_TRUE(translator.translate_order(field).has_value());
  EXPECT_FALSE(translator.translate_order(field).has_value());

  // 累计量变化是新状态，必须放行（否则部分成交永远传不下去）。
  EXPECT_TRUE(translator.translate_order(order_field(tc::order_status::kPartTradedQueueing, 1))
                  .has_value());
}

TEST(TradeCtpTranslator, RejectCarriesReasonAndCanceledIsRecognized) {
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  tc::ReportTranslator translator{binding};

  auto field = order_field(tc::order_status::kUnknown, 0, tc::submit_status::kInsertRejected);
  field.status_msg = "资金不足";
  auto rejected = translator.translate_order(field);
  ASSERT_TRUE(rejected.has_value());
  const auto* reject = std::get_if<RejectEvent>(&*rejected);
  ASSERT_NE(reject, nullptr);
  EXPECT_EQ(reject->reason, "资金不足");

  auto canceled = translator.translate_order(order_field(tc::order_status::kCanceled, 0));
  ASSERT_TRUE(canceled.has_value());
  EXPECT_TRUE(std::holds_alternative<CanceledEvent>(*canceled));
}

// 协议 golden：逐条对照 CTP 6.7.11 ThostFtdcUserApiDataType.h 的 #define。
// 业务测试无法发现"常量抄反"，只有对着协议逐条断言才能挡住这类错误。
TEST(TradeCtpProtocolGolden, ConstantsMatchOfficialCtpHeader) {
  namespace c = tc::ctp_const;
  EXPECT_EQ(c::kBuy, "0");
  EXPECT_EQ(c::kSell, "1");
  EXPECT_EQ(c::kOpen, "0");
  EXPECT_EQ(c::kClose, "1");
  EXPECT_EQ(c::kForceClose, "2");
  EXPECT_EQ(c::kCloseToday, "3");
  EXPECT_EQ(c::kCloseYesterday, "4");
  EXPECT_EQ(c::kAnyPrice, "1");
  EXPECT_EQ(c::kLimitPrice, "2");
  EXPECT_EQ(c::kIOC, "1");
  EXPECT_EQ(c::kGFS, "2");
  EXPECT_EQ(c::kGFD, "3");
  EXPECT_EQ(c::kGTD, "4");
  EXPECT_EQ(c::kGTC, "5");
  EXPECT_EQ(c::kGFA, "6");
  EXPECT_EQ(c::kAV, "1");
  EXPECT_EQ(c::kMV, "2");
  EXPECT_EQ(c::kCV, "3");
  EXPECT_EQ(c::kImmediately, "1");
  EXPECT_EQ(c::kLastPriceGreaterThanStopPrice, "5");
  EXPECT_EQ(c::kLastPriceGreaterEqualStopPrice, "6");
  EXPECT_EQ(c::kLastPriceLesserThanStopPrice, "7");
  EXPECT_EQ(c::kLastPriceLesserEqualStopPrice, "8");
  EXPECT_EQ(c::kSpeculation, "1");
  EXPECT_EQ(c::kArbitrage, "2");
  EXPECT_EQ(c::kHedge, "3");
  EXPECT_EQ(c::kNotForceClose, "0");

  EXPECT_EQ(tc::direction_of(Side::Buy), "0");
  EXPECT_EQ(tc::offset_flag_of(Offset::Open).value_or(""), "0");
  EXPECT_EQ(tc::offset_flag_of(Offset::Close).value_or(""), "1");
  EXPECT_EQ(tc::offset_flag_of(Offset::CloseToday).value_or(""), "3")
      << "平今绝不能落在强平 '2' 上";
  EXPECT_FALSE(tc::offset_flag_of(Offset::Auto).has_value())
      << "Auto 是业务决策，翻译层不得猜平今/平昨";
  EXPECT_EQ(tc::hedge_flag_of(qft::domain::HedgeFlag::Speculation), "1");
  EXPECT_EQ(tc::hedge_flag_of(qft::domain::HedgeFlag::Hedge), "3");
}

TEST(TradeCtpProtocolGolden, OrderFieldsUseOfficialConstants) {
  Order order = qft::domain::make_order(7, ClientOrderId{"ma-20261207-0001"}, 1, Side::Buy,
                                        Offset::CloseToday, qft::domain::OrderType::Limit, Qty{5},
                                        Price{Decimal::from_raw(3521 * kScale)}, {});
  order.hedge = qft::domain::HedgeFlag::Speculation;
  order.tif = TimeInForce::Day;
  const auto day = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(day.has_value());
  EXPECT_EQ(day->comb_offset_flag, "3");
  EXPECT_EQ(day->comb_hedge_flag, "1");
  EXPECT_EQ(day->order_price_type, "2") << "限价必须是 LimitPrice='2'";
  EXPECT_EQ(day->time_condition, "3") << "GFD='3'，'2' 是 GFS";
  EXPECT_EQ(day->volume_condition, "1");
  EXPECT_EQ(day->contingent_condition, "1");

  order.tif = TimeInForce::IOC;
  const auto ioc = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(ioc.has_value());
  EXPECT_EQ(ioc->time_condition, "1") << "IOC='1'，'3' 是 GFD";
  EXPECT_EQ(ioc->volume_condition, "1");

  order.tif = TimeInForce::FOK;
  const auto fok = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(fok.has_value());
  EXPECT_EQ(fok->time_condition, "1") << "FOK = IOC('1') + CV('3')";
  EXPECT_EQ(fok->volume_condition, "3") << "CV='3'，不是 AV";

  order.tif = TimeInForce::GTC;
  const auto gtc = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(gtc.has_value());
  EXPECT_EQ(gtc->time_condition, "5") << "GTC='5'";

  order.type = qft::domain::OrderType::StopLimit;
  order.stop_price = Price{Decimal::from_raw(3500 * kScale)};
  const auto stop = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(stop.has_value());
  EXPECT_EQ(stop->order_price_type, "2");
  EXPECT_EQ(stop->contingent_condition, "5") << "买止损用 LastPriceGreaterThanStopPrice='5'";
  EXPECT_DOUBLE_EQ(stop->stop_price, 3500.0);

  order.side = Side::Sell;
  const auto sell_stop = tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(sell_stop.has_value());
  EXPECT_EQ(sell_stop->contingent_condition, "7")
      << "卖止损用 LastPriceLesserThanStopPrice='7'，'6' 是 GreaterEqual";
}

TEST(TradeCtpTranslator, AutoOffsetAndMissingStopPriceAreRejected) {
  Order order = qft::domain::make_order(7, ClientOrderId{"ma-20261207-0001"}, 1, Side::Buy,
                                        Offset::Auto, qft::domain::OrderType::Limit, Qty{5},
                                        Price{Decimal::from_raw(3521 * kScale)}, {});
  const auto auto_offset =
      tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  EXPECT_FALSE(auto_offset.has_value());

  order.offset = Offset::Open;
  order.type = qft::domain::OrderType::Stop;
  const auto no_stop =
      tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  EXPECT_FALSE(no_stop.has_value());
}

TEST(TradeCtpTranslator, InputOrderTranslation) {
  Order order = qft::domain::make_order(7, ClientOrderId{"ma-20261207-0001"}, 1, Side::Buy,
                                        Offset::Open, qft::domain::OrderType::Limit, Qty{5},
                                        Price{Decimal::from_raw(3521 * kScale)}, {});
  order.tif = TimeInForce::IOC;
  const auto result =
      tc::ReportTranslator::to_input_order(order, "1000001", "rb2601", "9999", "user1");
  ASSERT_TRUE(result.has_value());
  const auto& input = *result;
  EXPECT_EQ(input.order_ref, "1000001");
  EXPECT_EQ(input.instrument, "rb2601");  // 交易所代码来自注册表，不是内部 InstrumentId
  EXPECT_EQ(input.broker_id, "9999");
  EXPECT_EQ(input.direction, "0");
  EXPECT_EQ(input.comb_offset_flag, "0");
  EXPECT_EQ(input.order_price_type, "2");
  EXPECT_DOUBLE_EQ(input.limit_price, 3521.0);
  EXPECT_EQ(input.volume_total_original, 5);
  EXPECT_EQ(input.time_condition, "1");
  EXPECT_EQ(input.volume_condition, "1");
}

TEST(TradeCtpTranslator, TranslatedEventsApplyToDomainStateMachine) {
  // 适配器不实现状态机：翻译出的事件交由 domain::apply_event 投影。
  tc::OrderBinding binding;
  ASSERT_TRUE(binding.bind("1000001", 7, ClientOrderId{"ma-20261207-0001"}));
  tc::ReportTranslator translator{binding};

  Order order = qft::domain::make_order(7, ClientOrderId{"ma-20261207-0001"}, 1, Side::Buy,
                                        Offset::Open, qft::domain::OrderType::Limit, Qty{10},
                                        Price{Decimal::from_raw(3521 * kScale)}, {});
  ASSERT_TRUE(qft::domain::apply_event(
                  order, qft::domain::OrderEvent{1, 7, {}, qft::domain::SubmitEvent{}})
                  .has_value());
  ASSERT_TRUE(qft::domain::apply_event(
                  order, qft::domain::OrderEvent{2, 7, {}, qft::domain::SentEvent{}})
                  .has_value());

  auto ack = translator.translate_order(order_field(tc::order_status::kNoTradeQueueing, 0));
  ASSERT_TRUE(ack.has_value());
  ASSERT_TRUE(qft::domain::apply_event(order, qft::domain::OrderEvent{3, 7, {}, *ack}).has_value());
  EXPECT_EQ(order.status, OrderStatus::Accepted);

  auto fill = translator.translate_trade(trade_field("T-1", 4, 3521.0));
  ASSERT_TRUE(fill.has_value());
  ASSERT_TRUE(qft::domain::apply_event(order, qft::domain::OrderEvent{4, 7, {}, *fill}).has_value());
  EXPECT_EQ(order.status, OrderStatus::PartiallyFilled);
  EXPECT_EQ(order.filled.v, 4);
}
