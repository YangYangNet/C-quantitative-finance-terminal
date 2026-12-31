#include <gtest/gtest.h>

#include <string>

#include "qft/engine/paper_broker.hpp"
#include "qft/market/tencent_quote.hpp"

using namespace qft;

namespace {

core::Money money(const char* text) {
  return core::Money{core::Decimal::parse(text).value()};
}
core::Price price(const char* text) {
  return core::Price{core::Decimal::parse(text).value()};
}

market::Quote quote_at(const std::string& symbol, const char* cst, const char* px) {
  market::Quote q;
  q.ts = market::parse_cst_timestamp(cst).value();
  q.symbol = symbol;
  q.last = price(px);
  q.prev_close = q.last;
  q.open = q.last;
  q.high = q.last;
  q.low = q.last;
  return q;
}

engine::Decision decision(const std::string& id, const std::string& symbol, core::Timestamp ts,
                          engine::DecisionAction action, std::int64_t qty) {
  engine::Decision d;
  d.decision_id = id;
  d.ts = ts;
  d.symbol = symbol;
  d.action = action;
  d.qty = qty;
  d.reason = "test";
  d.model_version = "ma-cross@1";
  return d;
}

}  // namespace

TEST(VirtualLedger, ConservesCapitalAcrossRoundTrip) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;

  engine::VirtualFill buy;
  buy.decision_ts = 1;
  buy.ts = 2;
  buy.symbol = "sh600519";
  buy.action = engine::DecisionAction::buy;
  buy.qty = 100;
  buy.price = price("100.00");
  buy.fee = money("5.00");
  auto pnl0 = ledger.apply(buy);
  ASSERT_TRUE(pnl0.has_value()) << pnl0.error().message;
  EXPECT_EQ(pnl0->v.to_string(2), "0.00");

  ledger.mark("sh600519", price("100.00"));
  EXPECT_EQ(ledger.cash().v.to_string(2), "989995.00");
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "-5.00");
  EXPECT_EQ(ledger.equity().v.to_string(2), "999995.00");
  EXPECT_EQ((ledger.initial_cash() + ledger.realized() + ledger.unrealized()).v.to_string(2),
            "999995.00");

  ledger.mark("sh600519", price("110.00"));
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "995.00");
  EXPECT_EQ(ledger.equity().v.to_string(2), "1000995.00");

  engine::VirtualFill sell;
  sell.decision_ts = 3;
  sell.ts = 4;
  sell.symbol = "sh600519";
  sell.action = engine::DecisionAction::sell;
  sell.qty = 100;
  sell.price = price("110.00");
  sell.fee = money("5.00");
  auto pnl1 = ledger.apply(sell);
  ASSERT_TRUE(pnl1.has_value());
  EXPECT_EQ(pnl1->v.to_string(2), "990.00");
  EXPECT_EQ(ledger.cash().v.to_string(2), "1000990.00");
  EXPECT_EQ(ledger.realized().v.to_string(2), "990.00");
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "0.00");
  EXPECT_EQ(ledger.equity().v.to_string(2), "1000990.00");
  EXPECT_EQ(ledger.position_qty("sh600519"), 0);
  EXPECT_TRUE(ledger.positions().empty());
}

TEST(VirtualLedger, PartialSellAllocatesCostBasis) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::VirtualFill buy;
  buy.ts = 2;
  buy.symbol = "sh600519";
  buy.action = engine::DecisionAction::buy;
  buy.qty = 200;
  buy.price = price("10.00");
  ASSERT_TRUE(ledger.apply(buy).has_value());
  ledger.mark("sh600519", price("12.00"));

  engine::VirtualFill sell;
  sell.ts = 4;
  sell.symbol = "sh600519";
  sell.action = engine::DecisionAction::sell;
  sell.qty = 100;
  sell.price = price("12.00");
  auto pnl = ledger.apply(sell);
  ASSERT_TRUE(pnl.has_value());
  EXPECT_EQ(pnl->v.to_string(2), "200.00");
  EXPECT_EQ(ledger.position_qty("sh600519"), 100);
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "200.00");
  EXPECT_EQ(ledger.equity().v.to_string(2), "1000400.00");
  EXPECT_EQ((ledger.initial_cash() + ledger.realized() + ledger.unrealized()).v.to_string(2),
            "1000400.00");
}

