#include <gtest/gtest.h>

#include <duckdb.hpp>

#include <qft/core/result.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/dataset.hpp>
#include <qft/storage/replay_feed.hpp>
#include <qft/storage/reference_data.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using qft::storage::BarRow;
using qft::storage::TimestampNs;

struct TempDir {
  std::filesystem::path path;

  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           ("qft-storage-" + std::to_string(stamp));
    std::filesystem::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

constexpr std::int64_t kNsPerMinute = 60'000'000'000LL;

void write_csv(const std::filesystem::path& path, const std::vector<std::string>& rows) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  ASSERT_TRUE(out) << "无法写 " << path.string();
  out << "ts,close_ts,symbol,open,high,low,close,volume\n";
  for (const auto& row : rows) out << row << '\n';
}

std::string bar_csv_row(TimestampNs ts, std::string_view symbol = "rb2601",
                        std::int64_t high = 350'050'000'000LL,
                        std::int64_t low = 349'950'000'000LL) {
  return std::to_string(ts) + ',' + std::to_string(ts + kNsPerMinute) + ',' +
         std::string{symbol} + ",350000000000," + std::to_string(high) + ',' +
         std::to_string(low) + ",350020000000,123";
}

}  // namespace

TEST(Storage, ParsesTimestampFormats) {
  const auto epoch_ms = qft::storage::parse_timestamp_ns("1767225600000");
  ASSERT_TRUE(epoch_ms);
  EXPECT_EQ(*epoch_ms, 1'767'225'600'000'000'000LL);

  const auto utc = qft::storage::parse_timestamp_ns("2026-01-01T00:00:00Z");
  ASSERT_TRUE(utc);
  EXPECT_EQ(*utc, *epoch_ms);

  const auto shanghai = qft::storage::parse_timestamp_ns("2026-01-01 08:00:00.500+08:00");
  ASSERT_TRUE(shanghai) << (shanghai ? "" : shanghai.error().message);
  EXPECT_EQ(*shanghai, *epoch_ms + 500'000'000LL);

  EXPECT_FALSE(qft::storage::parse_timestamp_ns("not-a-time"));
}

TEST(Storage, ImportVerifyReplayOneMonthOf1mBars) {
  TempDir temp;
  const auto csv = temp.path / "bars.csv";
  const auto start_result = qft::storage::parse_timestamp_ns("2026-01-01T00:00:00Z");
  ASSERT_TRUE(start_result);
  const auto start = *start_result;
  constexpr int kDays = 30;
  constexpr int kMinutesPerDay = 1440;
  constexpr std::int64_t kRows = kDays * kMinutesPerDay;

  std::vector<std::string> rows;
  rows.reserve(static_cast<std::size_t>(kRows));
  for (std::int64_t i = 0; i < kRows; ++i) {
    rows.push_back(bar_csv_row(start + i * kNsPerMinute));
  }
  write_csv(csv, rows);

  const auto lake = temp.path / "lake";
  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = lake;
  import.timeframe = "1m";
  import.exchange = "SHFE";
  const auto imported = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  EXPECT_EQ(imported->rows, kRows);
  EXPECT_EQ(imported->duplicates, 0);
  ASSERT_FALSE(imported->written.empty());

  const auto files = qft::storage::list_bar_files(lake, "1m", "SHFE");
  ASSERT_EQ(files.size(), 1U);
  const auto layout = files.front().generic_string();
  EXPECT_NE(layout.find("bars/tf=1m/exchange=SHFE/year=2026/"), std::string::npos) << layout;
  EXPECT_NE(layout.find("part-000001.parquet"), std::string::npos) << layout;

  qft::storage::VerifyOptions verify;
  verify.data_root = lake;
  verify.timeframe = "1m";
  verify.exchange = "SHFE";
  verify.symbol = "rb2601";
  verify.expect_rows = kRows;
  verify.from_ns = start;
  verify.to_ns = start + (kRows - 1) * kNsPerMinute;
  const auto report = qft::storage::verify_bars(verify);
  ASSERT_TRUE(report) << (report ? "" : report.error().message);
  EXPECT_EQ(report->rows, kRows);
  EXPECT_EQ(report->min_ts, start);
  EXPECT_EQ(report->max_ts, start + (kRows - 1) * kNsPerMinute);
  EXPECT_EQ(report->high_low_violations, 0);
  EXPECT_EQ(report->null_violations, 0);

  qft::storage::ReplayOptions replay;
  replay.data_root = lake;
  replay.timeframe = "1m";
  replay.exchange = "SHFE";
  replay.symbol = "rb2601";
  qft::storage::ReplayFeed feed;
  const auto opened = feed.open(replay);
  ASSERT_TRUE(opened) << (opened ? "" : opened.error().message);
  ASSERT_EQ(feed.size(), static_cast<std::size_t>(kRows));

  BarRow bar;
  ASSERT_TRUE(feed.next(bar));
  EXPECT_EQ(bar.ts, start);
  EXPECT_EQ(bar.symbol, "rb2601");
  EXPECT_GE(bar.high, bar.low);
  for (std::int64_t i = 1; i < kRows; ++i) {
    ASSERT_TRUE(feed.next(bar));
    EXPECT_EQ(bar.ts, start + i * kNsPerMinute);
  }
  const auto exhausted = feed.next(bar);
  ASSERT_TRUE(exhausted);  // Result 本身有效：它承载的 bool 才是“还有没有数据”。
  EXPECT_FALSE(*exhausted);
  EXPECT_EQ(feed.emitted(), static_cast<std::size_t>(kRows));
}

