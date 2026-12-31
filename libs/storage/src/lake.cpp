#include "qft/storage/lake.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <duckdb.hpp>

#include "qft/core/sha256.hpp"

namespace qft::storage {

namespace {

namespace fs = std::filesystem;

std::string sql_quote(const std::string& text) {
  std::string out;
  out.reserve(text.size() + 2);
  out.push_back('\'');
  for (char c : text) {
    if (c == '\'') out.push_back('\'');
    out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

std::string generic_path(const fs::path& p) { return p.generic_string(); }

core::Result<std::string> read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return core::Result<std::string>::fail(core::make_error(
        core::Status::io_error, "无法读取文件: " + path.string(), __FILE__, __LINE__));
  }
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return core::Result<std::string>::ok(std::move(data));
}

core::Result<std::string> file_sha256(const fs::path& path) {
  auto data = read_file(path);
  if (!data.has_value()) return core::Result<std::string>::fail(data.error());
  return core::Result<std::string>::ok(core::sha256_hex(*data));
}

}  // namespace

ParquetLake::ParquetLake(std::string root) : root_(std::move(root)) {}

core::Result<Partition> ParquetLake::write_quotes(const std::vector<market::Quote>& quotes) {
  if (quotes.empty()) {
    return core::Result<Partition>::fail(core::make_error(
        core::Status::invalid_argument, "拒绝写入空分片", __FILE__, __LINE__));
  }

  const fs::path dir = fs::path(root_) / "quotes";
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    return core::Result<Partition>::fail(core::make_error(
        core::Status::io_error, "无法创建数据湖目录: " + ec.message(), __FILE__, __LINE__));
  }

  // 临时文件放同一目录，保证 rename 原子且不跨卷。
  const fs::path tmp = dir / ("part.tmp." + std::to_string(
                                            static_cast<unsigned long long>(quotes.size())) +
                              ".parquet");
  std::error_code remove_ec;
  fs::remove(tmp, remove_ec);

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection con(db);

    auto create = con.Query(
        "CREATE TABLE quotes ("
        "ts BIGINT, symbol VARCHAR, last BIGINT, prev_close BIGINT, open BIGINT, "
        "high BIGINT, low BIGINT, volume_lots BIGINT, turnover BIGINT, quality INTEGER)");
    if (create->HasError()) {
      return core::Result<Partition>::fail(core::make_error(
          core::Status::io_error, "DuckDB 建表失败: " + create->GetError(), __FILE__, __LINE__));
    }

    auto stmt = con.Prepare("INSERT INTO quotes VALUES (?,?,?,?,?,?,?,?,?,?)");
    if (!stmt || stmt->HasError()) {
      return core::Result<Partition>::fail(core::make_error(
          core::Status::io_error, "DuckDB 准备插入失败", __FILE__, __LINE__));
    }
    for (const auto& q : quotes) {
      auto res = stmt->Execute(q.ts, q.symbol, q.last.v.raw(), q.prev_close.v.raw(),
                               q.open.v.raw(), q.high.v.raw(), q.low.v.raw(),
                               q.volume_lots, q.turnover.v.raw(),
                               static_cast<int>(q.quality));
      if (res->HasError()) {
        return core::Result<Partition>::fail(core::make_error(
            core::Status::io_error, "DuckDB 写入失败: " + res->GetError(), __FILE__, __LINE__));
      }
    }

    const std::string copy_sql = "COPY (SELECT * FROM quotes ORDER BY ts, symbol) TO " +
                                 sql_quote(generic_path(tmp)) +
                                 " (FORMAT PARQUET)";
    auto copied = con.Query(copy_sql);
    if (copied->HasError()) {
      return core::Result<Partition>::fail(core::make_error(
          core::Status::io_error, "DuckDB 写 Parquet 失败: " + copied->GetError(), __FILE__,
          __LINE__));
    }
  } catch (const std::exception& e) {
    return core::Result<Partition>::fail(core::make_error(
        core::Status::io_error, std::string("Parquet 写入异常: ") + e.what(), __FILE__, __LINE__));
  }

  auto sha = file_sha256(tmp);
  if (!sha.has_value()) {
    std::error_code cleanup_ec;
    fs::remove(tmp, cleanup_ec);
    return core::Result<Partition>::fail(sha.error());
  }

  const fs::path final_path = dir / (sha->substr(0, 16) + ".parquet");
  if (fs::exists(final_path)) {
    // 内容寻址：同内容重复写入幂等，只清理临时文件。
    std::error_code cleanup_ec;
    fs::remove(tmp, cleanup_ec);
  } else {
    std::error_code rename_ec;
    fs::rename(tmp, final_path, rename_ec);
    if (rename_ec) {
      std::error_code cleanup_ec;
      fs::remove(tmp, cleanup_ec);
      return core::Result<Partition>::fail(core::make_error(
          core::Status::io_error, "原子重命名失败: " + rename_ec.message(), __FILE__, __LINE__));
    }
  }

  Partition part;
  part.path = "quotes/" + final_path.filename().generic_string();
  part.sha256 = *sha;
  part.rows = quotes.size();
  return core::Result<Partition>::ok(std::move(part));
}

