#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "qft/market/http_feed.hpp"
#include "qft/market/tencent_quote.hpp"

using namespace qft;
using namespace qft::market;

namespace {

std::string read_sample() {
  std::ifstream in("tests/market/data/tencent_a_share_sample.txt", std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Quote make_quote(const std::string& symbol, std::string_view cst, std::string_view price,
                 std::int64_t lots = 100) {
  Quote q;
  q.ts = parse_cst_timestamp(cst).value();
  q.symbol = symbol;
  q.last = core::Price{core::Decimal::parse(price).value()};
  q.prev_close = q.last;
  q.open = q.last;
  q.high = q.last;
  q.low = q.last;
  q.volume_lots = lots;
  return q;
}

}  // namespace

TEST(TencentQuote, ParsesRealSnapshotAndMatchesSinaCrossCheck) {
  const auto res = parse_tencent_quotes(read_sample());
  ASSERT_TRUE(res.has_value()) << res.error().message;
  ASSERT_EQ(res->size(), 2u);

  const Quote& maotai = (*res)[0];
  EXPECT_EQ(maotai.symbol, "sh600519");
  EXPECT_EQ(maotai.open.v.to_string(2), "1567.90");
  EXPECT_EQ(maotai.high.v.to_string(2), "1576.00");
  EXPECT_EQ(maotai.low.v.to_string(2), "1559.00");
  EXPECT_EQ(maotai.quality, 0);

  const Quote& pingan = (*res)[1];
  EXPECT_EQ(pingan.symbol, "sz000001");
  EXPECT_EQ(pingan.last.v.to_string(2), "12.20");
  EXPECT_EQ(pingan.prev_close.v.to_string(2), "12.32");
  EXPECT_EQ(pingan.open.v.to_string(2), "12.30");
  EXPECT_EQ(pingan.high.v.to_string(2), "12.33");
  EXPECT_EQ(pingan.low.v.to_string(2), "12.13");
  EXPECT_EQ(pingan.turnover.v.to_string(0), "643920000");
  EXPECT_EQ(pingan.quality, 0);

  // CST 2026-12-31 10:36:39 = UTC 02:36:39
  const auto ts = parse_cst_timestamp("20261231103639");
  ASSERT_TRUE(ts.has_value());
  EXPECT_EQ(pingan.ts, *ts);
  EXPECT_EQ(core::Timestamp(1798684599000000000LL), *ts);
}

TEST(TencentQuote, RejectsMalformedPayload) {
  EXPECT_FALSE(parse_tencent_quotes("v_sh600519=\"1~bad~600519~12.20\";").has_value());
  EXPECT_FALSE(parse_cst_timestamp("20261301120000").has_value());
  EXPECT_FALSE(parse_cst_timestamp("20261231126000").has_value());
  EXPECT_EQ(parse_cst_timestamp("2026123110363X").error().code,
            core::Status::market_data_error);
}

TEST(QualityGate, MarksWithoutAlteringPrice) {
  QualityGate gate;
  auto q1 = make_quote("sh600519", "20261231093001", "1564.01", 100);
  EXPECT_EQ(gate.inspect(q1, q1.ts).quality, 0);

  auto dup = q1;
  EXPECT_TRUE(has_flag(gate.inspect(dup, dup.ts).quality, QualityFlag::duplicate));

  auto order = make_quote("sh600519", "20261231093000", "1564.02", 101);
  EXPECT_TRUE(has_flag(gate.inspect(order, order.ts).quality, QualityFlag::out_of_order));

  auto stale = make_quote("sh600519", "20261231093102", "1564.03", 102);
  EXPECT_TRUE(has_flag(gate.inspect(stale, stale.ts + 20'000'000'000LL).quality,
                       QualityFlag::stale));

  auto gap = make_quote("sh600519", "20261231094500", "1564.04", 103);
  EXPECT_TRUE(has_flag(gate.inspect(gap, gap.ts).quality, QualityFlag::gap));
  EXPECT_EQ(gap.last.v.to_string(2), "1564.04");

  auto jump = make_quote("sh600519", "20261231094501", "1800.00", 104);
  EXPECT_TRUE(has_flag(gate.inspect(jump, jump.ts).quality, QualityFlag::anomalous_jump));
  EXPECT_EQ(jump.last.v.to_string(2), "1800.00");
}

TEST(BarAggregator, EmitsOnlyClosedBarsAndUsesVolumeDelta) {
  BarAggregator agg(Timeframe::m1);
  auto q1 = make_quote("sh600519", "20261231093010", "1564.01", 100);
  auto q2 = make_quote("sh600519", "20261231093040", "1565.02", 150);
  EXPECT_TRUE(agg.on_quote(q1).empty());
  EXPECT_TRUE(agg.on_quote(q2).empty());

  auto q3 = make_quote("sh600519", "20261231093105", "1563.00", 180);
  const auto closed = agg.on_quote(q3);
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].ts, parse_cst_timestamp("20261231093000").value());
  EXPECT_EQ(closed[0].open.v.to_string(2), "1564.01");
  EXPECT_EQ(closed[0].high.v.to_string(2), "1565.02");
  EXPECT_EQ(closed[0].low.v.to_string(2), "1564.01");
  EXPECT_EQ(closed[0].close.v.to_string(2), "1565.02");
  EXPECT_EQ(closed[0].volume_lots, 50);
}

TEST(BarAggregator, BlockedQuoteDoesNotBuildBar) {
  BarAggregator agg(Timeframe::m1);
  auto q1 = make_quote("sh600519", "20261231093010", "1564.01", 100);
  q1.quality = static_cast<std::uint16_t>(QualityFlag::gap);
  EXPECT_TRUE(agg.on_quote(q1).empty());

  auto q2 = make_quote("sh600519", "20261231093020", "1564.02", 110);
  EXPECT_TRUE(agg.on_quote(q2).empty());

  auto q3 = make_quote("sh600519", "20261231093110", "1564.03", 120);
  const auto closed = agg.on_quote(q3);
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].open.v.to_string(2), "1564.02");
  EXPECT_EQ(closed[0].close.v.to_string(2), "1564.02");
}

