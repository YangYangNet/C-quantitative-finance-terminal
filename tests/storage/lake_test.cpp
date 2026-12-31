#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "qft/core/sha256.hpp"
#include "qft/market/instrument.hpp"
#include "qft/storage/import.hpp"
#include "qft/storage/lake.hpp"
#include "qft/market/tencent_quote.hpp"

using namespace qft;

namespace {

namespace fs = std::filesystem;

std::vector<market::Quote> real_sample() {
  std::ifstream in("tests/market/data/tencent_a_share_sample.txt", std::ios::binary);
  const std::string payload((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
  auto parsed = market::parse_tencent_quotes(payload);
  return parsed.value();
}

// 每次运行使用独立目录：Windows 上历史临时文件可能被占用而无法删除。
fs::path fresh_dir(const std::string& name) {
  static std::atomic<int> seq{0};
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return fs::current_path() / "build" / "unit_tmp" /
         (name + "_" + std::to_string(stamp) + "_" + std::to_string(++seq));
}

fs::path write_file_at(const fs::path& path, const std::string& content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
  return path;
}

}  // namespace

TEST(Sha256, KnownVectors) {
  EXPECT_EQ(core::sha256_hex(""),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(core::sha256_hex("abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(ParquetLake, WriteReadRoundTripKeepsEveryField) {
  const auto dir = fresh_dir("lake_roundtrip");
  storage::ParquetLake lake(dir.string());
  const auto quotes = real_sample();
  ASSERT_EQ(quotes.size(), 2u);

  const auto part = lake.write_quotes(quotes);
  ASSERT_TRUE(part.has_value()) << part.error().message;
  EXPECT_EQ(part->rows, 2u);
  EXPECT_EQ(part->sha256.size(), 64u);
  EXPECT_TRUE(fs::exists(dir / part->path));

  const auto read_back = lake.read_quotes();
  ASSERT_TRUE(read_back.has_value()) << read_back.error().message;
  ASSERT_EQ(read_back->size(), 2u);
  for (std::size_t i = 0; i < 2; ++i) {
    const auto& a = quotes[i];
    const auto& b = (*read_back)[i];
    EXPECT_EQ(a.ts, b.ts);
    EXPECT_EQ(a.symbol, b.symbol);
    EXPECT_EQ(a.last.v.raw(), b.last.v.raw());
    EXPECT_EQ(a.prev_close.v.raw(), b.prev_close.v.raw());
    EXPECT_EQ(a.open.v.raw(), b.open.v.raw());
    EXPECT_EQ(a.high.v.raw(), b.high.v.raw());
    EXPECT_EQ(a.low.v.raw(), b.low.v.raw());
    EXPECT_EQ(a.volume_lots, b.volume_lots);
    EXPECT_EQ(a.turnover.v.raw(), b.turnover.v.raw());
    EXPECT_EQ(a.quality, b.quality);
  }
}

TEST(ParquetLake, IdempotentAndFingerprintChangesWithNewContent) {
  const auto dir = fresh_dir("lake_fingerprint");
  storage::ParquetLake lake(dir.string());
  const auto quotes = real_sample();

  ASSERT_TRUE(lake.write_quotes(quotes).has_value());
  const auto snap1 = lake.snapshot();
  ASSERT_TRUE(snap1.has_value()) << snap1.error().message;
  EXPECT_EQ(snap1->files, 1u);
  EXPECT_EQ(snap1->rows, 2);

  // 同内容重复写入：不新增分片、指纹不变。
  ASSERT_TRUE(lake.write_quotes(quotes).has_value());
  const auto snap2 = lake.snapshot();
  ASSERT_TRUE(snap2.has_value());
  EXPECT_EQ(snap2->files, 1u);
  EXPECT_EQ(snap2->fingerprint, snap1->fingerprint);
  EXPECT_EQ(snap2->id, snap1->id);

  // 追加新内容：新增分片、指纹变化、行数累加。
  auto extra = quotes;
  extra[0].quality = 8;
  ASSERT_TRUE(lake.write_quotes(extra).has_value());
  const auto snap3 = lake.snapshot();
  ASSERT_TRUE(snap3.has_value());
  EXPECT_EQ(snap3->files, 2u);
  EXPECT_EQ(snap3->rows, 4);
  EXPECT_NE(snap3->fingerprint, snap2->fingerprint);
}

TEST(ParquetLake, RejectsEmptyWrite) {
  const auto dir = fresh_dir("lake_empty");
  storage::ParquetLake lake(dir.string());
  const auto res = lake.write_quotes({});
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error().code, core::Status::invalid_argument);
}

TEST(ParquetLake, IgnoresAndPrunesIncompleteTemporaryShards) {
  const auto dir = fresh_dir("lake_crash");
  storage::ParquetLake lake(dir.string());
  ASSERT_TRUE(lake.write_quotes(real_sample()).has_value());

  // 模拟写入中断留下的临时分片（未原子 rename）。
  fs::create_directories(dir / "quotes");
  const fs::path tmp = dir / "quotes" / "part.tmp.2.parquet";
  { std::ofstream out(tmp, std::ios::binary); out << "partial"; }

  const auto snap = lake.snapshot();
  ASSERT_TRUE(snap.has_value()) << snap.error().message;
  EXPECT_EQ(snap->files, 1u);
  const auto quotes = lake.read_quotes();
  ASSERT_TRUE(quotes.has_value());
  EXPECT_EQ(quotes->size(), 2u);

  EXPECT_EQ(lake.prune_incomplete(), 1u);
  EXPECT_FALSE(fs::exists(tmp));
  EXPECT_TRUE(lake.read_quotes().has_value());
}

TEST(ParquetLake, ImportCsvReportsBadLinesAndIsIdempotent) {
  const auto work = fresh_dir("lake_import");
  fs::create_directories(work);
  const fs::path csv = work / "history.csv";
  {
    std::ofstream out(csv, std::ios::binary);
    out << "date,time,symbol,open,high,low,close,volume,amount\n"
        << "2026-12-31,09:31:00,600519,100.00,101.00,99.50,100.50,1000,100500.00\n"
        << "2026-12-31,09:32:00,600519,100.50,102.00,100.00,101.50,1200,121800.00\n"
        << "2026-12-31,09:33:00,600519,101.50,102.00,100.00,abc,900,90000.00\n"
        << "2026-12-31,09:31:00,600519,100.00,101.00,99.50,100.50,1000,100500.00\n"
        << "2026-12-31,09:34:00,600519,101.50,101.80,101.00,101.60,0,0\n";
  }
  auto registry = market::InstrumentRegistry::load_csv("config/instruments.csv");
  ASSERT_TRUE(registry.has_value()) << registry.error().message;

  const auto lake_dir = work / "lake";
  storage::ParquetLake lake(lake_dir.string());
  storage::ImportOptions opt;
  opt.instruments = &(*registry);
  const auto report = storage::import_csv(csv.string(), lake, opt);
  ASSERT_TRUE(report.has_value()) << report.error().message;
  EXPECT_EQ(report->accepted, 3u);
  EXPECT_EQ(report->rejected, 2u);
  ASSERT_EQ(report->errors.size(), 2u);
  EXPECT_EQ(report->errors[0].line, 4u);
  EXPECT_EQ(report->errors[1].line, 5u);
  const auto zero_it = report->flag_counts.find("zero_volume");
  ASSERT_NE(zero_it, report->flag_counts.end());
  EXPECT_EQ(zero_it->second, 1);
  EXPECT_EQ(report->symbols.size(), 1u);
  EXPECT_FALSE(report->report_path.empty());
  EXPECT_TRUE(fs::exists(report->report_path));

  const auto snap1 = lake.snapshot();
  ASSERT_TRUE(snap1.has_value());
  EXPECT_EQ(snap1->rows, 3);

  // 重复导入同一文件：幂等，不新增分片、指纹不变。
  const auto again = storage::import_csv(csv.string(), lake, opt);
  ASSERT_TRUE(again.has_value()) << again.error().message;
  const auto snap2 = lake.snapshot();
  ASSERT_TRUE(snap2.has_value());
  EXPECT_EQ(snap2->files, snap1->files);
  EXPECT_EQ(snap2->rows, snap1->rows);
  EXPECT_EQ(snap2->fingerprint, snap1->fingerprint);

  // Parquet 回灌：从湖分片再导入另一个湖，内容一致。
  const auto shards = lake.shards();
  ASSERT_FALSE(shards.empty());
  storage::ParquetLake lake2((work / "lake2").string());
  storage::ImportOptions opt2;
  opt2.instruments = &(*registry);
  const auto pq = storage::import_parquet((lake_dir / shards[0]).string(), lake2, opt2);
  ASSERT_TRUE(pq.has_value()) << pq.error().message;
  EXPECT_EQ(pq->accepted, 3u);
  EXPECT_EQ(pq->rejected, 0u);
  const auto read2 = lake2.read_quotes();
  ASSERT_TRUE(read2.has_value());
  EXPECT_EQ(read2->size(), 3u);
  EXPECT_EQ((*read2)[0].symbol, "sh600519");
}

TEST(ParquetLake, ImportCsvUsesCustomMappingAndRejectsUnknownInstrument) {
  const auto work = fresh_dir("lake_mapping");
  fs::create_directories(work);
  const fs::path csv = work / "custom.csv";
  {
    std::ofstream out(csv, std::ios::binary);
    out << "ticker,wap,mtm\n"
        << "600519,100.00,2026-12-31 09:31:00\n";
  }
  storage::ParquetLake lake((work / "lake").string());
  storage::ImportOptions bad;
  bad.instruments = nullptr;
  bad.column_map = {{"symbol", "ticker"}, {"last", "wap"}, {"ts", "mtm"}};
  // 合约元数据表只登记 sh600519，这里不传 registry 应成功。
  const auto ok = storage::import_csv(csv.string(), lake, bad);
  ASSERT_TRUE(ok.has_value()) << ok.error().message;
  EXPECT_EQ(ok->accepted, 1u);

  // 传入合约表但代码不存在：明确失败。
  auto reg = market::InstrumentRegistry::load_csv(
      write_file_at(work / "inst.csv",
                    "code,exchange,name,product,multiplier,tick_size,lot_size,sessions\n"
                    "sh600000,SH,浦发银行,stock,1,0.01,100,09:30-11:30;13:00-15:00\n")
          .string());
  ASSERT_TRUE(reg.has_value());
  storage::ParquetLake lake2((work / "lake2").string());
  storage::ImportOptions strict;
  strict.instruments = &(*reg);
  strict.column_map = bad.column_map;
  const auto failed = storage::import_csv(csv.string(), lake2, strict);
  ASSERT_TRUE(failed.has_value());
  EXPECT_EQ(failed->accepted, 0u);
  EXPECT_EQ(failed->rejected, 1u);
  ASSERT_FALSE(failed->errors.empty());
  EXPECT_NE(failed->errors[0].message.find("合约元数据缺失"), std::string::npos);
}
