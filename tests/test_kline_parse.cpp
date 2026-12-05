#include <qft/core/decimal.hpp>
#include <qft/market/binance.hpp>
#include <qft/storage/replay_feed.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>

namespace {

// 注意：这是【往返/字段映射测试】，不是"实时数据与官方数据对账"。
// 它用官方 bar 反构造 kline JSON，再走 parse_kline 比回原值，只能证明
// "JSON 字段 → KlineRow 字段"的映射、单位与时间口径没写错；不能证明
// 实时订阅收到的 kline 与官方 1m 一致。真正的交叉流对拍见 KlineCrossFlow。
std::string to_kline_event(const qft::storage::BarRow& bar) {
  const auto dec = [](std::int64_t raw) {
    return qft::core::Decimal::from_raw(raw).to_string(8);
  };
  const auto open_ms = bar.ts / 1'000'000;
  std::ostringstream json;
  json << R"({"e":"kline","E":)" << (open_ms + 59'999) << R"(,"s":")" << bar.symbol
       << R"(","k":{"t":)" << open_ms << R"(,"T":)" << (open_ms + 59'999)
       << R"(,"s":")" << bar.symbol << R"(","i":"1m",)"
       << R"("o":")" << dec(bar.open) << R"(","h":")" << dec(bar.high) << R"(","l":")"
       << dec(bar.low) << R"(","c":")" << dec(bar.close) << R"(","v":")" << dec(bar.volume)
       << R"(","q":")" << dec(bar.turnover) << R"(","x":true}})";
  return json.str();
}

TEST(KlineParseTest, OfficialBarsRoundTripValidatesFieldMapping) {
  const char* root = std::getenv("QFT_KLINE_RECONCILE_ROOT");
  if (!root || !std::filesystem::exists(root)) {
    GTEST_SKIP() << "set QFT_KLINE_RECONCILE_ROOT to a data lake with official BINANCE 1m bars";
  }
  qft::storage::ReplayOptions options;
  options.data_root = root;
  options.timeframe = "1m";
  options.exchange = "BINANCE";
  qft::storage::ReplayFeed feed;
  ASSERT_TRUE(feed.open(options)) << "cannot open official 1m bars at " << root;

  qft::storage::BarRow official;
  std::size_t compared = 0;
  std::size_t day_count = 0;
  std::int64_t current_day = -1;
  while (compared < 3 * 1440 && feed.next(official)) {
    const auto day = official.ts / (86'400LL * 1'000'000'000LL);
    if (current_day < 0) current_day = day;
    if (day != current_day) {
      ++day_count;
      if (day_count >= 3) break;  // 只取 3 个交易日的官方数据
      current_day = day;
    }

    std::string error;
    const auto row = qft::market::parse_kline(to_kline_event(official), &error);
    ASSERT_TRUE(row.has_value()) << error << " | " << to_kline_event(official);
    EXPECT_EQ(row->ts, official.ts);
    EXPECT_EQ(row->close_ts, official.ts + 60LL * 1'000'000'000LL);
    EXPECT_EQ(row->symbol, official.symbol);
    EXPECT_EQ(row->open, official.open);
    EXPECT_EQ(row->high, official.high);
    EXPECT_EQ(row->low, official.low);
    EXPECT_EQ(row->close, official.close);
    EXPECT_EQ(row->volume, official.volume);
    // 旧版导入数据可能没有把交易所成交额带进来；有值时必须逐字段一致。
    if (official.turnover != 0) EXPECT_EQ(row->turnover, official.turnover);
    ++compared;
  }
  EXPECT_GE(compared, 3U * 1440U - 2U) << "official lake does not cover 3 full UTC days";
  feed.close();
}

}  // namespace
