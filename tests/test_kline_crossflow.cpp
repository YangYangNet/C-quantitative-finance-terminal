#include <qft/core/decimal.hpp>
#include <qft/market/binance.hpp>
#include <qft/market/cross_flow_validator.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::int64_t kBaseMs = 1'735'689'600'000LL;

std::string dec_text(std::int64_t raw) {
  return qft::core::Decimal::from_raw(raw).to_string(8);
}

std::string trade_json(std::int64_t id, std::int64_t price, std::int64_t qty,
                       std::int64_t trade_ms, bool maker) {
  std::ostringstream out;
  out << R"({"e":"aggTrade","E":)" << trade_ms << R"(,"s":"BTCUSDT","a":)" << id << R"(,"p":")"
      << dec_text(price) << R"(","q":")" << dec_text(qty) << R"(","T":)" << trade_ms
      << R"(,"m":)" << (maker ? "true" : "false") << '}';
  return out.str();
}

std::string kline_json(std::int64_t open_ms, std::int64_t open, std::int64_t high,
                       std::int64_t low, std::int64_t close, std::int64_t volume,
                       std::int64_t turnover) {
  std::ostringstream out;
  out << R"({"e":"kline","E":)" << (open_ms + 59'999) << R"(,"s":"BTCUSDT","k":{"t":)"
      << open_ms << R"(,"T":)" << (open_ms + 59'999) << R"(,"s":"BTCUSDT","i":"1m",)"
      << R"("o":")" << dec_text(open) << R"(","h":")" << dec_text(high) << R"(","l":")"
      << dec_text(low) << R"(","c":")" << dec_text(close) << R"(","v":")" << dec_text(volume)
      << R"(","q":")" << dec_text(turnover) << R"(","x":true}})";
  return out.str();
}

struct Fixture {
  std::vector<qft::market::AggTradeRow> trades;
  std::int64_t open = 0;
  std::int64_t high = 0;
  std::int64_t low = 0;
  std::int64_t close = 0;
  std::int64_t volume = 0;
  std::int64_t turnover = 0;
};

