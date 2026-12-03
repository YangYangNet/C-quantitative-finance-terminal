#include "qft/storage/replay_feed.hpp"

#include <duckdb.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace qft::storage {
namespace {

using qft::core::Result;
using qft::core::Status;
using qft::core::make_error;

std::string sql_literal(std::string_view text) {
  std::string result = "'";
  for (const char c : text) {
    if (c == '\'') result.push_back('\'');
    result.push_back(c);
  }
  result.push_back('\'');
  return result;
}

std::string sql_path(const std::filesystem::path& path) {
  return sql_literal(path.generic_string());
}

}  // namespace

Result<void> ReplayFeed::open(const ReplayOptions& options) {
  close();
  const auto files = list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<void>::fail(
        make_error(Status::data_dir_not_writable, "没有可回放的 bars Parquet 文件"));
  }

  std::string paths = "[";
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (i != 0) paths += ',';
    paths += sql_path(files[i]);
  }
  paths += ']';

  std::string sql =
      "SELECT ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
      "open_interest, bar_index FROM read_parquet(" +
      paths + ", hive_partitioning=true) WHERE 1=1";
  if (!options.symbol.empty()) sql += " AND symbol = " + sql_literal(options.symbol);
  if (options.from_ns != 0) sql += " AND ts >= " + std::to_string(options.from_ns);
  if (options.to_ns != 0) sql += " AND ts <= " + std::to_string(options.to_ns);
  sql += " ORDER BY ts, symbol";
  if (options.limit != 0) sql += " LIMIT " + std::to_string(options.limit);

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    auto result = connection.Query(sql);
    if (!result || result->HasError()) {
      return Result<void>::fail(make_error(
          Status::internal_error,
          "回放查询失败：DuckDB " + (result ? result->GetError() : std::string{"无结果"})));
    }

    const auto rows = result->RowCount();
    bars_.reserve(static_cast<std::size_t>(rows));
    for (duckdb::idx_t row = 0; row < rows; ++row) {
      BarRow bar;
      bar.ts = result->GetValue<std::int64_t>(0, row);
      bar.close_ts = result->GetValue<std::int64_t>(1, row);
      bar.symbol = result->GetValue(2, row).ToString();
      bar.open = result->GetValue<std::int64_t>(3, row);
      bar.high = result->GetValue<std::int64_t>(4, row);
      bar.low = result->GetValue<std::int64_t>(5, row);
      bar.close = result->GetValue<std::int64_t>(6, row);
      bar.settlement = result->GetValue<std::int64_t>(7, row);
      bar.volume = result->GetValue<std::int64_t>(8, row);
      bar.turnover = result->GetValue<std::int64_t>(9, row);
      bar.open_interest = result->GetValue<std::int64_t>(10, row);
      bar.bar_index = static_cast<std::int32_t>(result->GetValue<std::int64_t>(11, row));
      bars_.push_back(std::move(bar));
    }
  } catch (const std::exception& error) {
    close();
    return Result<void>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
  return Result<void>::ok();
}

Result<bool> ReplayFeed::next(BarRow& out) {
  if (cursor_ >= bars_.size()) return Result<bool>::ok(false);
  out = bars_[cursor_++];
  return Result<bool>::ok(true);
}

void ReplayFeed::close() noexcept {
  bars_.clear();
  cursor_ = 0;
}

}  // namespace qft::storage
