#include "qft/storage/reference_data.hpp"

#include <duckdb.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace qft::storage {
namespace {

using qft::core::Result;
using qft::core::Status;
using qft::core::make_error;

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

struct QueryGuard {
  std::unique_ptr<duckdb::MaterializedQueryResult> result;

  [[nodiscard]] bool ok() const noexcept { return result && !result->HasError(); }
  [[nodiscard]] qft::core::Error error(std::string_view context) const {
    if (!result) {
      return make_error(Status::internal_error, std::string{context} + "：DuckDB 无结果");
    }
    return make_error(Status::internal_error,
                      std::string{context} + "：DuckDB " + result->GetError());
  }
};

QueryGuard run_sql(duckdb::Connection& connection, const std::string& sql) {
  return QueryGuard{connection.Query(sql)};
}

// MaterializedQueryResult::GetValue<T> 的模板只支持数值类型；字符串要取 Value
// 再走 Value::GetValue<std::string>() 特化。
std::string text_at(duckdb::MaterializedQueryResult& result, duckdb::idx_t column,
                    duckdb::idx_t row) {
  return result.GetValue(column, row).GetValue<std::string>();
}

std::string temp_name(ReferenceKind kind) {
  switch (kind) {
    case ReferenceKind::instruments: return "instruments";
    case ReferenceKind::calendars: return "calendars";
    case ReferenceKind::actions: return "corporate_actions";
  }
  return "unknown";
}

std::string select_sql(ReferenceKind kind) {
  switch (kind) {
    case ReferenceKind::instruments:
      return "COALESCE(CAST(symbol AS VARCHAR), '') AS symbol, "
             "COALESCE(CAST(exchange AS VARCHAR), '') AS exchange, "
             "COALESCE(CAST(name AS VARCHAR), '') AS name, "
             "COALESCE(CAST(product AS VARCHAR), '') AS product, "
             "CAST(multiplier AS BIGINT) AS multiplier, CAST(tick_size AS BIGINT) AS tick_size, "
             "COALESCE(CAST(valid_from AS VARCHAR), '') AS valid_from, "
             "COALESCE(CAST(valid_to AS VARCHAR), '') AS valid_to";
    case ReferenceKind::calendars:
      return "COALESCE(CAST(exchange AS VARCHAR), '') AS exchange, "
             "COALESCE(CAST(trade_date AS VARCHAR), '') AS trade_date, "
             "CAST(is_trading_day AS BOOLEAN) AS is_trading_day, "
             "COALESCE(CAST(sessions_json AS VARCHAR), '') AS sessions_json, "
             "COALESCE(CAST(note AS VARCHAR), '') AS note";
    case ReferenceKind::actions:
      return "COALESCE(CAST(symbol AS VARCHAR), '') AS symbol, "
             "COALESCE(CAST(ex_date AS VARCHAR), '') AS ex_date, "
             "COALESCE(CAST(kind AS VARCHAR), '') AS kind, CAST(value AS BIGINT) AS value, "
             "CAST(ratio AS BIGINT) AS ratio, COALESCE(CAST(note AS VARCHAR), '') AS note";
  }
  return {};
}

std::string order_sql(ReferenceKind kind) {
  switch (kind) {
    case ReferenceKind::instruments: return " ORDER BY symbol, valid_from";
    case ReferenceKind::calendars: return " ORDER BY exchange, trade_date";
    case ReferenceKind::actions: return " ORDER BY symbol, ex_date, kind";
  }
  return {};
}

std::string validation_sql(ReferenceKind kind) {
  switch (kind) {
    case ReferenceKind::instruments:
      return "SELECT count(*) FROM imported WHERE symbol = '' OR exchange = '' "
             "OR multiplier <= 0 OR tick_size <= 0";
    case ReferenceKind::calendars:
      return "SELECT count(*) FROM imported WHERE exchange = '' OR trade_date = ''";
    case ReferenceKind::actions:
      return "SELECT count(*) FROM imported WHERE symbol = '' OR ex_date = '' "
             "OR kind NOT IN ('split', 'dividend') OR (kind = 'split' AND ratio <= 0)";
  }
  return "SELECT 0";
}

}  // namespace

std::string reference_file_name(ReferenceKind kind) {
  return temp_name(kind) + ".parquet";
}