std::vector<std::string> ParquetLake::list_parquets() const {
  std::vector<std::string> files;
  const fs::path root(root_);
  std::error_code ec;
  if (!fs::exists(root, ec)) return files;
  for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
    if (!entry.is_regular_file()) continue;
    if (entry.path().extension() != ".parquet") continue;
    const std::string name = entry.path().filename().generic_string();
    // 临时分片（写入中断遗留）一律忽略，只有原子 rename 后的完整分片才可读。
    if (name.find(".tmp") != std::string::npos) continue;
    files.push_back(generic_path(fs::relative(entry.path(), root)));
  }
  std::sort(files.begin(), files.end());
  return files;
}

std::size_t ParquetLake::prune_incomplete() const {
  std::size_t removed = 0;
  const fs::path root(root_);
  std::error_code ec;
  if (!fs::exists(root, ec)) return 0;
  std::vector<fs::path> stale;
  for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
    if (!entry.is_regular_file()) continue;
    const std::string name = entry.path().filename().generic_string();
    if (name.find(".tmp") == std::string::npos) continue;
    stale.push_back(entry.path());
  }
  for (const auto& p : stale) {
    std::error_code rm_ec;
    if (fs::remove(p, rm_ec)) ++removed;
  }
  return removed;
}

std::vector<std::string> ParquetLake::shards() const { return list_parquets(); }

core::Result<std::vector<market::Quote>> ParquetLake::read_quotes() const {
  const auto files = list_parquets();
  if (files.empty()) return core::Result<std::vector<market::Quote>>::ok({});

  std::string list_sql;
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (i != 0) list_sql += ", ";
    list_sql += sql_quote(generic_path(fs::path(root_) / files[i]));
  }

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection con(db);
    const std::string sql =
        "SELECT ts, symbol, last, prev_close, open, high, low, volume_lots, turnover, quality "
        "FROM read_parquet([" +
        list_sql + "]) ORDER BY ts, symbol";
    auto result = con.Query(sql);
    if (result->HasError()) {
      return core::Result<std::vector<market::Quote>>::fail(core::make_error(
          core::Status::io_error, "DuckDB 查询失败: " + result->GetError(), __FILE__, __LINE__));
    }
    std::vector<market::Quote> out;
    const auto row_count = result->RowCount();
    out.reserve(static_cast<std::size_t>(row_count));
    for (duckdb::idx_t r = 0; r < row_count; ++r) {
      market::Quote q;
      q.ts = result->GetValue<std::int64_t>(0, r);
      q.symbol = result->GetValue(1, r).GetValue<std::string>();
      q.last = core::price_from_raw(result->GetValue<std::int64_t>(2, r));
      q.prev_close = core::price_from_raw(result->GetValue<std::int64_t>(3, r));
      q.open = core::price_from_raw(result->GetValue<std::int64_t>(4, r));
      q.high = core::price_from_raw(result->GetValue<std::int64_t>(5, r));
      q.low = core::price_from_raw(result->GetValue<std::int64_t>(6, r));
      q.volume_lots = result->GetValue<std::int64_t>(7, r);
      q.turnover = core::money_from_raw(result->GetValue<std::int64_t>(8, r));
      q.quality = static_cast<std::uint16_t>(result->GetValue<std::int64_t>(9, r));
      out.push_back(std::move(q));
    }
    return core::Result<std::vector<market::Quote>>::ok(std::move(out));
  } catch (const std::exception& e) {
    return core::Result<std::vector<market::Quote>>::fail(core::make_error(
        core::Status::io_error, std::string("Parquet 读取异常: ") + e.what(), __FILE__, __LINE__));
  }
}

core::Result<std::string> ParquetLake::fingerprint() const {
  const auto files = list_parquets();
  std::string manifest;
  for (const auto& rel : files) {
    auto sha = file_sha256(fs::path(root_) / rel);
    if (!sha.has_value()) return core::Result<std::string>::fail(sha.error());
    manifest += rel;
    manifest += '\0';
    manifest += *sha;
    manifest += '\n';
  }
  return core::Result<std::string>::ok(core::sha256_hex(manifest));
}

core::Result<Snapshot> ParquetLake::snapshot() const {
  const auto files = list_parquets();
  auto fp = fingerprint();
  if (!fp.has_value()) return core::Result<Snapshot>::fail(fp.error());

  std::int64_t rows = 0;
  if (!files.empty()) {
    std::string list_sql;
    for (std::size_t i = 0; i < files.size(); ++i) {
      if (i != 0) list_sql += ", ";
      list_sql += sql_quote(generic_path(fs::path(root_) / files[i]));
    }
    try {
      duckdb::DuckDB db(nullptr);
      duckdb::Connection con(db);
      auto result = con.Query("SELECT COUNT(*) FROM read_parquet([" + list_sql + "])");
      if (result->HasError()) {
        return core::Result<Snapshot>::fail(core::make_error(
            core::Status::io_error, "DuckDB 统计失败: " + result->GetError(), __FILE__, __LINE__));
      }
      if (result->RowCount() > 0) rows = result->GetValue<std::int64_t>(0, 0);
    } catch (const std::exception& e) {
      return core::Result<Snapshot>::fail(core::make_error(
          core::Status::io_error, std::string("统计异常: ") + e.what(), __FILE__, __LINE__));
    }
  }

  Snapshot s;
  s.fingerprint = *fp;
  s.id = fp->substr(0, 16);
  s.files = files.size();
  s.rows = rows;
  return core::Result<Snapshot>::ok(std::move(s));
}

}  // namespace qft::storage
