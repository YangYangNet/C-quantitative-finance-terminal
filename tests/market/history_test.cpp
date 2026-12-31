#include <gtest/gtest.h>

#include <string>

#include "qft/market/history.hpp"
#include "qft/market/tencent_quote.hpp"

namespace {

using qft::core::Decimal;
using qft::market::Timeframe;


std::string mkline_payload() {
  // 结构与腾讯 ifzq.gtimg.cn mkline 真实返回一致：行内第 7 列是对象，解析须跳过。
  return R"({"code":0,"msg":"","data":{"sh600519":{"qt":{"sh600519":["1","贵州茅台"]},"m1":[)"
         R"(["202612311434","10.00","10.10","10.20","9.90","100.00",{},"0.09"],)"
         R"(["202612311435","10.10","10.20","10.30","10.05","112.50",{},"0.10"],)"
         R"(["202612311436","10.20","10.25","10.40","10.15","89.00",{},"0.08"]],"prec":"10.00"}}})";
}

std::string day_payload() {
  return R"({"code":0,"msg":"","data":{"sh600519":{"day":[)"
         R"(["2026-12-29","1500.000","1510.000","1520.000","1490.000","20000.000"],)"
         R"(["2026-12-30","1510.000","1505.000","1515.000","1500.000","19000.000"],)"
         R"(["2026-12-31","1505.000","1520.000","1530.000","1501.000","21000.000"])],"qt":{}}}})";
}

}  // namespace

TEST(History, MinuteBarsUsePeriodStartAndDropFormingBar) {
  const auto now = qft::market::parse_cst_timestamp("20261231143530").value();
  auto parsed = qft::market::parse_tencent_kline(mkline_payload(), "sh600519", Timeframe::m1, now);
  ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
  ASSERT_EQ(parsed->size(), 2u);

  // 行情源时间戳是周期结束时刻：14:34 结束的 1 分钟 Bar 起始于 14:33。
  EXPECT_EQ((*parsed)[0].ts, qft::market::parse_cst_timestamp("20261231143300").value());
  EXPECT_EQ((*parsed)[1].ts, qft::market::parse_cst_timestamp("20261231143400").value());
  EXPECT_EQ((*parsed)[1].symbol, "sh600519");

  // 列序为 时间, 开, 收, 高, 低, 量。
  const auto& b = (*parsed)[1];
  EXPECT_EQ(b.open.v, Decimal::parse("10.10").value());
  EXPECT_EQ(b.close.v, Decimal::parse("10.20").value());
  EXPECT_EQ(b.high.v, Decimal::parse("10.30").value());
  EXPECT_EQ(b.low.v, Decimal::parse("10.05").value());
  EXPECT_EQ(b.volume_lots, 112);  // 小数部分截断为整手

  // 14:36 行（结束于 14:36）在 14:35:30 时尚未封口，必须丢弃。
  for (const auto& bar : *parsed) {
    EXPECT_LE(bar.ts + qft::market::timeframe_ns(Timeframe::m1), now);
  }
}

TEST(History, DailyBarsAlignToBeijingDayStartAndDropToday) {
  const auto now = qft::market::parse_cst_timestamp("20261231103000").value();
  auto parsed = qft::market::parse_tencent_kline(day_payload(), "sh600519", Timeframe::d1, now);
  ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
  ASSERT_EQ(parsed->size(), 2u);
  EXPECT_EQ((*parsed)[0].ts, qft::market::parse_cst_timestamp("20261229000000").value());
  EXPECT_EQ((*parsed)[1].ts, qft::market::parse_cst_timestamp("20261230000000").value());
  EXPECT_EQ((*parsed)[1].close.v, Decimal::parse("1505.000").value());
}

TEST(History, DuplicateTimestampsKeepLastAndMissingArrayFails) {
  const std::string payload =
      R"({"code":0,"data":{"sh600519":{"m1":[)"
      R"(["202612311435","10.00","10.10","10.20","9.90","100.00"],)"
      R"(["202612311435","10.00","10.11","10.21","9.91","120.00"])]}}})";
  const auto now = qft::market::parse_cst_timestamp("20261231144000").value();
  auto parsed = qft::market::parse_tencent_kline(payload, "sh600519", Timeframe::m1, now);
  ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
  ASSERT_EQ(parsed->size(), 1u);
  EXPECT_EQ((*parsed)[0].close.v, Decimal::parse("10.11").value());
  EXPECT_EQ((*parsed)[0].volume_lots, 120);

  auto bad = qft::market::parse_tencent_kline(R"({"code":1,"data":[]})", "sh600519",
                                              Timeframe::m1, now);
  EXPECT_FALSE(bad.has_value());
}