TEST(Storage, ImportRejectsHighBelowLow) {
  TempDir temp;
  const auto csv = temp.path / "bad.csv";
  write_csv(csv, {bar_csv_row(1'767'225'600'000'000'000LL, "rb2601", 100, 200)});

  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  const auto result = qft::storage::import_bars_csv(import);
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error().code, qft::core::Status::numeric_parse_error);
  EXPECT_NE(result.error().message.find("high < low"), std::string::npos);
}

TEST(Storage, ImportDeduplicatesAndVerifiesRowCount) {
  TempDir temp;
  const auto csv = temp.path / "dup.csv";
  const auto ts = 1'767'225'600'000'000'000LL;
  write_csv(csv, {bar_csv_row(ts), bar_csv_row(ts)});

  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  const auto imported = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  EXPECT_EQ(imported->rows, 1);
  EXPECT_EQ(imported->duplicates, 1);

  qft::storage::VerifyOptions verify;
  verify.data_root = import.data_root;
  verify.expect_rows = 2;
  const auto bad = qft::storage::verify_bars(verify);
  ASSERT_TRUE(bad);  // 查询成功；验收失败体现在 ok() 上
  EXPECT_FALSE(bad->ok(2));
  verify.expect_rows = 1;
  const auto good = qft::storage::verify_bars(verify);
  ASSERT_TRUE(good);
  EXPECT_TRUE(good->ok(1));
}

TEST(Storage, ReimportSameFileIsIdempotent) {
  TempDir temp;
  const auto csv = temp.path / "bars.csv";
  const auto ts = 1'767'225'600'000'000'000LL;
  write_csv(csv, {bar_csv_row(ts), bar_csv_row(ts + kNsPerMinute)});

  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  import.timeframe = "1m";
  import.exchange = "SHFE";

  const auto first = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(first) << (first ? "" : first.error().message);
  EXPECT_EQ(first->rows, 2);
  EXPECT_EQ(first->duplicates, 0);

  // 同一文件再导入一次：应识别全部 2 行为已有数据，不新增行数。
  const auto second = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(second) << (second ? "" : second.error().message);
  EXPECT_EQ(second->duplicates, 2);
  EXPECT_TRUE(second->written.empty());

  qft::storage::VerifyOptions verify;
  verify.data_root = import.data_root;
  verify.timeframe = "1m";
  verify.exchange = "SHFE";
  verify.expect_rows = 2;
  const auto report = qft::storage::verify_bars(verify);
  ASSERT_TRUE(report) << (report ? "" : report.error().message);
  EXPECT_EQ(report->rows, 2);
  EXPECT_EQ(report->duplicate_violations, 0);
}