TEST(PaperBroker, FillsOnNextStrictlyLaterQuoteWithSlippageAndFee) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 2;
  a.fee_bps = 3;
  engine::PaperBroker broker(ledger, a);

  const auto t = market::parse_cst_timestamp("20261231093010").value();
  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t, engine::DecisionAction::buy, 100))
                  .has_value());

  // 同一时间戳的行情不算「下一笔」：不得提前成交。
  const auto same = broker.on_quote(quote_at("sh600519", "20261231093010", "100.00"), true);
  EXPECT_TRUE(same.fills.empty());
  EXPECT_EQ(broker.pending_count(), 1u);

  const auto next = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  ASSERT_EQ(next.fills.size(), 1u);
  EXPECT_GT(next.fills[0].ts, next.fills[0].decision_ts);
  EXPECT_EQ(next.fills[0].price.v.to_string(2), "100.02");
  EXPECT_EQ(next.fills[0].fee.v.to_string(4), "3.0006");
  EXPECT_EQ(broker.pending_count(), 0u);
  EXPECT_TRUE(next.samples.empty());
}

TEST(PaperBroker, StopBlocksDecisionsButKeepsMarking) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  const auto filled = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  ASSERT_EQ(filled.fills.size(), 1u);

  // 挂起一笔卖出，随后停止决策：不得成交、不得产生样本，但持仓仍随真实价盯市。
  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519",
                                     market::parse_cst_timestamp("20261231093012").value(),
                                     engine::DecisionAction::exit, 0))
                  .has_value());
  const auto stopped = broker.on_quote(quote_at("sh600519", "20261231093013", "105.00"), false);
  EXPECT_TRUE(stopped.fills.empty());
  EXPECT_TRUE(stopped.samples.empty());
  EXPECT_EQ(ledger.position_qty("sh600519"), 100);
  EXPECT_EQ(broker.pending_count(), 0u);
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "495.00");

  // 恢复后按当下最新快照继续，不补算停机期间的决策。
  const auto resumed = broker.on_quote(quote_at("sh600519", "20261231093020", "115.00"), true);
  EXPECT_TRUE(resumed.fills.empty());
  EXPECT_TRUE(resumed.samples.empty());
  EXPECT_EQ(ledger.unrealized().v.to_string(2), "1495.00");
}

TEST(PaperBroker, SellAndExitCreateTrainingSamples) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  ASSERT_EQ(broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true).fills.size(),
            1u);

  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519",
                                     market::parse_cst_timestamp("20261231093012").value(),
                                     engine::DecisionAction::sell, 40))
                  .has_value());
  const auto sold = broker.on_quote(quote_at("sh600519", "20261231093013", "110.00"), true);
  ASSERT_EQ(sold.fills.size(), 1u);
  ASSERT_EQ(sold.samples.size(), 1u);
  EXPECT_EQ(sold.samples[0].sample_id, "S-1");
  EXPECT_EQ(sold.samples[0].decision_id, "D-2");
  EXPECT_EQ(sold.samples[0].qty, 40);
  EXPECT_EQ(sold.samples[0].realized_pnl.v.raw(), sold.fills[0].realized_pnl.v.raw());
  EXPECT_EQ(sold.samples[0].reason, "test");
  EXPECT_EQ(sold.samples[0].assumptions.fee_bps, a.fee_bps);

  ASSERT_TRUE(broker.submit(decision("D-3", "sh600519",
                                     market::parse_cst_timestamp("20261231093014").value(),
                                     engine::DecisionAction::exit, 0))
                  .has_value());
  const auto exited = broker.on_quote(quote_at("sh600519", "20261231093015", "112.00"), true);
  ASSERT_EQ(exited.fills.size(), 1u);
  ASSERT_EQ(exited.samples.size(), 1u);
  EXPECT_EQ(exited.samples[0].sample_id, "S-2");
  EXPECT_EQ(ledger.position_qty("sh600519"), 0);
}

TEST(PaperBroker, RejectsWithExplicitReason) {
  engine::VirtualLedger small(money("100.00"));
  engine::FillAssumptions a;
  engine::PaperBroker broker(small, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  // 资金不足
  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  auto r1 = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  EXPECT_TRUE(r1.fills.empty());
  ASSERT_EQ(r1.rejections.size(), 1u);
  EXPECT_EQ(r1.rejections[0].reason, "insufficient_cash");

  // 无持仓撤出
  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519",
                                     market::parse_cst_timestamp("20261231093012").value(),
                                     engine::DecisionAction::exit, 0))
                  .has_value());
  auto r2 = broker.on_quote(quote_at("sh600519", "20261231093013", "100.00"), true);
  EXPECT_TRUE(r2.fills.empty());
  ASSERT_EQ(r2.rejections.size(), 1u);
  EXPECT_EQ(r2.rejections[0].reason, "exit_without_position");
}

