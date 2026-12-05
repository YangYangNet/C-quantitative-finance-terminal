#include <qft/market/tick_recorder.hpp>

#include <duckdb.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>

namespace qft::market {
namespace {

using qft::core::Error;
using qft::core::Result;

std::string sql_text(const std::string& text) {
  std::string out = "'";
  for (char c : text) {
    if (c == '\'') out += "''";
    else out += c;
  }
  out += '\'';
  return out;
}

std::string sql_path(const std::filesystem::path& path) {
  return sql_text(path.generic_string());
}

bool run_sql(duckdb::Connection& connection, const std::string& sql, std::string* error) {
  auto result = connection.Query(sql);
  if (!result || result->HasError()) {
    if (error) *error = result ? result->GetError() : "DuckDB 查询无结果";
    return false;
  }
  return true;
}

}  // namespace

TickRecorder::TickRecorder(std::filesystem::path file, std::size_t batch_size)
    : file_(std::move(file)),
      parts_dir_(file_.parent_path() / (file_.stem().string() + "_parts")),
      batch_size_(batch_size ? batch_size : 1) {
  std::error_code ec;
  std::filesystem::create_directories(parts_dir_, ec);
}

TickRecorder::~TickRecorder() {
  if (finished_) return;
  // 析构里不能返回错误；未 finish 的 part 文件保留，便于人工恢复。
  if (!buffer_.empty()) (void)flush();
}

Result<void> TickRecorder::append(const MarketTick& tick) {
  if (finished_) {
    return Result<void>::fail(Error{qft::core::Status::internal_error, "录制器已结束"});
  }
  buffer_.push_back(tick);
  if (buffer_.size() >= batch_size_) return flush();
  return Result<void>::ok();
}

Result<void> TickRecorder::flush() {
  if (buffer_.empty()) return Result<void>::ok();
  std::ostringstream sql;
  sql << "COPY (SELECT * FROM (VALUES ";
  for (std::size_t i = 0; i < buffer_.size(); ++i) {
    if (i != 0) sql << ", ";
    const auto& t = buffer_[i];
    // 必须显式固定 schema：DuckDB 按 VALUES 推断类型，早期分片可能把 qty 定为
    // INTEGER，后续出现大数又写成 BIGINT，合并时会按首个文件的类型读取而失败。
    sql << '(' << "CAST(" << t.ts << " AS BIGINT), " << sql_text(t.symbol) << ", CAST("
        << t.bid_price_raw << " AS BIGINT), CAST(" << t.bid_qty_raw << " AS BIGINT), CAST("
        << t.ask_price_raw << " AS BIGINT), CAST(" << t.ask_qty_raw << " AS BIGINT))";
  }
  sql << ") AS t(ts, symbol, bid_price, bid_qty, ask_price, ask_qty)) TO ";
  const auto part = parts_dir_ / ("part-" + std::to_string(parts_.size() + 1) + ".parquet");
  sql << sql_path(part) << " (FORMAT PARQUET, COMPRESSION ZSTD)";

  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  std::string error;
  if (!run_sql(connection, sql.str(), &error)) {
    return Result<void>::fail(
        Error{qft::core::Status::data_dir_not_writable, "写 tick Parquet 失败：" + error});
  }
  parts_.push_back(part);
  written_ += buffer_.size();
  buffer_.clear();
  return Result<void>::ok();
}

Result<void> TickRecorder::finish() {
  if (finished_) return Result<void>::ok();
  auto flushed = flush();
  if (!flushed) return flushed;
  if (parts_.empty()) {
    return Result<void>::fail(
        Error{qft::core::Status::data_dir_not_writable, "没有录到任何 tick"});
  }

  std::ostringstream paths;
  for (std::size_t i = 0; i < parts_.size(); ++i) {
    if (i != 0) paths << ", ";
    paths << sql_path(parts_[i]);
  }
  std::ostringstream sql;
  sql << "COPY (SELECT * FROM read_parquet([" << paths.str() << "]) ORDER BY ts, symbol) TO "
      << sql_path(file_) << " (FORMAT PARQUET, COMPRESSION ZSTD)";
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  std::string error;
  if (!run_sql(connection, sql.str(), &error)) {
    return Result<void>::fail(
        Error{qft::core::Status::data_dir_not_writable, "合并 tick Parquet 失败：" + error});
  }
  std::error_code ec;
  for (const auto& part : parts_) std::filesystem::remove(part, ec);
  std::filesystem::remove(parts_dir_, ec);
  finished_ = true;
  return Result<void>::ok();
}

Result<void> merge_tick_parts(const std::string& glob, const std::filesystem::path& output) {
  if (glob.empty()) {
    return Result<void>::fail(Error{qft::core::Status::data_dir_not_writable, "glob 不能为空"});
  }
  std::ostringstream sql;
  sql << "COPY (SELECT * FROM read_parquet(" << sql_text(glob) << ") ORDER BY ts, symbol) TO "
      << sql_path(output) << " (FORMAT PARQUET, COMPRESSION ZSTD)";
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  std::string error;
  if (!run_sql(connection, sql.str(), &error)) {
    return Result<void>::fail(
        Error{qft::core::Status::data_dir_not_writable, "合并 tick Parquet 失败：" + error});
  }
  return Result<void>::ok();
}

Result<TickVerifyReport> verify_ticks(const std::filesystem::path& file,
                                      const std::string& symbol) {
  std::error_code ec;
  const auto text = file.string();
  const bool is_glob = text.find('*') != std::string::npos || text.find('?') != std::string::npos;
  // 进程被中断时 finish() 没跑，只剩 parts 目录里的分片。DuckDB 的 read_parquet
  // 支持通配符，允许把分片集合当成一次录制来校验，避免 30 分钟数据白跑。
  if (!is_glob && !std::filesystem::is_regular_file(file, ec)) {
    return Result<TickVerifyReport>::fail(
        Error{qft::core::Status::data_dir_not_writable, "tick Parquet 不存在：" + text});
  }
  const std::string source = "read_parquet(" + sql_path(file) + ")";
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  std::string error;
  if (!run_sql(connection, "DESCRIBE SELECT * FROM " + source, &error)) {
    return Result<TickVerifyReport>::fail(
        Error{qft::core::Status::numeric_parse_error, "读取 tick schema 失败：" + error});
  }
  const std::string expected[] = {"ts", "symbol", "bid_price", "bid_qty", "ask_price", "ask_qty"};
  const auto described = connection.Query("DESCRIBE SELECT * FROM " + source);
  for (const auto& column : expected) {
    bool found = false;
    for (std::size_t row = 0; row < described->RowCount(); ++row) {
      if (described->GetValue(0, row).ToString() == column) found = true;
    }
    if (!found) {
      return Result<TickVerifyReport>::fail(Error{
          qft::core::Status::numeric_parse_error, std::string{"tick Parquet 缺少列："} + column});
    }
  }

  std::string wrong_symbol = "0";
  if (!symbol.empty()) wrong_symbol = "symbol <> " + sql_text(symbol);
  std::ostringstream sql;
  sql << "SELECT count(*), coalesce(min(ts), 0), coalesce(max(ts), 0), "
         "count(*) FILTER (WHERE ts IS NULL OR symbol IS NULL OR bid_price IS NULL OR "
         "bid_qty IS NULL OR ask_price IS NULL OR ask_qty IS NULL OR " << wrong_symbol << "), "
         "count(*) FILTER (WHERE bid_price <= 0 OR ask_price <= 0 OR bid_price >= ask_price), "
         "count(*) FILTER (WHERE ts < prev), "
         "count(*) FILTER (WHERE ts = prev) "
         "FROM (SELECT *, lag(ts) OVER (ORDER BY ts) AS prev FROM " << source << ")";
  const auto result = connection.Query(sql.str());
  if (!result || result->HasError()) {
    return Result<TickVerifyReport>::fail(
        Error{qft::core::Status::internal_error,
              "校验 tick Parquet 失败：" + (result ? result->GetError() : std::string{"无结果"})});
  }
  TickVerifyReport report;
  report.rows = static_cast<std::uint64_t>(result->GetValue<std::int64_t>(0, 0));
  report.min_ts = result->GetValue<std::int64_t>(1, 0);
  report.max_ts = result->GetValue<std::int64_t>(2, 0);
  report.null_violations = static_cast<std::uint64_t>(result->GetValue<std::int64_t>(3, 0));
  report.crossed_violations = static_cast<std::uint64_t>(result->GetValue<std::int64_t>(4, 0));
  report.duplicate_violations = static_cast<std::uint64_t>(result->GetValue<std::int64_t>(5, 0));
  report.duplicate_ts = static_cast<std::uint64_t>(result->GetValue<std::int64_t>(6, 0));
  return Result<TickVerifyReport>::ok(report);
}

}  // namespace qft::market