TEST(Storage, ImportRejectsDecimalPriceWithSampleHint) {
  TempDir temp;
  const auto csv = temp.path / "decimal.csv";
  {
    std::ofstream out(csv, std::ios::binary | std::ios::trunc);
    out << "ts,close_ts,symbol,open,high,low,close,volume\n"
        << "1767225600000,1767225660000,rb2601,3500.5,3501,3500,3500.6,123\n";
  }
  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  const auto result = qft::storage::import_bars_csv(import);
  ASSERT_FALSE(result);
  EXPECT_NE(result.error().message.find("350050000000"), std::string::npos);
}

TEST(Storage, ReferenceTablesLoadAndQuery) {
  TempDir temp;
  const auto instruments_csv = temp.path / "instruments.csv";
  {
    std::ofstream out(instruments_csv, std::ios::binary | std::ios::trunc);
    out << "symbol,exchange,name,product,multiplier,tick_size,valid_from,valid_to\n"
        << "rb2601,SHFE,螺纹钢2601,rb,10,50000000,2025-01-01,2026-12-31\n";
  }
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::instruments,
                                                instruments_csv, temp.path));

  const auto instruments = qft::storage::load_instruments(temp.path);
  ASSERT_TRUE(instruments) << (instruments ? "" : instruments.error().message);
  ASSERT_EQ(instruments->size(), 1U);
  EXPECT_EQ(instruments->front().symbol, "rb2601");
  EXPECT_EQ(instruments->front().multiplier, 10);
  EXPECT_EQ(instruments->front().tick_size, 50'000'000);

  const auto calendar_csv = temp.path / "calendar.csv";
  {
    std::ofstream out(calendar_csv, std::ios::binary | std::ios::trunc);
    out << "exchange,trade_date,is_trading_day,sessions_json,note\n"
        << "SHFE,2026-01-05,true,\"[[\"\"09:00\"\",\"\"11:30\"\"]]\",\n"
        << "SHFE,2026-01-06,false,,周末\n"
        << "DCE,2026-01-05,true,,大连\n";
  }
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::calendars,
                                                calendar_csv, temp.path));
  const auto shfe = qft::storage::load_calendar(temp.path, "SHFE");
  ASSERT_TRUE(shfe);
  EXPECT_EQ(shfe->size(), 2U);
  const auto trading = qft::storage::is_trading_day(temp.path, "SHFE", "2026-01-05");
  ASSERT_TRUE(trading);
  EXPECT_TRUE(*trading);
  const auto closed = qft::storage::is_trading_day(temp.path, "SHFE", "2026-01-06");
  ASSERT_TRUE(closed);
  EXPECT_FALSE(*closed);
  const auto trading_status =
      qft::storage::calendar_day_status(temp.path, "SHFE", "2026-01-05");
  ASSERT_TRUE(trading_status);
  EXPECT_EQ(*trading_status, qft::storage::CalendarDayStatus::trading);
  const auto closed_status = qft::storage::calendar_day_status(temp.path, "SHFE", "2026-01-06");
  ASSERT_TRUE(closed_status);
  EXPECT_EQ(*closed_status, qft::storage::CalendarDayStatus::non_trading);
  const auto missing = qft::storage::calendar_day_status(temp.path, "SHFE", "2026-01-07");
  ASSERT_TRUE(missing);
  EXPECT_EQ(*missing, qft::storage::CalendarDayStatus::not_covered);

  const auto actions_csv = temp.path / "actions.csv";
  {
    std::ofstream out(actions_csv, std::ios::binary | std::ios::trunc);
    out << "symbol,ex_date,kind,value,ratio,note\n"
        << "rb2601,2026-02-01,split,0,2,拆股\n"
        << "rb2601,2026-03-01,dividend,100000000,0,分红\n";
  }
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::actions,
                                                actions_csv, temp.path));
  const auto before = qft::storage::adjustment_info(temp.path, "rb2601", "2026-01-31");
  ASSERT_TRUE(before);
  EXPECT_DOUBLE_EQ(before->split_factor, 1.0);
  EXPECT_EQ(before->cash_dividend, 0);
  const auto after = qft::storage::adjustment_info(temp.path, "rb2601", "2026-03-01");
  ASSERT_TRUE(after);
  EXPECT_DOUBLE_EQ(after->split_factor, 2.0);
  EXPECT_EQ(after->cash_dividend, 100'000'000);

  const auto bad_actions = temp.path / "bad-actions.csv";
  {
    std::ofstream out(bad_actions, std::ios::binary | std::ios::trunc);
    out << "symbol,ex_date,kind,value,ratio\n"
        << "rb2601,2026-02-01,unknown,0,2\n";
  }
  EXPECT_FALSE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::actions,
                                                  bad_actions, temp.path));
}

