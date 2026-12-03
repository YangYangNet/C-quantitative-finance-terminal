#include <gtest/gtest.h>

#include <qft/core/result.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/replay_feed.hpp>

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
  EXPECT_FALSE(qft::storage::verify_bars(verify));
  verify.expect_rows = 1;
  EXPECT_TRUE(qft::storage::verify_bars(verify));
}