Fixture make_fixture() {
  Fixture fixture;
  const std::vector<std::pair<std::int64_t, std::int64_t>> prices_qty{
      {10'000'000'000LL, 500'000'000LL},   // 100.00000000 @ 5
      {10'100'000'000LL, 1'000'000'000LL},  // 101 @ 10
      {9'900'000'000LL, 250'000'000LL},     // 99 @ 2.5
  };
  std::int64_t id = 1;
  for (const auto& [price, qty] : prices_qty) {
    std::string error;
    const auto trade = qft::market::parse_agg_trade(
        trade_json(id++, price, qty, kBaseMs + 1000 * id, id % 2 == 0), &error);
    EXPECT_TRUE(trade.has_value()) << error;
    if (trade) fixture.trades.push_back(*trade);
    fixture.high = fixture.trades.size() == 1 ? price : std::max(fixture.high, price);
    fixture.low = fixture.trades.size() == 1 ? price : std::min(fixture.low, price);
    fixture.volume = qft::core::saturated_add(fixture.volume, qty);
    fixture.turnover = qft::core::saturated_add(
        fixture.turnover, qft::core::mul_fixed8(price, qty));
  }
  fixture.open = fixture.trades.front().price;
  fixture.close = fixture.trades.back().price;
  return fixture;
}

}  // namespace

TEST(AggTradeParseTest, MapsExchangeFields) {
  std::string error;
  const auto row = qft::market::parse_agg_trade(
      R"({"e":"aggTrade","E":1735689600123,"s":"BTCUSDT","a":42,"p":"42000.50000000",)"
      R"("q":"0.12500000","f":40,"l":42,"T":1735689600120,"m":true})",
      &error);
  ASSERT_TRUE(row.has_value()) << error;
  EXPECT_EQ(row->symbol, "BTCUSDT");
  EXPECT_EQ(row->trade_id, 42);
  EXPECT_EQ(row->event_ts, 1'735'689'600'123LL * 1'000'000LL);
  EXPECT_EQ(row->ts, 1'735'689'600'120LL * 1'000'000LL);
  EXPECT_EQ(row->price, 4'200'050'000'000LL);
  EXPECT_EQ(row->qty, 12'500'000LL);
  EXPECT_TRUE(row->buyer_maker);
}

TEST(AggTradeParseTest, RejectsBrokenEvent) {
  std::string error;
  EXPECT_FALSE(qft::market::parse_agg_trade(
      R"({"e":"kline","E":1,"s":"BTCUSDT"})", &error));
  EXPECT_FALSE(qft::market::parse_agg_trade(
      R"({"e":"aggTrade","E":1,"s":"BTCUSDT","a":1,"p":"0","q":"1","T":1,"m":true})", &error));
}

TEST(KlineCrossFlow, TradesReconstructKlineOhlcv) {
  const auto fixture = make_fixture();
  std::string error;
  const auto kline = qft::market::parse_kline(
      kline_json(kBaseMs, fixture.open, fixture.high, fixture.low, fixture.close, fixture.volume,
                 fixture.turnover),
      &error);
  ASSERT_TRUE(kline.has_value()) << error;

  qft::market::CrossFlowValidator validator;
  for (const auto& trade : fixture.trades) validator.on_agg_trade(trade);
  validator.on_kline(*kline);
  const auto result = validator.finish();
  EXPECT_EQ(result.minutes_with_both, 1U);
  EXPECT_EQ(result.matched_minutes, 1U);
  EXPECT_EQ(result.mismatch_count, 0U);
  EXPECT_EQ(result.trades, fixture.trades.size());
}

TEST(KlineCrossFlow, DetectsWrongVolumeAndUnclosedKline) {
  const auto fixture = make_fixture();
  std::string error;
  const auto kline = qft::market::parse_kline(
      kline_json(kBaseMs, fixture.open, fixture.high, fixture.low, fixture.close,
                 fixture.volume + 1'000'000'000LL, fixture.turnover),
      &error);
  ASSERT_TRUE(kline.has_value()) << error;
  qft::market::CrossFlowValidator validator;
  for (const auto& trade : fixture.trades) validator.on_agg_trade(trade);
  validator.on_kline(*kline);
  const auto bad = validator.finish();
  EXPECT_EQ(bad.minutes_with_both, 1U);
  EXPECT_EQ(bad.matched_minutes, 0U);
  EXPECT_GE(bad.mismatch_count, 1U);
  ASSERT_FALSE(bad.mismatches.empty());
  EXPECT_EQ(bad.mismatches.front().field, "volume");

  qft::market::CrossFlowValidator unclosed;
  for (const auto& trade : fixture.trades) unclosed.on_agg_trade(trade);
  auto forming = *kline;
  forming.closed = false;
  unclosed.on_kline(forming);
  EXPECT_EQ(unclosed.finish().minutes_with_both, 0U);
}

TEST(KlineCrossFlow, SkipsWarmupAndDisconnectedMinutes) {
  const auto fixture = make_fixture();
  std::string error;
  const auto kline = qft::market::parse_kline(
      kline_json(kBaseMs, fixture.open, fixture.high, fixture.low, fixture.close, fixture.volume,
                 fixture.turnover),
      &error);
  ASSERT_TRUE(kline.has_value()) << error;

  // 订阅发生在这一分钟中途：成交只覆盖半分钟，不能判为不一致。
  qft::market::CrossFlowValidator warmup;
  warmup.set_start_ts(kBaseMs * 1'000'000LL + 30LL * 1'000'000'000LL);
  for (const auto& trade : fixture.trades) warmup.on_agg_trade(trade);
  warmup.on_kline(*kline);
  EXPECT_EQ(warmup.finish().minutes_with_both, 0U);

  // 断线分钟同样跳过。
  qft::market::CrossFlowValidator gap;
  gap.mark_gap(kBaseMs * 1'000'000LL);
  for (const auto& trade : fixture.trades) gap.on_agg_trade(trade);
  gap.on_kline(*kline);
  EXPECT_EQ(gap.finish().minutes_with_both, 0U);
}

TEST(KlineCrossFlow, RestoresOutOfOrderTradesById) {
  const auto fixture = make_fixture();
  std::string error;
  const auto kline = qft::market::parse_kline(
      kline_json(kBaseMs, fixture.open, fixture.high, fixture.low, fixture.close, fixture.volume,
                 fixture.turnover),
      &error);
  ASSERT_TRUE(kline.has_value()) << error;
  qft::market::CrossFlowValidator validator;
  for (auto it = fixture.trades.rbegin(); it != fixture.trades.rend(); ++it) {
    validator.on_agg_trade(*it);
  }
  validator.on_kline(*kline);
  const auto result = validator.finish();
  EXPECT_EQ(result.matched_minutes, 1U);
  EXPECT_EQ(result.mismatch_count, 0U);
}