TEST(Storage, EmptyReferenceCsvDoesNotOverwriteSnapshot) {
  TempDir temp;
  const auto calendar_csv = temp.path / "calendar.csv";
  {
    std::ofstream out(calendar_csv, std::ios::binary | std::ios::trunc);
    out << "exchange,trade_date,is_trading_day,sessions_json,note\n"
        << "SHFE,2026-01-05,true,,正常交易日\n";
  }
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::calendars,
                                                 calendar_csv, temp.path));

  const auto empty_csv = temp.path / "empty-calendar.csv";
  {
    std::ofstream out(empty_csv, std::ios::binary | std::ios::trunc);
    out << "exchange,trade_date,is_trading_day,sessions_json,note\n";
  }
  EXPECT_FALSE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::calendars,
                                                  empty_csv, temp.path));
  const auto still_trading = qft::storage::calendar_day_status(temp.path, "SHFE", "2026-01-05");
  ASSERT_TRUE(still_trading);
  EXPECT_EQ(*still_trading, qft::storage::CalendarDayStatus::trading);

  // 显式 force 才允许用空表覆盖（运维明确要清空时仍可做到）。
  ASSERT_TRUE(qft::storage::import_reference_csv(qft::storage::ReferenceKind::calendars,
                                                 empty_csv, temp.path, true));
  const auto cleared = qft::storage::load_calendar(temp.path, "SHFE");
  ASSERT_TRUE(cleared);
  EXPECT_TRUE(cleared->empty());
}

TEST(Storage, ParquetImportDeduplicatesRowsWithinSourceFile) {
  TempDir temp;
  const auto source = temp.path / "duplicated.parquet";
  constexpr std::int64_t ts = 1'767'225'600'000'000'000LL;
  constexpr std::int64_t close_ts = ts + kNsPerMinute;
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  const std::string copy_sql =
      "COPY (SELECT * FROM (VALUES "
      "(" + std::to_string(ts) + "::BIGINT," + std::to_string(close_ts) +
      "::BIGINT,'rb2601',350000000000::BIGINT,350050000000::BIGINT,349950000000::BIGINT,"
      "350020000000::BIGINT,123::BIGINT),(" + std::to_string(ts) + "::BIGINT," +
      std::to_string(close_ts) +
      "::BIGINT,'rb2601',350000000000::BIGINT,350050000000::BIGINT,349950000000::BIGINT,"
      "350020000000::BIGINT,123::BIGINT)) AS t(ts,close_ts,symbol,open,high,low,close,volume)) TO '" +
      source.generic_string() + "' (FORMAT PARQUET)";
  auto created = connection.Query(copy_sql);
  ASSERT_TRUE(created && !created->HasError()) << (created ? created->GetError() : "no result");

  qft::storage::ParquetImportOptions options;
  options.parquet_file = source;
  options.data_root = temp.path;
  auto imported = qft::storage::import_bars_parquet(options);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  EXPECT_EQ(imported->rows, 1);
  EXPECT_EQ(imported->duplicates, 1);

  const auto verified = qft::storage::verify_bars({temp.path, "1m", "SHFE"});
  ASSERT_TRUE(verified) << (verified ? "" : verified.error().message);
  EXPECT_EQ(verified->rows, 1);
  EXPECT_EQ(verified->duplicate_violations, 0);
  EXPECT_TRUE(verified->ok());
}

