#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "qft/core/sha256.hpp"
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