TEST(PaperBroker, NextBarOpenPricingFillsAtNextClosedBarOpen) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.pricing = engine::FillPricing::next_bar_open;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();
  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());

  // 普通行情不触发 next_bar_open 成交。
  const auto q = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  EXPECT_TRUE(q.fills.empty());

  market::Bar bar;
  bar.ts = market::parse_cst_timestamp("20261231093100").value();
  bar.symbol = "sh600519";
  bar.open = price("101.00");
  bar.high = price("102.00");
  bar.low = price("100.00");
  bar.close = price("101.50");
  const auto filled = broker.on_bar(bar, true);
  ASSERT_EQ(filled.fills.size(), 1u);
  EXPECT_EQ(filled.fills[0].price.v.to_string(2), "101.00");
  EXPECT_EQ(filled.fills[0].ts, bar.ts);
  EXPECT_GT(filled.fills[0].ts, filled.fills[0].decision_ts);
}

TEST(PaperBroker, LimitPricingWaitsForCrossAndFillsAtLimitOrBetter) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.pricing = engine::FillPricing::limit;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();
  auto d = decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100);
  d.limit_price = price("99.00");
  ASSERT_TRUE(broker.submit(d).has_value());

  const auto above = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  EXPECT_TRUE(above.fills.empty());
  EXPECT_EQ(broker.pending_count(), 1u);

  const auto hit = broker.on_quote(quote_at("sh600519", "20261231093012", "98.50"), true);
  ASSERT_EQ(hit.fills.size(), 1u);
  EXPECT_EQ(hit.fills[0].price.v.to_string(2), "98.50");
}

TEST(PaperBroker, VolumeCapPartiallyFillsAndRejectsWhenNoLiquidity) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.max_volume_ratio_bps = 1000;  // 10% 成交量
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();
  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());

  auto quote = quote_at("sh600519", "20261231093011", "100.00");
  quote.volume_lots = 1;  // 100 股 × 10% = 10 股
  const auto partial = broker.on_quote(quote, true);
  ASSERT_EQ(partial.fills.size(), 1u);
  EXPECT_EQ(partial.fills[0].qty, 10);
  EXPECT_EQ(partial.fills[0].price.v.to_string(2), "100.00");

  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519",
                                     market::parse_cst_timestamp("20261231093012").value(),
                                     engine::DecisionAction::buy, 100))
                  .has_value());
  auto empty = quote_at("sh600519", "20261231093013", "100.00");
  empty.volume_lots = 0;
  const auto rejected = broker.on_quote(empty, true);
  EXPECT_TRUE(rejected.fills.empty());
  ASSERT_EQ(rejected.rejections.size(), 1u);
  EXPECT_EQ(rejected.rejections[0].reason, "volume_cap_exceeded");
}

TEST(PriceBand, UsesBoardSpecificLimitsAndCentRounding) {
  engine::PriceBand band{};
  ASSERT_TRUE(engine::price_band_of("sh600519", price("10.00"), band));
  EXPECT_EQ(band.upper.v.to_string(2), "11.00");
  EXPECT_EQ(band.lower.v.to_string(2), "9.00");

  ASSERT_TRUE(engine::price_band_of("sz300750", price("100.00"), band));
  EXPECT_EQ(band.upper.v.to_string(2), "120.00");
  EXPECT_EQ(band.lower.v.to_string(2), "80.00");

  ASSERT_TRUE(engine::price_band_of("sh688981", price("10.00"), band));
  EXPECT_EQ(band.upper.v.to_string(2), "12.00");
  EXPECT_EQ(band.lower.v.to_string(2), "8.00");

  ASSERT_TRUE(engine::price_band_of("bj830799", price("10.00"), band));
  EXPECT_EQ(band.upper.v.to_string(2), "13.00");
  EXPECT_EQ(band.lower.v.to_string(2), "7.00");

  // 非 A 股代码段与无效昨收：不猜测，返回 false。
  EXPECT_FALSE(engine::price_band_of("xx123456", price("10.00"), band));
  EXPECT_FALSE(engine::price_band_of("sh600519", price("0"), band));
}