TEST(Storage, ExportThenImportParquetIsIdempotent) {
  TempDir temp;
  const auto csv = temp.path / "bars.csv";
  std::vector<std::string> rows;
  for (int i = 0; i < 60; ++i) {
    rows.push_back(bar_csv_row(1'767'225'600'000'000'000LL + i * kNsPerMinute));
  }
  write_csv(csv, rows);

  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  import.timeframe = "1m";
  import.exchange = "SHFE";
  ASSERT_TRUE(qft::storage::import_bars_csv(import));

  const auto out = temp.path / "export.parquet";
  qft::storage::ExportOptions export_options;
  export_options.data_root = import.data_root;
  export_options.out_file = out;
  export_options.timeframe = "1m";
  export_options.exchange = "SHFE";
  ASSERT_TRUE(qft::storage::export_bars(export_options));

  // 导出文件回灌到全新数据湖：只带 schema 列，不带 tf/exchange/year 分区列。
  qft::storage::ParquetImportOptions parquet;
  parquet.parquet_file = out;
  parquet.data_root = temp.path / "lake-copy";
  parquet.timeframe = "1m";
  parquet.exchange = "SHFE";
  const auto imported = qft::storage::import_bars_parquet(parquet);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  EXPECT_EQ(imported->rows, 60);
  EXPECT_EQ(imported->duplicates, 0);

  qft::storage::VerifyOptions verify;
  verify.data_root = parquet.data_root;
  verify.timeframe = "1m";
  verify.exchange = "SHFE";
  verify.expect_rows = 60;
  const auto report = qft::storage::verify_bars(verify);
  ASSERT_TRUE(report) << (report ? "" : report.error().message);
  EXPECT_TRUE(report->ok(60));
  EXPECT_EQ(report->duplicate_violations, 0);

  // 同一 Parquet 再导入一次：跨文件 anti-join 应整批跳过。
  const auto again = qft::storage::import_bars_parquet(parquet);
  ASSERT_TRUE(again) << (again ? "" : again.error().message);
  EXPECT_EQ(again->rows, 0);
  EXPECT_EQ(again->duplicates, 60);
}

TEST(Storage, VerifyDetectsOhlcDuplicateAndGap) {
  TempDir temp;
  const auto csv = temp.path / "quality.csv";
  const auto ts = qft::storage::parse_timestamp_ns("2026-01-01T00:00:00Z");
  ASSERT_TRUE(ts);
  {
    // 第一行正常；第二行 open 越出 [low,high]；第三行与第一行重复 (symbol,ts)。
    std::ofstream out(csv, std::ios::binary | std::ios::trunc);
    out << "ts,close_ts,symbol,open,high,low,close,volume\n"
        << *ts << ',' << (*ts + kNsPerMinute) << ",rb2601,350000000000,350100000000,"
        << "349900000000,350050000000,1\n"
        << (*ts + kNsPerMinute) << ',' << (*ts + 2 * kNsPerMinute)
        << ",rb2601,400000000000,350100000000,349900000000,350050000000,1\n"
        << *ts << ',' << (*ts + kNsPerMinute) << ",rb2601,350000000000,350100000000,"
        << "349900000000,350050000000,1\n";
  }
  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  import.timeframe = "1m";
  import.exchange = "SHFE";
  const auto imported = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  // 文件内去重会吃掉第 3 行的重复，因此导入本身通过；校验应报 open 越界与缺口。
  qft::storage::VerifyOptions verify;
  verify.data_root = import.data_root;
  verify.timeframe = "1m";
  verify.exchange = "SHFE";
  const auto report = qft::storage::verify_bars(verify);
  ASSERT_TRUE(report) << (report ? "" : report.error().message);
  EXPECT_EQ(report->ohlc_violations, 1);
  // 两行相邻 ts 间隔恰好等于周期，不算缺口。
  EXPECT_EQ(report->gap_violations, 0);

  // 直接构造缺口：只留 ts 与 ts+3min 两行。
  const auto gap_csv = temp.path / "gap.csv";
  {
    std::ofstream out(gap_csv, std::ios::binary | std::ios::trunc);
    out << "ts,close_ts,symbol,open,high,low,close,volume\n"
        << *ts << ',' << (*ts + kNsPerMinute) << ",rb2601,350000000000,350100000000,"
        << "349900000000,350050000000,1\n"
        << (*ts + 3 * kNsPerMinute) << ',' << (*ts + 4 * kNsPerMinute)
        << ",rb2601,350000000000,350100000000,349900000000,350050000000,1\n";
  }
  qft::storage::ImportOptions gap_import;
  gap_import.csv_file = gap_csv;
  gap_import.data_root = temp.path / "lake-gap";
  gap_import.timeframe = "1m";
  gap_import.exchange = "SHFE";
  ASSERT_TRUE(qft::storage::import_bars_csv(gap_import));
  qft::storage::VerifyOptions gap_verify;
  gap_verify.data_root = gap_import.data_root;
  gap_verify.timeframe = "1m";
  gap_verify.exchange = "SHFE";
  const auto gap_report = qft::storage::verify_bars(gap_verify);
  ASSERT_TRUE(gap_report) << (gap_report ? "" : gap_report.error().message);
  EXPECT_EQ(gap_report->gap_violations, 1);
}

