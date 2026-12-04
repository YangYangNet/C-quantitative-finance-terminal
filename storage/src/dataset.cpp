#include "qft/storage/dataset.hpp"

#include <duckdb.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qft::storage {
namespace {

using qft::core::Error;
using qft::core::Result;
using qft::core::Status;
using qft::core::make_error;

// ---------------------------------------------------------------------------
// 轻量 SHA-256（FIPS 180-4），无外部依赖。用于文件内容与规范化 JSON 的哈希。
// ---------------------------------------------------------------------------
class Sha256 {
 public:
  void update(std::string_view data) {
    for (const char c : data) {
      buffer_[buffer_len_++] = static_cast<std::uint8_t>(c);
      if (buffer_len_ == 64) {
        compress(buffer_.data());
        buffer_len_ = 0;
      }
      total_ += 8;
    }
  }

  Result<void> update_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      return Result<void>::fail(
          make_error(Status::data_dir_not_writable, "无法打开文件计算哈希：" + path.string()));
    }
    std::array<char, 8192> chunk{};
    while (in) {
      in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
      update(std::string_view{chunk.data(), static_cast<std::size_t>(in.gcount())});
    }
    if (in.bad()) {
      return Result<void>::fail(
          make_error(Status::internal_error, "读取文件计算哈希失败：" + path.string()));
    }
    return Result<void>::ok();
  }

  std::string hex() {
    pad();
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (const std::uint32_t word : state_) {
      out << std::setw(8) << word;
    }
    return out.str();
  }

 private:
  static std::uint32_t rotr(std::uint32_t x, unsigned n) {
    return (x >> n) | (x << (32 - n));
  }

  void compress(const std::uint8_t* block) {
    static constexpr std::array<std::uint32_t, 64> k = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U,
        0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
        0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U,
        0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
        0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
        0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
        0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU,
        0x5b9cca4fU, 0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
        0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (std::size_t i = 0; i < 64; ++i) {
      const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const std::uint32_t ch = (e & f) ^ (~e & g);
      const std::uint32_t t1 = h + s1 + ch + k[i] + w[i];
      const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + maj;
      h = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
    state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
  }

  void pad() {
    const std::uint64_t bit_len = total_;
    buffer_[buffer_len_++] = 0x80;
    if (buffer_len_ > 56) {
      while (buffer_len_ < 64) buffer_[buffer_len_++] = 0;
      compress(buffer_.data());
      buffer_len_ = 0;
    }
    while (buffer_len_ < 56) buffer_[buffer_len_++] = 0;
    for (int i = 0; i < 8; ++i) {
      buffer_[buffer_len_++] = static_cast<std::uint8_t>(bit_len >> (56 - 8 * i));
    }
    compress(buffer_.data());
    buffer_len_ = 0;
  }

  std::array<std::uint32_t, 8> state_ = {0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                         0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
  std::array<std::uint8_t, 64> buffer_{};
  std::size_t buffer_len_ = 0;
  std::uint64_t total_ = 0;
};

std::string json_string(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out.push_back(c);
    }
  }
  out.push_back('"');
  return out;
}

std::string sql_literal(std::string_view text) {
  std::string out = "'";
  for (const char c : text) {
    if (c == '\'') out.push_back('\'');
    out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

std::string sql_path(const std::filesystem::path& path) {
  return sql_literal(path.generic_string());
}

// 导出文件属于 bars schema 本身，不能带上 Hive 分区列（tf / exchange / year）。
// 否则把导出文件拷回数据湖会被当成新分区，replay 出现重复 bar。
constexpr std::string_view kBarColumns =
    "ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
    "open_interest, bar_index";

}  // namespace

std::string DataSnapshot::to_json() const {
  std::ostringstream out;
  out << "{\"rows\":" << rows << ",\"schema_version\":" << schema_version << ",\"files\":[";
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (i != 0) out << ',';
    out << "{\"path\":" << json_string(files[i].path) << ",\"rows\":" << files[i].rows
        << ",\"sha256\":" << json_string(files[i].sha256) << "}";
  }
  out << "]}";
  return out.str();
}

