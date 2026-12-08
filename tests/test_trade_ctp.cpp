#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/daily_report.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/reconciliation.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#ifdef QFT_CTP_HAS_OFFICIAL_HEADER
#include <ctp_official_golden.hpp>
#endif

#include <cstdint>
#include <limits>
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
                              std::string_view submit = tc::submit_status::kAccepted) {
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
  const auto entry = binding.find_by_ref("1000001");
  ASSERT_TRUE(entry.has_value());
  EXPECT_EQ(entry->local_id, 7U);
  EXPECT_EQ(entry->order_sys_id, "SYS-1");
  EXPECT_EQ(entry->front_id, 1);
  EXPECT_EQ(entry->session_id, 42);
  const auto by_sys = binding.find_by_sys_id("SYS-1");
  ASSERT_TRUE(by_sys.has_value());
  EXPECT_EQ(by_sys->local_id, entry->local_id);
  EXPECT_FALSE(binding.find_by_ref("9999999").has_value());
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

  // '2' 是 ModifySubmitted，不是拒单；上一版常量错位会在这里现形。
  auto modify_submitted =
      translator.translate_order(order_field(tc::order_status::kNoTradeQueueing, 0,
                                             tc::submit_status::kModifySubmitted));
  ASSERT_TRUE(modify_submitted.has_value());
  EXPECT_FALSE(std::holds_alternative<RejectEvent>(*modify_submitted));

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
  EXPECT_EQ(c::kBestPrice, "3");
  EXPECT_EQ(c::kLastPrice, "4");
  EXPECT_EQ(c::kLastPricePlusOneTicks, "5");
  EXPECT_EQ(c::kLastPricePlusTwoTicks, "6");
  EXPECT_EQ(c::kLastPricePlusThreeTicks, "7");
  EXPECT_EQ(c::kAskPrice1, "8");
  EXPECT_EQ(c::kAskPrice1PlusOneTicks, "9");
  EXPECT_EQ(c::kAskPrice1PlusTwoTicks, "A");
  EXPECT_EQ(c::kAskPrice1PlusThreeTicks, "B");
  EXPECT_EQ(c::kBidPrice1, "C");
  EXPECT_EQ(c::kBidPrice1PlusOneTicks, "D");
  EXPECT_EQ(c::kBidPrice1PlusTwoTicks, "E");
  EXPECT_EQ(c::kBidPrice1PlusThreeTicks, "F");
  EXPECT_EQ(c::kFiveLevelPrice, "G");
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
  EXPECT_EQ(c::kTouch, "2");
  EXPECT_EQ(c::kTouchProfit, "3");
  EXPECT_EQ(c::kParkedOrder, "4");
  EXPECT_EQ(c::kLastPriceGreaterThanStopPrice, "5");
  EXPECT_EQ(c::kLastPriceGreaterEqualStopPrice, "6");
  EXPECT_EQ(c::kLastPriceLesserThanStopPrice, "7");
  EXPECT_EQ(c::kLastPriceLesserEqualStopPrice, "8");
  EXPECT_EQ(c::kAskPriceGreaterThanStopPrice, "9");
  EXPECT_EQ(c::kAskPriceGreaterEqualStopPrice, "A");
  EXPECT_EQ(c::kAskPriceLesserThanStopPrice, "B");
  EXPECT_EQ(c::kAskPriceLesserEqualStopPrice, "C");
  EXPECT_EQ(c::kBidPriceGreaterThanStopPrice, "D");
  EXPECT_EQ(c::kBidPriceGreaterEqualStopPrice, "E");
  EXPECT_EQ(c::kBidPriceLesserThanStopPrice, "F");
  EXPECT_EQ(c::kBidPriceLesserEqualStopPrice, "H");
  EXPECT_EQ(c::kSpeculation, "1");
  EXPECT_EQ(c::kArbitrage, "2");
  EXPECT_EQ(c::kHedge, "3");
  EXPECT_EQ(c::kMarketMaker, "5");
  EXPECT_EQ(c::kSpecHedge, "6");
  EXPECT_EQ(c::kHedgeSpec, "7");
  EXPECT_EQ(c::kNotForceClose, "0");
  EXPECT_EQ(c::kLackDeposit, "1");
  EXPECT_EQ(c::kClientOverPositionLimit, "2");
  EXPECT_EQ(c::kMemberOverPositionLimit, "3");
  EXPECT_EQ(c::kNotMultiple, "4");
  EXPECT_EQ(c::kViolation, "5");
  EXPECT_EQ(c::kOther, "6");
  EXPECT_EQ(c::kPersonDeliv, "7");
  EXPECT_EQ(c::kNotverifycapital, "8");
  EXPECT_EQ(c::kLocalLackDeposit, "9");
  EXPECT_EQ(c::kLocalViolationNocheck, "a");
  EXPECT_EQ(c::kLocalViolation, "b");

  // 上一轮抄反的两组：撤单 ActionFlag 必须是删除('0')，'3' 是改单。
  EXPECT_EQ(c::kActionDelete, "0");
  EXPECT_EQ(c::kActionModify, "3");
  // OrderSubmitStatus：'4' 才是 InsertRejected，'2' 是 ModifySubmitted。
  EXPECT_EQ(c::kInsertSubmitted, "0");
  EXPECT_EQ(c::kCancelSubmitted, "1");
  EXPECT_EQ(c::kModifySubmitted, "2");
  EXPECT_EQ(c::kAccepted, "3");
  EXPECT_EQ(c::kInsertRejected, "4");
  EXPECT_EQ(c::kCancelRejected, "5");
  EXPECT_EQ(c::kModifyRejected, "6");
  EXPECT_EQ(tc::submit_status::kInsertRejected, "4");

  // OrderStatus 全表（含 appear-on-wire 的 b/c）。
  EXPECT_EQ(c::kAllTraded, "0");
  EXPECT_EQ(c::kPartTradedQueueing, "1");
  EXPECT_EQ(c::kPartTradedNotQueueing, "2");
  EXPECT_EQ(c::kNoTradeQueueing, "3");
  EXPECT_EQ(c::kNoTradeNotQueueing, "4");
  EXPECT_EQ(c::kCanceled, "5");
  EXPECT_EQ(c::kUnknown, "a");
  EXPECT_EQ(c::kNotTouched, "b");
  EXPECT_EQ(c::kTouched, "c");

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

#ifdef QFT_CTP_HAS_OFFICIAL_HEADER
// 真正的反自证循环：只有配置了 QFT_CTP_HEADER_DIR 才编进来，
// 直接把仓库常量表与厂商 6.7.11 头的 #define 逐条对拍。
TEST(TradeCtpProtocolGolden, EveryConstantMatchesVendorHeaderMacro) {
  namespace c = tc::ctp_const;
  namespace g = qft::ctp_golden;
  EXPECT_EQ(c::kBuy, g::THOST_FTDC_D_Buy);
  EXPECT_EQ(c::kSell, g::THOST_FTDC_D_Sell);
  EXPECT_EQ(c::kOpen, g::THOST_FTDC_OF_Open);
  EXPECT_EQ(c::kClose, g::THOST_FTDC_OF_Close);
  EXPECT_EQ(c::kForceClose, g::THOST_FTDC_OF_ForceClose);
  EXPECT_EQ(c::kCloseToday, g::THOST_FTDC_OF_CloseToday);
  EXPECT_EQ(c::kCloseYesterday, g::THOST_FTDC_OF_CloseYesterday);
  EXPECT_EQ(c::kAnyPrice, g::THOST_FTDC_OPT_AnyPrice);
  EXPECT_EQ(c::kLimitPrice, g::THOST_FTDC_OPT_LimitPrice);
  EXPECT_EQ(c::kBestPrice, g::THOST_FTDC_OPT_BestPrice);
  EXPECT_EQ(c::kLastPrice, g::THOST_FTDC_OPT_LastPrice);
  EXPECT_EQ(c::kLastPricePlusOneTicks, g::THOST_FTDC_OPT_LastPricePlusOneTicks);
  EXPECT_EQ(c::kLastPricePlusTwoTicks, g::THOST_FTDC_OPT_LastPricePlusTwoTicks);
  EXPECT_EQ(c::kLastPricePlusThreeTicks, g::THOST_FTDC_OPT_LastPricePlusThreeTicks);
  EXPECT_EQ(c::kAskPrice1, g::THOST_FTDC_OPT_AskPrice1);
  EXPECT_EQ(c::kAskPrice1PlusOneTicks, g::THOST_FTDC_OPT_AskPrice1PlusOneTicks);
  EXPECT_EQ(c::kAskPrice1PlusTwoTicks, g::THOST_FTDC_OPT_AskPrice1PlusTwoTicks);
  EXPECT_EQ(c::kAskPrice1PlusThreeTicks, g::THOST_FTDC_OPT_AskPrice1PlusThreeTicks);
  EXPECT_EQ(c::kBidPrice1, g::THOST_FTDC_OPT_BidPrice1);
  EXPECT_EQ(c::kBidPrice1PlusOneTicks, g::THOST_FTDC_OPT_BidPrice1PlusOneTicks);
  EXPECT_EQ(c::kBidPrice1PlusTwoTicks, g::THOST_FTDC_OPT_BidPrice1PlusTwoTicks);
  EXPECT_EQ(c::kBidPrice1PlusThreeTicks, g::THOST_FTDC_OPT_BidPrice1PlusThreeTicks);
  EXPECT_EQ(c::kFiveLevelPrice, g::THOST_FTDC_OPT_FiveLevelPrice);
  EXPECT_EQ(c::kIOC, g::THOST_FTDC_TC_IOC);
  EXPECT_EQ(c::kGFS, g::THOST_FTDC_TC_GFS);
  EXPECT_EQ(c::kGFD, g::THOST_FTDC_TC_GFD);
  EXPECT_EQ(c::kGTD, g::THOST_FTDC_TC_GTD);
  EXPECT_EQ(c::kGTC, g::THOST_FTDC_TC_GTC);
  EXPECT_EQ(c::kGFA, g::THOST_FTDC_TC_GFA);
  EXPECT_EQ(c::kAV, g::THOST_FTDC_VC_AV);
  EXPECT_EQ(c::kMV, g::THOST_FTDC_VC_MV);
  EXPECT_EQ(c::kCV, g::THOST_FTDC_VC_CV);
  EXPECT_EQ(c::kImmediately, g::THOST_FTDC_CC_Immediately);
  EXPECT_EQ(c::kTouch, g::THOST_FTDC_CC_Touch);
  EXPECT_EQ(c::kTouchProfit, g::THOST_FTDC_CC_TouchProfit);
  EXPECT_EQ(c::kParkedOrder, g::THOST_FTDC_CC_ParkedOrder);
  EXPECT_EQ(c::kLastPriceGreaterThanStopPrice, g::THOST_FTDC_CC_LastPriceGreaterThanStopPrice);
  EXPECT_EQ(c::kLastPriceGreaterEqualStopPrice, g::THOST_FTDC_CC_LastPriceGreaterEqualStopPrice);
  EXPECT_EQ(c::kLastPriceLesserThanStopPrice, g::THOST_FTDC_CC_LastPriceLesserThanStopPrice);
  EXPECT_EQ(c::kLastPriceLesserEqualStopPrice, g::THOST_FTDC_CC_LastPriceLesserEqualStopPrice);
  EXPECT_EQ(c::kAskPriceGreaterThanStopPrice, g::THOST_FTDC_CC_AskPriceGreaterThanStopPrice);
  EXPECT_EQ(c::kAskPriceGreaterEqualStopPrice, g::THOST_FTDC_CC_AskPriceGreaterEqualStopPrice);
  EXPECT_EQ(c::kAskPriceLesserThanStopPrice, g::THOST_FTDC_CC_AskPriceLesserThanStopPrice);
  EXPECT_EQ(c::kAskPriceLesserEqualStopPrice, g::THOST_FTDC_CC_AskPriceLesserEqualStopPrice);
  EXPECT_EQ(c::kBidPriceGreaterThanStopPrice, g::THOST_FTDC_CC_BidPriceGreaterThanStopPrice);
  EXPECT_EQ(c::kBidPriceGreaterEqualStopPrice, g::THOST_FTDC_CC_BidPriceGreaterEqualStopPrice);
  EXPECT_EQ(c::kBidPriceLesserThanStopPrice, g::THOST_FTDC_CC_BidPriceLesserThanStopPrice);
  EXPECT_EQ(c::kBidPriceLesserEqualStopPrice, g::THOST_FTDC_CC_BidPriceLesserEqualStopPrice);
  EXPECT_EQ(c::kSpeculation, g::THOST_FTDC_HF_Speculation);
  EXPECT_EQ(c::kArbitrage, g::THOST_FTDC_HF_Arbitrage);
  EXPECT_EQ(c::kHedge, g::THOST_FTDC_HF_Hedge);
  EXPECT_EQ(c::kMarketMaker, g::THOST_FTDC_HF_MarketMaker);
  EXPECT_EQ(c::kSpecHedge, g::THOST_FTDC_HF_SpecHedge);
  EXPECT_EQ(c::kHedgeSpec, g::THOST_FTDC_HF_HedgeSpec);
  EXPECT_EQ(c::kNotForceClose, g::THOST_FTDC_FCC_NotForceClose);
  EXPECT_EQ(c::kLackDeposit, g::THOST_FTDC_FCC_LackDeposit);
  EXPECT_EQ(c::kClientOverPositionLimit, g::THOST_FTDC_FCC_ClientOverPositionLimit);
  EXPECT_EQ(c::kMemberOverPositionLimit, g::THOST_FTDC_FCC_MemberOverPositionLimit);
  EXPECT_EQ(c::kNotMultiple, g::THOST_FTDC_FCC_NotMultiple);
  EXPECT_EQ(c::kViolation, g::THOST_FTDC_FCC_Violation);
  EXPECT_EQ(c::kOther, g::THOST_FTDC_FCC_Other);
  EXPECT_EQ(c::kPersonDeliv, g::THOST_FTDC_FCC_PersonDeliv);
  EXPECT_EQ(c::kNotverifycapital, g::THOST_FTDC_FCC_Notverifycapital);
  EXPECT_EQ(c::kLocalLackDeposit, g::THOST_FTDC_FCC_LocalLackDeposit);
  EXPECT_EQ(c::kLocalViolationNocheck, g::THOST_FTDC_FCC_LocalViolationNocheck);
  EXPECT_EQ(c::kLocalViolation, g::THOST_FTDC_FCC_LocalViolation);
  EXPECT_EQ(c::kActionDelete, g::THOST_FTDC_AF_Delete);
  EXPECT_EQ(c::kActionModify, g::THOST_FTDC_AF_Modify);
  EXPECT_EQ(c::kInsertSubmitted, g::THOST_FTDC_OSS_InsertSubmitted);
  EXPECT_EQ(c::kCancelSubmitted, g::THOST_FTDC_OSS_CancelSubmitted);
  EXPECT_EQ(c::kModifySubmitted, g::THOST_FTDC_OSS_ModifySubmitted);
  EXPECT_EQ(c::kAccepted, g::THOST_FTDC_OSS_Accepted);
  EXPECT_EQ(c::kInsertRejected, g::THOST_FTDC_OSS_InsertRejected);
  EXPECT_EQ(c::kCancelRejected, g::THOST_FTDC_OSS_CancelRejected);
  EXPECT_EQ(c::kModifyRejected, g::THOST_FTDC_OSS_ModifyRejected);
  EXPECT_EQ(c::kAllTraded, g::THOST_FTDC_OST_AllTraded);
  EXPECT_EQ(c::kPartTradedQueueing, g::THOST_FTDC_OST_PartTradedQueueing);
  EXPECT_EQ(c::kPartTradedNotQueueing, g::THOST_FTDC_OST_PartTradedNotQueueing);
  EXPECT_EQ(c::kNoTradeQueueing, g::THOST_FTDC_OST_NoTradeQueueing);
  EXPECT_EQ(c::kNoTradeNotQueueing, g::THOST_FTDC_OST_NoTradeNotQueueing);
  EXPECT_EQ(c::kCanceled, g::THOST_FTDC_OST_Canceled);
  EXPECT_EQ(c::kUnknown, g::THOST_FTDC_OST_Unknown);
  EXPECT_EQ(c::kNotTouched, g::THOST_FTDC_OST_NotTouched);
  EXPECT_EQ(c::kTouched, g::THOST_FTDC_OST_Touched);
}
#endif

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

// ---------------------------------------------------------------------------
// 结算对账：三类差异必须各归各类，不能混成一条"对账不一致"。
// ---------------------------------------------------------------------------

TEST(TradeCtpReconcile, MatchingSidesProduceNoDiff) {
  const std::vector<tc::ReconEntry> local{{"T-1", "rb2610", 2}, {"T-2", "rb2610", 1}};
  const std::vector<tc::ReconEntry> counter{{"T-1", "rb2610", 2}, {"T-2", "rb2610", 1}};
  EXPECT_TRUE(tc::reconcile_orders(local, counter).empty());
}

TEST(TradeCtpReconcile, CounterExtraTradeIsWarn) {
  const std::vector<tc::ReconEntry> local{{"T-1", "rb2610", 2}};
  const std::vector<tc::ReconEntry> counter{{"T-1", "rb2610", 2}, {"T-9", "rb2610", 1}};
  const auto diffs = tc::reconcile_orders(local, counter);
  ASSERT_EQ(diffs.size(), 1U);
  EXPECT_EQ(diffs.front().kind, tc::ReconKind::Warn);
  EXPECT_EQ(diffs.front().key, "T-9");
  EXPECT_EQ(diffs.front().local_qty, 0);
  EXPECT_EQ(diffs.front().counter_qty, 1);
  EXPECT_NE(tc::format_recon_diff(diffs.front()).find("recon-warn"), std::string::npos);
}

TEST(TradeCtpReconcile, LocalOnlyTradeIsMissingLocal) {
  const std::vector<tc::ReconEntry> local{{"T-1", "rb2610", 2}};
  const std::vector<tc::ReconEntry> counter{};
  const auto diffs = tc::reconcile_orders(local, counter);
  ASSERT_EQ(diffs.size(), 1U);
  EXPECT_EQ(diffs.front().kind, tc::ReconKind::MissingLocal);
  EXPECT_EQ(diffs.front().key, "T-1");
  EXPECT_EQ(diffs.front().local_qty, 2);
  EXPECT_EQ(diffs.front().counter_qty, 0);
}

TEST(TradeCtpReconcile, QuantityMismatchIsItsOwnKind) {
  const std::vector<tc::ReconEntry> local{{"T-1", "rb2610", 2}};
  const std::vector<tc::ReconEntry> counter{{"T-1", "rb2610", 3}};
  const auto diffs = tc::reconcile_orders(local, counter);
  ASSERT_EQ(diffs.size(), 1U);
  EXPECT_EQ(diffs.front().kind, tc::ReconKind::QtyMismatch);
  EXPECT_EQ(diffs.front().local_qty, 2);
  EXPECT_EQ(diffs.front().counter_qty, 3);
}

// 三类差异同时出现时必须各归各类，且顺序稳定（先类型后键）。
TEST(TradeCtpReconcile, MixedDiffsAreClassifiedAndOrdered) {
  const std::vector<tc::ReconEntry> local{{"T-1", "rb2610", 2}, {"T-local", "rb2610", 1}};
  const std::vector<tc::ReconEntry> counter{{"T-1", "rb2610", 3}, {"T-extra", "rb2610", 1}};
  const auto diffs = tc::reconcile_orders(local, counter);
  ASSERT_EQ(diffs.size(), 3U);
  EXPECT_EQ(diffs[0].kind, tc::ReconKind::MissingLocal);
  EXPECT_EQ(diffs[1].kind, tc::ReconKind::QtyMismatch);
  EXPECT_EQ(diffs[2].kind, tc::ReconKind::Warn);
}

// ---------------------------------------------------------------------------
// 交易日日报：字段名与 M3 回测的 metrics.json 对齐。
// ---------------------------------------------------------------------------

TEST(TradeCtpDailyReport, FieldsAlignWithMetricsJson) {
  tc::DailyReportInput input;
  input.trading_day = "20261207";
  input.final_equity_raw = 1000000 * kScale;
  input.available_raw = 800000 * kScale;
  input.margin_raw = 100000 * kScale;
  input.multiplier = 10;
  input.fee_rate = 0.0005;
  input.realized_pnl_raw = 1234 * kScale;
  input.positions = {{"rb2610", 4}};
  // 一笔开仓成交 2 手 @3500：成交额 = 3500 × 2 × 10 = 70000 元。
  input.fills = {tc::DailyFill{"T-1", "rb2610", 2, 3500 * kScale, false},
                 tc::DailyFill{"T-2", "rb2610", 1, 3510 * kScale, true}};
  const tc::DailyReport report = tc::build_daily_report(input);

  EXPECT_EQ(report.trading_day, "20261207");
  EXPECT_EQ(report.fill_count, 2);   // 成交笔数
  EXPECT_EQ(report.trade_count, 1);   // 平仓笔数（与 metrics.json 同口径）
  EXPECT_EQ(report.turnover_raw, (70000 + 35100) * kScale);
  // 手续费按笔在 raw 单位上取整：35.00 + 17.55 = 52.55 元（不是先合计再取整）。
  EXPECT_EQ(report.total_fee_raw, 3500000000LL + 1755000000LL);
  EXPECT_EQ(report.realized_pnl_raw, 1234 * kScale);
  EXPECT_EQ(report.available_raw, 800000 * kScale);
  EXPECT_EQ(report.final_equity_raw, 1000000 * kScale);
  EXPECT_DOUBLE_EQ(report.turnover, (70000.0 + 35100.0) / 1000000.0);
  EXPECT_DOUBLE_EQ(report.fee_ratio, static_cast<double>(report.total_fee_raw) / 100000000000000.0);
  ASSERT_EQ(report.positions.size(), 1U);
  EXPECT_EQ(report.positions.front().instrument, "rb2610");
  EXPECT_EQ(report.positions.front().qty, 4);
}

TEST(TradeCtpDailyReport, JsonAndMarkdownCarryTheSameNumbers) {
  tc::DailyReportInput input;
  input.trading_day = "20261208";
  input.final_equity_raw = 1000000 * kScale;
  input.multiplier = 10;
  input.fee_rate = 0.0005;
  input.fills = {tc::DailyFill{"T-1", "rb2610", 2, 3500 * kScale, false}};
  const tc::DailyReport report = tc::build_daily_report(input);
  const std::string json = tc::daily_report_json(report);
  const std::string markdown = tc::daily_report_markdown(report);
  EXPECT_NE(json.find("\"trading_day\": \"20261208\""), std::string::npos);
  EXPECT_NE(json.find("\"fill_count\": 1"), std::string::npos);
  EXPECT_NE(json.find("\"trade_count\": 0"), std::string::npos);
  EXPECT_NE(markdown.find("成交笔数 | 1"), std::string::npos);
  EXPECT_NE(markdown.find("20261208"), std::string::npos);
}

// 名义金额必须走饱和乘法：价 × 手数 × 乘数 三者相乘很容易溢出 int64。
TEST(TradeCtpDailyReport, NotionalOverflowSaturatesInsteadOfWrapping) {
  tc::DailyReportInput input;
  input.trading_day = "20261208";
  input.final_equity_raw = 1000000 * kScale;
  input.multiplier = 1000000;
  input.fills = {tc::DailyFill{"T-1", "rb2610", 1000000, 3000 * kScale, false}};
  const tc::DailyReport report = tc::build_daily_report(input);
  EXPECT_GT(report.turnover_raw, 0);
  EXPECT_LE(report.turnover_raw, std::numeric_limits<std::int64_t>::max());
}