TEST(TradingRules, LotSizeRejectsOddBuyButAllowsOddSell) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.rules.enforce_lot_size = true;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 150))
                  .has_value());
  const auto rejected = broker.on_quote(quote_at("sh600519", "20261231093011", "100.00"), true);
  EXPECT_TRUE(rejected.fills.empty());
  ASSERT_EQ(rejected.rejections.size(), 1u);
  EXPECT_EQ(rejected.rejections[0].reason, "lot_size");
  EXPECT_EQ(ledger.position_qty("sh600519"), 0);

  // 整手买入成功；零股卖出（如配股所得）不在只读校验范围，允许整笔卖出。
  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  ASSERT_EQ(broker.on_quote(quote_at("sh600519", "20261231093012", "100.00"), true).fills.size(),
            1u);
  ASSERT_TRUE(broker.submit(decision("D-3", "sh600519", t0, engine::DecisionAction::sell, 50))
                  .has_value());
  const auto sold = broker.on_quote(quote_at("sh600519", "20261231093013", "100.00"), true);
  ASSERT_EQ(sold.fills.size(), 1u);
  EXPECT_EQ(sold.fills[0].qty, 50);
}

TEST(TradingRules, PriceLimitBlocksLimitUpBuyAndLimitDownSell) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.rules.price_limit = true;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  // 先在正常价买入 100 股。
  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  ASSERT_EQ(broker.on_quote(quote_at("sh600519", "20261231093011", "10.00"), true).fills.size(),
            1u);

  // 涨停（昨收 10.00 → 涨停 11.00）：买入被拒。
  auto limit_up = quote_at("sh600519", "20261231093012", "11.00");
  limit_up.prev_close = price("10.00");
  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  const auto buy_blocked = broker.on_quote(limit_up, true);
  EXPECT_TRUE(buy_blocked.fills.empty());
  ASSERT_EQ(buy_blocked.rejections.size(), 1u);
  EXPECT_EQ(buy_blocked.rejections[0].reason, "limit_up");

  // 跌停（昨收 10.00 → 跌停 9.00）：卖出被拒。
  auto limit_down = quote_at("sh600519", "20261231093013", "9.00");
  limit_down.prev_close = price("10.00");
  ASSERT_TRUE(broker.submit(decision("D-3", "sh600519", t0, engine::DecisionAction::exit, 0))
                  .has_value());
  const auto sell_blocked = broker.on_quote(limit_down, true);
  EXPECT_TRUE(sell_blocked.fills.empty());
  ASSERT_EQ(sell_blocked.rejections.size(), 1u);
  EXPECT_EQ(sell_blocked.rejections[0].reason, "limit_down");
  EXPECT_EQ(ledger.position_qty("sh600519"), 100);
}

TEST(TradingRules, TPlusOneBlocksSameDaySellAndAllowsNextDay) {
  engine::VirtualLedger ledger(money("1000000.00"));
  engine::FillAssumptions a;
  a.slippage_bps = 0;
  a.fee_bps = 0;
  a.rules.t_plus_one = true;
  engine::PaperBroker broker(ledger, a);
  const auto t0 = market::parse_cst_timestamp("20261231093010").value();

  ASSERT_TRUE(broker.submit(decision("D-1", "sh600519", t0, engine::DecisionAction::buy, 100))
                  .has_value());
  ASSERT_EQ(broker.on_quote(quote_at("sh600519", "20261231093011", "10.00"), true).fills.size(),
            1u);
  EXPECT_EQ(ledger.sellable_qty("sh600519", market::parse_cst_timestamp("20261231093012").value()),
            0);

  // 当日卖出：拒绝。
  ASSERT_TRUE(broker.submit(decision("D-2", "sh600519", t0, engine::DecisionAction::exit, 0))
                  .has_value());
  const auto same_day = broker.on_quote(quote_at("sh600519", "20261231093013", "10.50"), true);
  EXPECT_TRUE(same_day.fills.empty());
  ASSERT_EQ(same_day.rejections.size(), 1u);
  EXPECT_EQ(same_day.rejections[0].reason, "t_plus_one");
  EXPECT_EQ(ledger.position_qty("sh600519"), 100);

  // 次日卖出：成交。
  ASSERT_TRUE(broker.submit(decision("D-3", "sh600519", t0, engine::DecisionAction::exit, 0))
                  .has_value());
  const auto next_day = broker.on_quote(quote_at("sh600519", "20270104093011", "10.60"), true);
  ASSERT_EQ(next_day.fills.size(), 1u);
  EXPECT_EQ(ledger.position_qty("sh600519"), 0);
}

TEST(PaperBroker, RulesDisabledByDefaultKeepLegacyBehavior) {
  engine::FillAssumptions a;
  EXPECT_FALSE(a.rules.enforce_lot_size);
  EXPECT_FALSE(a.rules.t_plus_one);
  EXPECT_FALSE(a.rules.price_limit);
}
