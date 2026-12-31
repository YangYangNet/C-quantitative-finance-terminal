#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "qft/market/instrument.hpp"
#include "qft/market/tencent_quote.hpp"
#include "qft/market/types.hpp"

using namespace qft;
using namespace qft::market;

namespace {

namespace fs = std::filesystem;

fs::path write_temp(const std::string& name, const std::string& content) {
  const fs::path dir = fs::current_path() / "build" / "unit_tmp";
  fs::create_directories(dir);
  const fs::path path = dir / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
  return path;
}

Quote mk(const char* cst, const char* px, std::int64_t lots = 100) {
  Quote q;
  q.ts = parse_cst_timestamp(cst).value();
  q.symbol = "sh600519";
  q.last = core::Price{core::Decimal::parse(px).value()};
  q.prev_close = q.last;
  q.open = q.last;
  q.high = q.last;
  q.low = q.last;
  q.volume_lots = lots;
  return q;
}

}  // namespace

TEST(QualityGate, FlagsZeroVolumeWithoutAlteringPrice) {
  QualityGate gate;
  const auto q = mk("20261231093001", "1564.00", 0);
  const auto out = gate.inspect(q, q.ts);
  EXPECT_TRUE(has_flag(out.quality, QualityFlag::zero_volume));
  EXPECT_EQ(out.last.v.to_string(2), "1564.00");
}

TEST(BarAggregator, SupportsFiveMinuteTimeframe) {
  BarAggregator agg(Timeframe::m5);
  EXPECT_TRUE(agg.on_quote(mk("20261231093010", "10.00", 100)).empty());
  EXPECT_TRUE(agg.on_quote(mk("20261231093200", "11.00", 160)).empty());
  EXPECT_TRUE(agg.on_quote(mk("20261231093450", "9.50", 200)).empty());
  const auto closed = agg.on_quote(mk("20261231093501", "10.50", 240));
  ASSERT_EQ(closed.size(), 1u);
  EXPECT_EQ(closed[0].ts, parse_cst_timestamp("20261231093000").value());
  EXPECT_EQ(closed[0].open.v.to_string(2), "10.00");
  EXPECT_EQ(closed[0].high.v.to_string(2), "11.00");
  EXPECT_EQ(closed[0].low.v.to_string(2), "9.50");
  EXPECT_EQ(closed[0].close.v.to_string(2), "9.50");
  EXPECT_EQ(closed[0].volume_lots, 100);
}

TEST(InstrumentRegistry, LoadsMetadataAndFailsExplicitlyWhenMissing) {
  const auto path = write_temp(
      "instruments_test.csv",
      "code,exchange,name,product,multiplier,tick_size,lot_size,list_date,delist_date,sessions\n"
      "sh600519,SH,贵州茅台,stock,1,0.01,100,20010827,0,09:30-11:30;13:00-15:00\n"
      "sh510300,SH,沪深300ETF,etf,1,0.001,100,20120528,0,21:00-02:30;09:30-11:30;13:00-15:00\n");
  auto reg = InstrumentRegistry::load_csv(path.string());
  ASSERT_TRUE(reg.has_value()) << reg.error().message;
  EXPECT_EQ(reg->size(), 2u);

  auto found = reg->require("sh600519");
  ASSERT_TRUE(found.has_value()) << found.error().message;
  EXPECT_EQ(found->name, "贵州茅台");
  EXPECT_EQ(found->tick_size.v.to_string(3), "0.010");
  ASSERT_EQ(found->sessions.size(), 2u);
  EXPECT_FALSE(found->sessions[0].crosses_midnight());

  auto missing = reg->require("sz000002");
  EXPECT_FALSE(missing.has_value());
  EXPECT_NE(missing.error().message.find("sz000002"), std::string::npos);
}