TEST(Storage, LunchBreakAndNightSessionAreNotQualityFailures) {
  TempDir temp;
  const auto start_result = qft::storage::parse_timestamp_ns("2026-01-05T00:00:00Z");
  ASSERT_TRUE(start_result);
  const auto day = *start_result;

  // 真实期货一天的三个交易时段（UTC）：上午 09:00、下午 13:30、夜盘 21:00，
  // 次日再回到 09:00。时段之间物理时间不连续，但数据本身是完整的。
  std::vector<std::string> rows;
  const auto add_session = [&](TimestampNs first) {
    for (int i = 0; i < 5; ++i) rows.push_back(bar_csv_row(first + i * kNsPerMinute));
  };
  add_session(day + (1 * 60 + 0) * kNsPerMinute);     // 09:00
  add_session(day + (5 * 60 + 30) * kNsPerMinute);    // 13:30
  add_session(day + (13 * 60 + 0) * kNsPerMinute);    // 21:00
  add_session(day + (24 * 60 + 60) * kNsPerMinute);   // 次日 09:00
  write_csv(temp.path / "sessions.csv", rows);

  qft::storage::ImportOptions import;
  import.csv_file = temp.path / "sessions.csv";
  import.data_root = temp.path / "lake";
  import.timeframe = "1m";
  import.exchange = "SHFE";
  const auto imported = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);
  EXPECT_EQ(imported->rows, 20);

  qft::storage::VerifyOptions verify;
  verify.data_root = import.data_root;
  verify.timeframe = "1m";
  verify.exchange = "SHFE";
  verify.expect_rows = 20;
  const auto report = qft::storage::verify_bars(verify);
  ASSERT_TRUE(report) << (report ? "" : report.error().message);
  EXPECT_EQ(report->rows, 20);
  // 三个时段边界 + 隔夜，共 3 个物理间隔；只报告，不判失败。
  EXPECT_EQ(report->gap_violations, 3);
  EXPECT_TRUE(report->ok(20));
}

TEST(Storage, SnapshotIsContentAddressedAndExportWorks) {
  TempDir temp;
  const auto csv = temp.path / "bars.csv";
  const auto start_result = qft::storage::parse_timestamp_ns("2026-01-01T00:00:00Z");
  ASSERT_TRUE(start_result);
  constexpr std::int64_t kRows = 120;
  std::vector<std::string> rows;
  for (std::int64_t i = 0; i < kRows; ++i) {
    rows.push_back(bar_csv_row(*start_result + i * kNsPerMinute));
  }
  write_csv(csv, rows);

  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = temp.path / "lake";
  import.timeframe = "1m";
  import.exchange = "SHFE";
  ASSERT_TRUE(qft::storage::import_bars_csv(import));

  qft::storage::SnapshotOptions snapshot_options;
  snapshot_options.data_root = import.data_root;
  snapshot_options.timeframe = "1m";
  snapshot_options.exchange = "SHFE";
  const auto first = qft::storage::make_snapshot(snapshot_options);
  ASSERT_TRUE(first) << (first ? "" : first.error().message);
  EXPECT_EQ(first->rows, kRows);
  EXPECT_EQ(first->id.size(), 12U);
  ASSERT_FALSE(first->files.empty());
  EXPECT_EQ(first->files.front().sha256.size(), 64U);

  // 同数据、不同时刻再算一次：内容寻址 id 必须不变。
  const auto second = qft::storage::make_snapshot(snapshot_options);
  ASSERT_TRUE(second);
  EXPECT_EQ(second->id, first->id);
  EXPECT_EQ(second->to_json(), first->to_json());

  // 导出：全量与按 symbol 过滤。
  const auto out_all = temp.path / "export-all.parquet";
  qft::storage::ExportOptions export_options;
  export_options.data_root = import.data_root;
  export_options.out_file = out_all;
  export_options.timeframe = "1m";
  export_options.exchange = "SHFE";
  const auto exported = qft::storage::export_bars(export_options);
  ASSERT_TRUE(exported) << (exported ? "" : exported.error().message);
  EXPECT_EQ(*exported, kRows);
  EXPECT_TRUE(std::filesystem::exists(out_all));

  const auto out_symbol = temp.path / "export-symbol.parquet";
  export_options.out_file = out_symbol;
  export_options.symbol = "rb2601";
  const auto exported_symbol = qft::storage::export_bars(export_options);
  ASSERT_TRUE(exported_symbol);
  EXPECT_EQ(*exported_symbol, kRows);

  export_options.symbol = "not-there";
  const auto exported_none = qft::storage::export_bars(export_options);
  ASSERT_TRUE(exported_none);
  EXPECT_EQ(*exported_none, 0);
}