Result<void> import_reference_csv(ReferenceKind kind, const std::filesystem::path& csv_file,
                                  const std::filesystem::path& data_root, bool allow_empty) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(csv_file, ec)) {
    return Result<void>::fail(
        make_error(Status::data_dir_not_writable, "CSV 不存在：" + csv_file.string()));
  }
  if (data_root.empty()) {
    return Result<void>::fail(make_error(Status::data_dir_not_writable, "未指定 data_root"));
  }

  const auto reference_dir = data_root / "reference";
  std::filesystem::create_directories(reference_dir, ec);
  if (ec) {
    return Result<void>::fail(
        make_error(Status::data_dir_not_writable, "创建 reference 目录失败：" + ec.message()));
  }
  const auto final_file = reference_dir / reference_file_name(kind);
  const auto staging_file = reference_dir / (reference_file_name(kind) + ".tmp");
  std::filesystem::remove(staging_file, ec);

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    const std::string create_sql =
        "CREATE TEMP TABLE imported AS SELECT " + select_sql(kind) + " FROM read_csv(" +
        sql_path(csv_file) + ", header=true, auto_detect=true)";
    auto created = run_sql(connection, create_sql);
    if (!created.ok()) return Result<void>::fail(created.error("读取参考数据 CSV 失败"));

    const auto checked = run_sql(connection, validation_sql(kind));
    if (!checked.ok()) return Result<void>::fail(checked.error("校验参考数据失败"));
    if (checked.result->GetValue<std::int64_t>(0, 0) != 0) {
      std::filesystem::remove(staging_file, ec);
      return Result<void>::fail(make_error(
          Status::numeric_parse_error, "参考数据存在非法行（空键、乘数/报价单位非正、未知类型等）"));
    }

    const auto counted = run_sql(connection, "SELECT count(*) FROM imported");
    if (!counted.ok()) return Result<void>::fail(counted.error("统计参考数据行数失败"));
    const std::int64_t rows = counted.result->GetValue<std::int64_t>(0, 0);
    if (rows == 0 && !allow_empty) {
      return Result<void>::fail(make_error(
          Status::numeric_parse_error,
          "CSV 只有表头、没有数据行；拒绝覆盖已有快照（确需清空请加 --force）"));
    }

    const std::string copy_sql = "COPY (SELECT * FROM imported" + order_sql(kind) + ") TO " +
                                 sql_path(staging_file) + " (FORMAT PARQUET, COMPRESSION ZSTD)";
    auto copied = run_sql(connection, copy_sql);
    if (!copied.ok()) {
      std::filesystem::remove(staging_file, ec);
      return Result<void>::fail(copied.error("写出参考数据 Parquet 失败"));
    }

    std::filesystem::rename(staging_file, final_file, ec);
    if (ec) {
      std::filesystem::remove(staging_file, ec);
      return Result<void>::fail(
          make_error(Status::data_dir_not_writable, "提交参考数据失败：" + ec.message()));
    }
    return Result<void>::ok();
  } catch (const std::exception& error) {
    std::filesystem::remove(staging_file, ec);
    return Result<void>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

namespace {

Result<std::unique_ptr<duckdb::MaterializedQueryResult>> query_reference(
    const std::filesystem::path& data_root, ReferenceKind kind, const std::string& where = {},
    const std::string& order = {}) {
  const auto file = data_root / "reference" / reference_file_name(kind);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file, ec)) {
    return Result<std::unique_ptr<duckdb::MaterializedQueryResult>>::fail(make_error(
        Status::data_dir_not_writable, "参考数据不存在：" + file.string() + "，请先 import"));
  }
  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    QueryGuard queried = run_sql(connection, "SELECT * FROM read_parquet(" + sql_path(file) +
                                                ")" + where + order);
    if (!queried.ok()) {
      return Result<std::unique_ptr<duckdb::MaterializedQueryResult>>::fail(
          queried.error("查询参考数据失败"));
    }
    return Result<std::unique_ptr<duckdb::MaterializedQueryResult>>::ok(
        std::move(queried.result));
  } catch (const std::exception& error) {
    return Result<std::unique_ptr<duckdb::MaterializedQueryResult>>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

}  // namespace