TEST(Backoff, ExponentialWithCapAndReset) {
  Backoff backoff(1000, 5000);
  EXPECT_EQ(backoff.on_failure(), 1000);
  EXPECT_EQ(backoff.on_failure(), 2000);
  EXPECT_EQ(backoff.on_failure(), 4000);
  EXPECT_EQ(backoff.on_failure(), 5000);
  EXPECT_EQ(backoff.consecutive_failures(), 4);
  backoff.on_success();
  EXPECT_EQ(backoff.consecutive_failures(), 0);
  EXPECT_EQ(backoff.on_failure(), 1000);
}

TEST(TencentFeed, LiveFetchWhenEnabled) {
  if (std::getenv("QFT_LIVE_MARKET_TEST") == nullptr) {
    GTEST_SKIP() << "set QFT_LIVE_MARKET_TEST=1 to run live fetch";
  }
  const auto res = fetch_tencent_quotes({"sh600519", "sz000001"});
  ASSERT_TRUE(res.has_value()) << res.error().message;
  ASSERT_GE(res->quotes.size(), 2u);
  for (const auto& q : res->quotes) {
    EXPECT_GT(q.last.v.raw(), 0);
    EXPECT_GT(q.prev_close.v.raw(), 0);
  }
  EXPECT_GE(res->latency_ms, 0);
  EXPECT_EQ(res->quotes[0].symbol, "sh600519");
}

TEST(TencentQuote, LargeTurnoverIsFlaggedInsteadOfSilentlySaturated) {
  std::ifstream in("tests/market/data/tencent_a_share_sample.txt", std::ios::binary);
  const std::string original((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
  const std::string needle = "~165866~";
  const std::size_t pos = original.find(needle);
  ASSERT_NE(pos, std::string::npos);
  std::string payload = original;
  payload.replace(pos, needle.size(), "~99999999999~");

  const auto parsed = parse_tencent_quotes(payload);
  ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
  ASSERT_EQ(parsed->size(), 2u);
  // 指数成交额常见超出 int64 定点范围：饱和保存并披露，但不再打阻断性的 anomalous_jump。
  EXPECT_TRUE(has_flag((*parsed)[0].quality, QualityFlag::turnover_saturated));
  EXPECT_FALSE(has_flag((*parsed)[0].quality, QualityFlag::anomalous_jump));
  EXPECT_FALSE(has_flag((*parsed)[1].quality, QualityFlag::turnover_saturated));
}