TEST(Storage, Aggregates1mInto5mAndPagesEarlierBars) {
  TempDir temp;
  const auto start_result = qft::storage::parse_timestamp_ns("2026-01-05T00:00:00Z");
  ASSERT_TRUE(start_result);
  const auto start = *start_result;

  std::vector<std::string> rows;
  for (int i = 0; i < 12; ++i) {
    const auto ts = start + i * kNsPerMinute;
    const std::int64_t high = 350'000'000'000LL + i * 100'000'000LL;
    const std::int64_t low = 349'000'000'000LL - i * 100'000'000LL;
    const std::int64_t close = 350'000'000'000LL + i * 100'000'000LL;
    rows.push_back(std::to_string(ts) + ',' + std::to_string(ts + kNsPerMinute) +
                   ",rb2601,350000000000," + std::to_string(high) + ',' +
                   std::to_string(low) + ',' + std::to_string(close) + ',' +
                   std::to_string(i + 1));
  }
  const auto csv = temp.path / "bars.csv";
  write_csv(csv, rows);
  const auto lake = temp.path / "lake";
  qft::storage::ImportOptions import;
  import.csv_file = csv;
  import.data_root = lake;
  import.timeframe = "1m";
  import.exchange = "SHFE";
  const auto imported = qft::storage::import_bars_csv(import);
  ASSERT_TRUE(imported) << (imported ? "" : imported.error().message);

  const auto timeframes = qft::storage::list_bar_timeframes(lake);
  ASSERT_EQ(timeframes.size(), 1U);
  EXPECT_EQ(timeframes.front(), "1m");

  qft::storage::AggregatedBarsOptions aggregate;
  aggregate.data_root = lake;
  aggregate.exchange = "SHFE";
  aggregate.symbol = "rb2601";
  aggregate.timeframe = "5m";
  aggregate.limit = 100;
  const auto grouped = qft::storage::load_aggregated_bars(aggregate);
  ASSERT_TRUE(grouped) << (grouped ? "" : grouped.error().message);
  ASSERT_EQ(grouped->size(), 3U);
  const auto& first = (*grouped)[0];
  EXPECT_EQ(first.ts, start);
  EXPECT_EQ(first.open, 350'000'000'000LL);
  EXPECT_EQ(first.close, 350'400'000'000LL);
  EXPECT_EQ(first.high, 350'400'000'000LL);
  EXPECT_EQ(first.low, 348'600'000'000LL);
  EXPECT_EQ(first.volume, 15);  // 1+2+3+4+5
  const auto& last = (*grouped)[2];
  EXPECT_EQ(last.ts, start + 10 * kNsPerMinute);
  EXPECT_EQ(last.volume, 23);  // 最后一个桶只有 11、12 两根

  // 首屏取最后 5 根，再以最左一根的 ts 为界向前翻页。
  qft::storage::RecentBarsOptions page;
  page.data_root = lake;
  page.exchange = "SHFE";
  page.symbol = "rb2601";
  page.limit = 5;
  const auto recent = qft::storage::load_recent_bars(page);
  ASSERT_TRUE(recent);
  ASSERT_EQ(recent->size(), 5U);
  EXPECT_EQ(recent->front().ts, start + 7 * kNsPerMinute);
  page.before_ns = recent->front().ts;
  const auto earlier = qft::storage::load_recent_bars(page);
  ASSERT_TRUE(earlier);
  ASSERT_EQ(earlier->size(), 5U);
  EXPECT_EQ(earlier->back().ts, start + 6 * kNsPerMinute);
}