TEST(TradingCalendar, HolidaysSessionsAndNightSessionBelongToNextTradingDay) {
  auto reg = InstrumentRegistry::load_csv(
      write_temp("instruments_night.csv",
                 "code,exchange,name,product,multiplier,tick_size,lot_size,sessions\n"
                 "sh510300,SH,沪深300ETF,etf,1,0.001,100,21:00-02:30;09:30-11:30;13:00-15:00\n")
          .string());
  ASSERT_TRUE(reg.has_value());
  const auto inst = reg->require("sh510300").value();

  auto cal = TradingCalendar::load_csv(
      write_temp("holidays_test.csv", "date\n20270101\n").string());
  ASSERT_TRUE(cal.has_value()) << cal.error().message;

  EXPECT_TRUE(cal->is_trading_day(20261231));   // 周四
  EXPECT_FALSE(cal->is_trading_day(20270101));  // 节假日
  EXPECT_FALSE(cal->is_trading_day(20270102));  // 周六
  EXPECT_TRUE(cal->is_trading_day(20270104));   // 周一

  const auto day_open = parse_cst_timestamp("20261231100000").value();
  EXPECT_TRUE(cal->is_open(day_open, inst));
  EXPECT_EQ(cal->trading_day_of(day_open, inst), "20261231");
  const auto lunch = parse_cst_timestamp("20261231120000").value();
  EXPECT_FALSE(cal->is_open(lunch, inst));
  const auto weekend = parse_cst_timestamp("20270102100000").value();
  EXPECT_FALSE(cal->is_open(weekend, inst));

  // 周四夜盘归属下一交易日（元旦休市 + 周末 → 周一 20270104）。
  const auto night = parse_cst_timestamp("20261231220000").value();
  EXPECT_TRUE(cal->is_open(night, inst));
  EXPECT_EQ(cal->trading_day_of(night, inst), "20270104");
  // 夜盘跨午夜尾段仍属同一交易日。
  const auto night_tail = parse_cst_timestamp("20270101010000").value();
  EXPECT_TRUE(cal->is_open(night_tail, inst));
  EXPECT_EQ(cal->trading_day_of(night_tail, inst), "20270104");
}

TEST(Symbols, NormalizesCommonForms) {
  EXPECT_EQ(normalize_symbol("600519"), "sh600519");
  EXPECT_EQ(normalize_symbol("600519.SH"), "sh600519");
  EXPECT_EQ(normalize_symbol("SH600519"), "sh600519");
  EXPECT_EQ(normalize_symbol("000001"), "sz000001");
  EXPECT_EQ(normalize_symbol("000001.SZ"), "sz000001");
  EXPECT_EQ(normalize_symbol("830001"), "bj830001");
  EXPECT_EQ(normalize_symbol("920000"), "bj920000");
  EXPECT_EQ(normalize_symbol("920000.BJ"), "bj920000");
  EXPECT_EQ(normalize_symbol("bad"), "");
}

TEST(InstrumentRegistry, BundledCatalogCarriesIndustryAndMarketCap) {
  auto reg = market::InstrumentRegistry::load_csv("config/instruments.csv");
  ASSERT_TRUE(reg.has_value()) << reg.error().message;
  EXPECT_GE(reg->size(), 5000u);  // 全市场 A 股 + 指数

  // 抽查各板块与北交所都有覆盖。
  EXPECT_NE(reg->find("sh688981"), nullptr);  // 科创板 中芯国际
  EXPECT_NE(reg->find("sz300750"), nullptr);  // 创业板 宁德时代
  EXPECT_NE(reg->find("bj920000"), nullptr);  // 北交所

  const auto* moutai = reg->find("sh600519");
  ASSERT_NE(moutai, nullptr);
  EXPECT_EQ(moutai->industry, "食品饮料");
  EXPECT_GT(moutai->market_cap_yi, 10000.0);

  const auto* pab = reg->find("sz000001");
  ASSERT_NE(pab, nullptr);
  EXPECT_EQ(pab->industry, "银行");

  const auto* index = reg->find("sh000001");
  ASSERT_NE(index, nullptr);
  EXPECT_EQ(index->product, "index");
  EXPECT_EQ(index->market_cap_yi, 0.0);
}