Result<std::vector<InstrumentRow>> load_instruments(const std::filesystem::path& data_root) {
  auto queried = query_reference(data_root, ReferenceKind::instruments, {}, " ORDER BY symbol");
  if (!queried) return Result<std::vector<InstrumentRow>>::fail(queried.error());
  std::vector<InstrumentRow> rows;
  const auto count = (*queried)->RowCount();
  rows.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    InstrumentRow row;
    row.symbol = text_at(*(*queried),0, i);
    row.exchange = text_at(*(*queried),1, i);
    row.name = text_at(*(*queried),2, i);
    row.product = text_at(*(*queried),3, i);
    row.multiplier = (*queried)->GetValue<std::int64_t>(4, i);
    row.tick_size = (*queried)->GetValue<std::int64_t>(5, i);
    row.valid_from = text_at(*(*queried),6, i);
    row.valid_to = text_at(*(*queried),7, i);
    rows.push_back(std::move(row));
  }
  return Result<std::vector<InstrumentRow>>::ok(std::move(rows));
}

Result<std::vector<CalendarRow>> load_calendar(const std::filesystem::path& data_root,
                                               const std::string& exchange) {
  std::string where;
  if (!exchange.empty()) where = " WHERE exchange = " + sql_literal(exchange);
  auto queried =
      query_reference(data_root, ReferenceKind::calendars, where, " ORDER BY exchange, trade_date");
  if (!queried) return Result<std::vector<CalendarRow>>::fail(queried.error());
  std::vector<CalendarRow> rows;
  const auto count = (*queried)->RowCount();
  rows.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    CalendarRow row;
    row.exchange = text_at(*(*queried),0, i);
    row.trade_date = text_at(*(*queried),1, i);
    row.is_trading_day = (*queried)->GetValue<bool>(2, i);
    row.sessions_json = text_at(*(*queried),3, i);
    row.note = text_at(*(*queried),4, i);
    rows.push_back(std::move(row));
  }
  return Result<std::vector<CalendarRow>>::ok(std::move(rows));
}

Result<std::vector<CorporateActionRow>> load_corporate_actions(
    const std::filesystem::path& data_root, const std::string& symbol) {
  std::string where;
  if (!symbol.empty()) where = " WHERE symbol = " + sql_literal(symbol);
  auto queried = query_reference(data_root, ReferenceKind::actions, where,
                                 " ORDER BY symbol, ex_date, kind");
  if (!queried) return Result<std::vector<CorporateActionRow>>::fail(queried.error());
  std::vector<CorporateActionRow> rows;
  const auto count = (*queried)->RowCount();
  rows.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    CorporateActionRow row;
    row.symbol = text_at(*(*queried),0, i);
    row.ex_date = text_at(*(*queried),1, i);
    row.kind = text_at(*(*queried),2, i);
    row.value = (*queried)->GetValue<std::int64_t>(3, i);
    row.ratio = (*queried)->GetValue<std::int64_t>(4, i);
    row.note = text_at(*(*queried),5, i);
    rows.push_back(std::move(row));
  }
  return Result<std::vector<CorporateActionRow>>::ok(std::move(rows));
}

Result<CalendarDayStatus> calendar_day_status(const std::filesystem::path& data_root,
                                              const std::string& exchange,
                                              const std::string& trade_date) {
  auto queried = query_reference(
      data_root, ReferenceKind::calendars,
      " WHERE exchange = " + sql_literal(exchange) + " AND trade_date = " +
          sql_literal(trade_date));
  if (!queried) return Result<CalendarDayStatus>::fail(queried.error());
  if ((*queried)->RowCount() == 0) {
    return Result<CalendarDayStatus>::ok(CalendarDayStatus::not_covered);
  }
  return Result<CalendarDayStatus>::ok((*queried)->GetValue<bool>(2, 0)
                                           ? CalendarDayStatus::trading
                                           : CalendarDayStatus::non_trading);
}

Result<bool> is_trading_day(const std::filesystem::path& data_root, const std::string& exchange,
                            const std::string& trade_date) {
  auto status = calendar_day_status(data_root, exchange, trade_date);
  if (!status) return Result<bool>::fail(status.error());
  return Result<bool>::ok(*status == CalendarDayStatus::trading);
}

Result<AdjustmentInfo> adjustment_info(const std::filesystem::path& data_root,
                                       const std::string& symbol, const std::string& as_of) {
  auto actions = load_corporate_actions(data_root, symbol);
  if (!actions) return Result<AdjustmentInfo>::fail(actions.error());
  AdjustmentInfo info;
  for (const auto& action : *actions) {
    if (action.ex_date > as_of) continue;  // YYYY-MM-DD 字典序即时间序
    if (action.kind == "split" && action.ratio > 0) {
      info.split_factor *= static_cast<double>(action.ratio);
    } else if (action.kind == "dividend") {
      info.cash_dividend += action.value;
    }
  }
  return Result<AdjustmentInfo>::ok(info);
}

}  // namespace qft::storage