Result<DataSnapshot> make_snapshot(const SnapshotOptions& options) {
  const auto files = list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<DataSnapshot>::fail(
        make_error(Status::data_dir_not_writable, "没有找到可快照的 bars Parquet 文件"));
  }

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    DataSnapshot snapshot;

    for (const auto& file : files) {
      SnapshotFile entry;
      std::error_code ec;
      const auto relative = std::filesystem::relative(file, options.data_root, ec);
      if (ec) {
        return Result<DataSnapshot>::fail(
            make_error(Status::internal_error, "计算相对路径失败：" + ec.message()));
      }
      entry.path = relative.generic_string();

      const auto counted = connection.Query("SELECT count(*) FROM read_parquet(" +
                                            sql_path(file) + ")");
      if (!counted || counted->HasError()) {
        return Result<DataSnapshot>::fail(make_error(
            Status::internal_error,
            "统计行数失败：" + (counted ? counted->GetError() : std::string{"无结果"})));
      }
      entry.rows = counted->GetValue<std::int64_t>(0, 0);

      Sha256 hasher;
      if (const auto hashed = hasher.update_file(file); !hashed) {
        return Result<DataSnapshot>::fail(hashed.error());
      }
      entry.sha256 = hasher.hex();

      snapshot.rows += entry.rows;
      snapshot.files.push_back(std::move(entry));
    }

    // list_bar_files 已排序，文件顺序稳定；再显式按 path 排一次保证确定性。
    std::sort(snapshot.files.begin(), snapshot.files.end(),
              [](const SnapshotFile& a, const SnapshotFile& b) { return a.path < b.path; });

    Sha256 id_hasher;
    id_hasher.update(snapshot.to_json());
    const std::string full = id_hasher.hex();
    snapshot.id = full.substr(0, 12);
    return Result<DataSnapshot>::ok(std::move(snapshot));
  } catch (const std::exception& error) {
    return Result<DataSnapshot>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

Result<std::int64_t> export_bars(const ExportOptions& options) {
  if (options.out_file.empty()) {
    return Result<std::int64_t>::fail(make_error(Status::numeric_parse_error, "未指定导出文件"));
  }
  const auto files = list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<std::int64_t>::fail(
        make_error(Status::data_dir_not_writable, "没有找到可导出的 bars Parquet 文件"));
  }

  std::string paths = "[";
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (i != 0) paths += ',';
    paths += sql_path(files[i]);
  }
  paths += ']';

  std::string where = " WHERE 1=1";
  if (!options.symbol.empty()) where += " AND symbol = " + sql_literal(options.symbol);
  if (options.from_ns != 0) where += " AND ts >= " + std::to_string(options.from_ns);
  if (options.to_ns != 0) where += " AND ts <= " + std::to_string(options.to_ns);

  std::error_code ec;
  const auto parent = options.out_file.parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      return Result<std::int64_t>::fail(
          make_error(Status::data_dir_not_writable, "创建导出目录失败：" + ec.message()));
    }
  }

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    const std::string count_sql =
        "SELECT count(*) FROM read_parquet(" + paths + ", hive_partitioning=true)" + where;
    const auto counted = connection.Query(count_sql);
    if (!counted || counted->HasError()) {
      return Result<std::int64_t>::fail(make_error(
          Status::internal_error,
          "统计导出行数失败：" + (counted ? counted->GetError() : std::string{"无结果"})));
    }
    const std::int64_t rows = counted->GetValue<std::int64_t>(0, 0);

    const std::string copy_sql =
        "COPY (SELECT " + std::string{kBarColumns} + " FROM read_parquet(" + paths +
        ", hive_partitioning=true)" + where + " ORDER BY ts, symbol) TO " +
        sql_path(options.out_file) + " (FORMAT PARQUET, COMPRESSION ZSTD)";
    const auto copied = connection.Query(copy_sql);
    if (!copied || copied->HasError()) {
      return Result<std::int64_t>::fail(make_error(
          Status::internal_error,
          "导出 Parquet 失败：" + (copied ? copied->GetError() : std::string{"无结果"})));
    }
    return Result<std::int64_t>::ok(rows);
  } catch (const std::exception& error) {
    return Result<std::int64_t>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

}  // namespace qft::storage
