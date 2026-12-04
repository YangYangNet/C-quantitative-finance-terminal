#include "qft/storage/bar_store.hpp"

#include <qft/core/decimal.hpp>
#include <qft/core/time.hpp>

#include <duckdb.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qft::storage {
namespace {

using qft::core::Error;
using qft::core::Result;
using qft::core::Status;
using qft::core::make_error;

constexpr std::int64_t kNsPerSecond = 1'000'000'000LL;
constexpr std::int64_t kNsPerMinute = 60 * kNsPerSecond;

std::string_view trim(std::string_view text) noexcept {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
    text.remove_suffix(1);
  }
  return text;
}

bool is_digits(std::string_view text) noexcept {
  if (text.empty()) return false;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

Result<std::int64_t> to_int64(std::string_view text, std::int64_t fallback = 0) {
  const auto value = trim(text);
  if (value.empty()) return Result<std::int64_t>::ok(fallback);
  std::int64_t parsed = 0;
  const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (ec != std::errc{} || end != value.data() + value.size()) {
    return Result<std::int64_t>::fail(
        make_error(Status::numeric_parse_error, "整数解析失败：" + std::string{value}));
  }
  return Result<std::int64_t>::ok(parsed);
}

// 价格/数量列是 1e-8 定点整数，不接受小数。报错时给出可直接复制的正确样例。
Result<std::int64_t> to_fixed_int64(std::string_view text, std::int64_t fallback,
                                    std::string_view column) {
  const auto value = trim(text);
  if (value.empty()) return Result<std::int64_t>::ok(fallback);
  std::int64_t parsed = 0;
  const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (ec != std::errc{} || end != value.data() + value.size()) {
    return Result<std::int64_t>::fail(make_error(
        Status::numeric_parse_error,
        std::string{column} + " 必须是 1e-8 定点整数（如 3500.5 写成 350050000000）" +
            "：非法值 " + std::string{value}));
  }
  return Result<std::int64_t>::ok(parsed);
}

Result<int> fixed_int(std::string_view text, std::size_t width) {
  if (text.size() != width || !is_digits(text)) {
    return Result<int>::fail(make_error(Status::numeric_parse_error, "时间格式非法"));
  }
  const auto parsed = to_int64(text);
  if (!parsed) return Result<int>::fail(parsed.error());
  return Result<int>::ok(static_cast<int>(*parsed));
}

std::string lower(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  for (const char c : text) {
    result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return result;
}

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

std::string csv_field(std::string_view value) {
  const bool quote = value.find_first_of(",\"\r\n") != std::string_view::npos;
  if (!quote) return std::string{value};
  std::string result = "\"";
  for (const char c : value) {
    if (c == '"') result.push_back('"');
    result.push_back(c);
  }
  result.push_back('"');
  return result;
}

std::vector<std::string> parse_csv_line(std::string_view line) {
  std::vector<std::string> fields;
  std::string field;
  bool quoted = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (quoted) {
      if (c == '"') {
        if (i + 1 < line.size() && line[i + 1] == '"') {
          field.push_back('"');
          ++i;
        } else {
          quoted = false;
        }
      } else {
        field.push_back(c);
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == ',') {
      fields.push_back(field);
      field.clear();
    } else {
      field.push_back(c);
    }
  }
  fields.push_back(field);
  return fields;
}

Result<std::int64_t> timeframe_ns(std::string_view tf) {
  if (tf == "1m") return Result<std::int64_t>::ok(kNsPerMinute);
  if (tf == "5m") return Result<std::int64_t>::ok(5 * kNsPerMinute);
  if (tf == "15m") return Result<std::int64_t>::ok(15 * kNsPerMinute);
  if (tf == "30m") return Result<std::int64_t>::ok(30 * kNsPerMinute);
  if (tf == "1h") return Result<std::int64_t>::ok(60 * kNsPerMinute);
  if (tf == "4h") return Result<std::int64_t>::ok(240 * kNsPerMinute);
  if (tf == "1d") return Result<std::int64_t>::ok(1440 * kNsPerMinute);
  return Result<std::int64_t>::fail(make_error(
      Status::numeric_parse_error, "不支持的周期：" + std::string{tf}));
}

int year_of(TimestampNs ts) {
  const auto time = qft::core::Timestamp{std::chrono::nanoseconds{ts}};
  const auto ymd = std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(time)};
  return static_cast<int>(ymd.year());
}

std::string staging_suffix() {
  static std::atomic<std::uint64_t> counter{0};
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::ostringstream out;
  out << "import-" << stamp << '-' << counter.fetch_add(1);
  return out.str();
}

std::string field_at(const std::vector<std::string>& row,
                     const std::unordered_map<std::string, std::size_t>& columns,
                     std::string_view name) {
  const auto it = columns.find(std::string{name});
  if (it == columns.end() || it->second >= row.size()) return {};
  return row[it->second];
}

struct QueryGuard {
  std::unique_ptr<duckdb::MaterializedQueryResult> result;

  [[nodiscard]] bool ok() const noexcept { return result && !result->HasError(); }
  [[nodiscard]] Error error(std::string_view context) const {
    if (!result) return make_error(Status::internal_error, std::string{context} + "：DuckDB 无结果");
    return make_error(Status::internal_error,
                      std::string{context} + "：DuckDB " + result->GetError());
  }
};

QueryGuard run_sql(duckdb::Connection& connection, const std::string& sql) {
  return QueryGuard{connection.Query(sql)};
}

std::string path_list_sql(const std::vector<std::filesystem::path>& files) {
  std::string result = "[";
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (i != 0) result += ',';
    result += sql_path(files[i]);
  }
  result += ']';
  return result;
}

// bars schema 的 12 列 -> BarRow；load_recent_bars 和多周期聚合共用。
std::vector<BarRow> rows_from_result(duckdb::MaterializedQueryResult& result) {
  std::vector<BarRow> bars;
  const auto count = result.RowCount();
  bars.reserve(static_cast<std::size_t>(count));
  for (duckdb::idx_t row = 0; row < count; ++row) {
    BarRow bar;
    bar.ts = result.GetValue<std::int64_t>(0, row);
    bar.close_ts = result.GetValue<std::int64_t>(1, row);
    bar.symbol = result.GetValue(2, row).ToString();
    bar.open = result.GetValue<std::int64_t>(3, row);
    bar.high = result.GetValue<std::int64_t>(4, row);
    bar.low = result.GetValue<std::int64_t>(5, row);
    bar.close = result.GetValue<std::int64_t>(6, row);
    bar.settlement = result.GetValue<std::int64_t>(7, row);
    bar.volume = result.GetValue<std::int64_t>(8, row);
    bar.turnover = result.GetValue<std::int64_t>(9, row);
    bar.open_interest = result.GetValue<std::int64_t>(10, row);
    bar.bar_index = static_cast<std::int32_t>(result.GetValue<std::int64_t>(11, row));
    bars.push_back(std::move(bar));
  }
  return bars;
}

// CSV 与 Parquet 导入共用这一段：源文件内去重 -> 跨文件 anti-join -> 写 staging -> 原子提交。
// source_sql 必须输出 bars schema 的 12 列 + year（BIGINT），不输出 Hive 分区列。
Result<ImportStats> commit_normalized(duckdb::Connection& connection,
                                      const ImportOptions& options,
                                      const std::string& source_sql,
                                      const std::filesystem::path& parquet_dir,
                                      ImportStats stats) {
  // 文件内部同 (symbol, ts) 只保留一条，避免外部 parquet 自带重复行入库。
  const std::string dedup_sql =
      "SELECT * FROM (SELECT n.*, row_number() OVER (PARTITION BY n.symbol, n.ts "
      "ORDER BY n.ts) AS _qft_rn FROM (" + source_sql + ") n) WHERE _qft_rn = 1";
  const auto internal_dups = run_sql(
      connection, "SELECT coalesce(sum(c - 1), 0) FROM (SELECT count(*) AS c FROM (" +
                      source_sql + ") d GROUP BY d.symbol, d.ts)");
  if (!internal_dups.ok()) {
    return Result<ImportStats>::fail(internal_dups.error("统计源文件内部重复失败"));
  }
  stats.duplicates += internal_dups.result->GetValue<std::int64_t>(0, 0);

  const auto existing_files =
      list_bar_files(options.data_root, options.timeframe, options.exchange);
  std::string effective_source = "SELECT * FROM (" + dedup_sql + ") n";
  if (!existing_files.empty()) {
    const auto existing_view = run_sql(
        connection, "CREATE TEMP TABLE existing AS SELECT DISTINCT symbol, ts FROM read_parquet(" +
                        path_list_sql(existing_files) + ", hive_partitioning=true)");
    if (!existing_view.ok()) return Result<ImportStats>::fail(existing_view.error("读取已有分区去重失败"));

    const auto skipped = run_sql(
        connection,
        "SELECT count(*) FROM (" + dedup_sql + ") n WHERE EXISTS "
        "(SELECT 1 FROM existing e WHERE e.symbol = n.symbol AND e.ts = n.ts)");
    if (!skipped.ok()) return Result<ImportStats>::fail(skipped.error("统计已有重复行失败"));
    stats.duplicates += skipped.result->GetValue<std::int64_t>(0, 0);
    effective_source =
        "SELECT n.* FROM (" + dedup_sql + ") n WHERE NOT EXISTS "
        "(SELECT 1 FROM existing e WHERE e.symbol = n.symbol AND e.ts = n.ts)";
  }

  const auto remaining = run_sql(connection, "SELECT count(*) FROM (" + effective_source + ")");
  if (!remaining.ok()) return Result<ImportStats>::fail(remaining.error("统计待写行失败"));
  const std::int64_t to_write = remaining.result->GetValue<std::int64_t>(0, 0);
  stats.rows = to_write;  // 实际写入行数（重复导入时为 0）
  if (to_write == 0) return Result<ImportStats>::ok(std::move(stats));

  const std::string copy_sql =
      "COPY (SELECT ts, close_ts, symbol, open, high, low, close, settlement, volume, "
      "turnover, open_interest, bar_index, " +
      sql_literal(options.timeframe) + " AS tf, " + sql_literal(options.exchange) +
      " AS exchange, CAST(year AS VARCHAR) AS year FROM (" + effective_source +
      ") ORDER BY ts, symbol) TO " + sql_path(parquet_dir) +
      " (FORMAT PARQUET, PARTITION_BY (tf, exchange, year), COMPRESSION ZSTD)";
  auto copied = run_sql(connection, copy_sql);
  if (!copied.ok()) return Result<ImportStats>::fail(copied.error("写出 Parquet 失败"));

  std::error_code ec;
  std::vector<std::filesystem::path> candidates;
  std::filesystem::recursive_directory_iterator it(parquet_dir, ec), end;
  while (!ec && it != end) {
    if (it->is_regular_file(ec) && it->path().extension() == ".parquet") {
      candidates.push_back(it->path());
    }
    it.increment(ec);
  }
  if (ec) {
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "扫描 staging Parquet 失败：" + ec.message()));
  }
  std::sort(candidates.begin(), candidates.end());

  const auto bars_root = options.data_root / "bars";
  std::size_t part = 0;
  for (const auto& source : candidates) {
    const auto relative = std::filesystem::relative(source, parquet_dir, ec);
    if (ec) {
      return Result<ImportStats>::fail(
          make_error(Status::internal_error, "计算相对路径失败：" + ec.message()));
    }
    const auto destination_dir = bars_root / relative.parent_path();
    std::filesystem::create_directories(destination_dir, ec);
    if (ec) {
      return Result<ImportStats>::fail(
          make_error(Status::data_dir_not_writable, "创建分区目录失败：" + ec.message()));
    }
    std::filesystem::path destination;
    do {
      std::ostringstream name;
      name << "part-" << std::setw(6) << std::setfill('0') << ++part << ".parquet";
      destination = destination_dir / name.str();
    } while (std::filesystem::exists(destination, ec));
    std::filesystem::rename(source, destination, ec);
    if (ec) {
      return Result<ImportStats>::fail(
          make_error(Status::data_dir_not_writable, "提交 Parquet 失败：" + ec.message()));
    }
    stats.written.push_back(destination);
  }
  return Result<ImportStats>::ok(std::move(stats));
}

}  // namespace

Result<TimestampNs> parse_timestamp_ns(std::string_view text) {
  const auto value = trim(text);
  if (value.empty()) {
    return Result<TimestampNs>::fail(make_error(Status::numeric_parse_error, "时间为空"));
  }

  if (is_digits(value)) {
    const auto parsed = to_int64(value);
    if (!parsed) return Result<TimestampNs>::fail(parsed.error());
    std::int64_t multiplier = 1;
    if (value.size() <= 10) {
      multiplier = kNsPerSecond;
    } else if (value.size() == 13) {
      multiplier = 1'000'000;
    } else if (value.size() == 16) {
      multiplier = 1'000;
    }
    if (*parsed > std::numeric_limits<std::int64_t>::max() / multiplier ||
        *parsed < std::numeric_limits<std::int64_t>::min() / multiplier) {
      return Result<TimestampNs>::fail(
          make_error(Status::arithmetic_overflow, "时间超出 int64 纳秒范围"));
    }
    return Result<TimestampNs>::ok(*parsed * multiplier);
  }

  if (value.size() < 19 || value[4] != '-' || value[7] != '-' ||
      (value[10] != 'T' && value[10] != ' ') || value[13] != ':' || value[16] != ':') {
    return Result<TimestampNs>::fail(
        make_error(Status::numeric_parse_error, "时间格式非法：" + std::string{value}));
  }
  const auto year = fixed_int(value.substr(0, 4), 4);
  const auto month = fixed_int(value.substr(5, 2), 2);
  const auto day = fixed_int(value.substr(8, 2), 2);
  const auto hour = fixed_int(value.substr(11, 2), 2);
  const auto minute = fixed_int(value.substr(14, 2), 2);
  const auto second = fixed_int(value.substr(17, 2), 2);
  if (!year || !month || !day || !hour || !minute || !second) {
    return Result<TimestampNs>::fail(
        make_error(Status::numeric_parse_error, "时间字段非法：" + std::string{value}));
  }

  const auto ymd = std::chrono::year_month_day{
      std::chrono::year{*year}, std::chrono::month{static_cast<unsigned>(*month)},
      std::chrono::day{static_cast<unsigned>(*day)}};
  if (!ymd.ok() || *hour > 23 || *minute > 59 || *second > 59) {
    return Result<TimestampNs>::fail(
        make_error(Status::numeric_parse_error, "时间值非法：" + std::string{value}));
  }

  std::int64_t fraction = 0;
  std::size_t pos = 19;
  if (pos < value.size() && value[pos] == '.') {
    ++pos;
    int digits = 0;
    while (pos < value.size() && value[pos] >= '0' && value[pos] <= '9' && digits < 9) {
      fraction = fraction * 10 + (value[pos] - '0');
      ++pos;
      ++digits;
    }
    while (digits < 9) {
      fraction *= 10;
      ++digits;
    }
  }

  std::int64_t offset_minutes = 0;
  if (pos < value.size() && (value[pos] == 'Z' || value[pos] == 'z')) {
    ++pos;
  } else if (pos < value.size() && (value[pos] == '+' || value[pos] == '-')) {
    const bool negative = value[pos] == '-';
    ++pos;
    // 这里 pos 已经跳过符号，剩余格式是 HH:MM（4 字符）。
    if (pos + 5 > value.size() || value[pos + 2] != ':') {
      return Result<TimestampNs>::fail(
          make_error(Status::numeric_parse_error, "时区格式非法：" + std::string{value}));
    }
    const auto oh = fixed_int(value.substr(pos, 2), 2);
    const auto om = fixed_int(value.substr(pos + 3, 2), 2);
    if (!oh || !om || *oh > 23 || *om > 59) {
      return Result<TimestampNs>::fail(
          make_error(Status::numeric_parse_error, "时区值非法：" + std::string{value}));
    }
    offset_minutes = (*oh * 60 + *om) * (negative ? -1 : 1);
    pos += 5;
  }
  if (pos != value.size()) {
    return Result<TimestampNs>::fail(
        make_error(Status::numeric_parse_error, "时间尾部非法：" + std::string{value}));
  }

  const auto days = std::chrono::sys_days{ymd}.time_since_epoch();
  const auto local = days + std::chrono::hours{*hour} + std::chrono::minutes{*minute} +
                     std::chrono::seconds{*second} + std::chrono::nanoseconds{fraction};
  const auto utc = local - std::chrono::minutes{offset_minutes};
  return Result<TimestampNs>::ok(
      std::chrono::duration_cast<std::chrono::nanoseconds>(utc).count());
}

std::string format_timestamp_ns(TimestampNs ts) {
  return qft::core::to_iso8601(qft::core::Timestamp{std::chrono::nanoseconds{ts}});
}

Result<ImportStats> import_bars_csv(const ImportOptions& options) {
  if (options.csv_file.empty()) {
    return Result<ImportStats>::fail(make_error(Status::numeric_parse_error, "未指定 CSV 文件"));
  }
  if (options.data_root.empty()) {
    return Result<ImportStats>::fail(make_error(Status::data_dir_not_writable, "未指定 data_root"));
  }
  if (options.exchange.empty()) {
    return Result<ImportStats>::fail(make_error(Status::numeric_parse_error, "未指定 exchange"));
  }
  const auto tf_ns = timeframe_ns(options.timeframe);
  if (!tf_ns) return Result<ImportStats>::fail(tf_ns.error());

  std::error_code ec;
  if (!std::filesystem::is_regular_file(options.csv_file, ec)) {
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "CSV 不存在：" + options.csv_file.string()));
  }

  std::ifstream input(options.csv_file, std::ios::binary);
  if (!input) {
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "无法读取 CSV：" + options.csv_file.string()));
  }
  std::string header_line;
  if (!std::getline(input, header_line)) {
    return Result<ImportStats>::fail(make_error(Status::numeric_parse_error, "CSV 为空"));
  }
  if (header_line.size() >= 3 && static_cast<unsigned char>(header_line[0]) == 0xEF &&
      static_cast<unsigned char>(header_line[1]) == 0xBB &&
      static_cast<unsigned char>(header_line[2]) == 0xBF) {
    header_line.erase(0, 3);
  }
  if (!header_line.empty() && header_line.back() == '\r') header_line.pop_back();
  const auto headers = parse_csv_line(header_line);

  std::unordered_map<std::string, std::size_t> columns;
  for (std::size_t i = 0; i < headers.size(); ++i) {
    columns.emplace(lower(trim(headers[i])), i);
  }
  for (const char* required : {"ts", "symbol", "open", "high", "low", "close"}) {
    if (columns.find(required) == columns.end()) {
      return Result<ImportStats>::fail(
          make_error(Status::numeric_parse_error, std::string{"CSV 缺少列："} + required));
    }
  }

  const auto staging = options.data_root / "staging" / staging_suffix();
  const auto parquet_dir = staging / "parquet";
  std::filesystem::create_directories(parquet_dir, ec);
  if (ec) {
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "无法创建 staging 目录：" + ec.message()));
  }
  const auto cleanup = [&staging]() {
    std::error_code cleanup_ec;
    std::filesystem::remove_all(staging, cleanup_ec);
  };

  const auto normalized_path = staging / "normalized.csv";
  std::ofstream normalized(normalized_path, std::ios::binary | std::ios::trunc);
  if (!normalized) {
    cleanup();
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "无法写 staging CSV"));
  }
  normalized << "ts,close_ts,symbol,open,high,low,close,settlement,volume,turnover,"
                "open_interest,bar_index,year\n";

  ImportStats stats;
  std::unordered_set<std::string> seen;
  std::string line;
  int line_number = 1;
  while (std::getline(input, line)) {
    ++line_number;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto trimmed = trim(line);
    if (trimmed.empty()) continue;
    const auto row = parse_csv_line(line);

    const auto ts = parse_timestamp_ns(field_at(row, columns, "ts"));
    if (!ts) {
      cleanup();
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error,
          "第 " + std::to_string(line_number) + " 行 ts 非法：" + ts.error().message));
    }
    auto close_text = field_at(row, columns, "close_ts");
    TimestampNs close_ts = *ts + *tf_ns;
    if (!trim(close_text).empty()) {
      const auto parsed = parse_timestamp_ns(close_text);
      if (!parsed) {
        cleanup();
        return Result<ImportStats>::fail(make_error(
            Status::numeric_parse_error,
            "第 " + std::to_string(line_number) + " 行 close_ts 非法：" + parsed.error().message));
      }
      close_ts = *parsed;
    }
    const std::string symbol = field_at(row, columns, "symbol");
    if (symbol.empty()) {
      cleanup();
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error, "第 " + std::to_string(line_number) + " 行 symbol 为空"));
    }

    const auto read_int = [&](const char* name, std::int64_t fallback) -> Result<std::int64_t> {
      return to_int64(field_at(row, columns, name), fallback);
    };
    const auto read_fixed = [&](const char* name) -> Result<std::int64_t> {
      return to_fixed_int64(field_at(row, columns, name), 0, name);
    };
    const auto open = read_fixed("open");
    const auto high = read_fixed("high");
    const auto low = read_fixed("low");
    const auto close = read_fixed("close");
    if (!open || !high || !low || !close) {
      cleanup();
      const auto& bad = !open ? open : (!high ? high : (!low ? low : close));
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error,
          "第 " + std::to_string(line_number) + " 行 OHLC 非法：" + bad.error().message));
    }
    if (*high < *low) {
      cleanup();
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error,
          "第 " + std::to_string(line_number) + " 行 high < low"));
    }
    const auto settlement = read_int("settlement", 0);
    const auto volume = read_int("volume", 0);
    const auto turnover = read_int("turnover", 0);
    const auto open_interest = read_int("open_interest", 0);
    const auto bar_index = read_int("bar_index", 0);
    if (!settlement || !volume || !turnover || !open_interest || !bar_index) {
      cleanup();
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error,
          "第 " + std::to_string(line_number) + " 行扩展列非法"));
    }

    std::string key = symbol;
    key.push_back('\0');
    key += std::to_string(*ts);
    if (!seen.insert(key).second) {
      ++stats.duplicates;
      continue;
    }

    normalized << *ts << ',' << close_ts << ',' << csv_field(symbol) << ',' << *open << ','
               << *high << ',' << *low << ',' << *close << ',' << *settlement << ','
               << *volume << ',' << *turnover << ',' << *open_interest << ','
               << static_cast<std::int32_t>(*bar_index) << ',' << year_of(*ts) << '\n';
    ++stats.rows;
  }
  normalized.close();
  if (stats.rows == 0) {
    cleanup();
    return Result<ImportStats>::fail(make_error(Status::numeric_parse_error, "CSV 没有有效数据行"));
  }

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);

    const std::string create_sql =
        "CREATE TEMP TABLE normalized AS SELECT * FROM read_csv(" + sql_path(normalized_path) +
        ", header=true, columns={"
        "'ts':'BIGINT','close_ts':'BIGINT','symbol':'VARCHAR','open':'BIGINT',"
        "'high':'BIGINT','low':'BIGINT','close':'BIGINT','settlement':'BIGINT',"
        "'volume':'BIGINT','turnover':'BIGINT','open_interest':'BIGINT',"
        "'bar_index':'INTEGER','year':'BIGINT'})";
    auto created = run_sql(connection, create_sql);
    if (!created.ok()) {
      cleanup();
      return Result<ImportStats>::fail(created.error("建立 CSV 临时表失败"));
    }

    auto committed = commit_normalized(connection, options, "SELECT * FROM normalized",
                                       parquet_dir, std::move(stats));
    cleanup();
    if (!committed) return Result<ImportStats>::fail(committed.error());
    return Result<ImportStats>::ok(std::move(*committed));
  } catch (const std::exception& error) {
    cleanup();
    return Result<ImportStats>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

Result<ImportStats> import_bars_parquet(const ParquetImportOptions& options) {
  const auto tf_ns = timeframe_ns(options.timeframe);
  if (!tf_ns) return Result<ImportStats>::fail(tf_ns.error());

  std::error_code ec;
  if (!std::filesystem::is_regular_file(options.parquet_file, ec)) {
    return Result<ImportStats>::fail(make_error(
        Status::data_dir_not_writable, "Parquet 不存在：" + options.parquet_file.string()));
  }

  const auto staging = options.data_root / "staging" / staging_suffix();
  const auto parquet_dir = staging / "parquet";
  std::filesystem::create_directories(parquet_dir, ec);
  if (ec) {
    return Result<ImportStats>::fail(
        make_error(Status::data_dir_not_writable, "无法创建 staging 目录：" + ec.message()));
  }
  const auto cleanup = [&staging]() {
    std::error_code cleanup_ec;
    std::filesystem::remove_all(staging, cleanup_ec);
  };

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);

    // 显式选 bars schema 的 12 列：源文件的 Hive 分区列（tf/exchange/year）一律忽略，
    // 避免把导出文件拷回数据湖后 replay 出现重复 bar。外部 parquet 可能只有 OHLCV，
    // 先看 DESCRIBE 再拼列，缺的可选列补 0，避免 DuckDB 把缺失列误解析成 SELECT 别名。
    const std::string parquet_read =
        "read_parquet(" + sql_path(options.parquet_file) + ", hive_partitioning=true)";
    const auto described = run_sql(connection, "DESCRIBE SELECT * FROM " + parquet_read);
    if (!described.ok()) {
      cleanup();
      return Result<ImportStats>::fail(described.error("读取 Parquet schema 失败"));
    }
    std::unordered_set<std::string> available;
    for (duckdb::idx_t i = 0; i < described.result->RowCount(); ++i) {
      available.insert(described.result->GetValue(0, i).GetValue<std::string>());
    }
    for (const char* required : {"ts", "symbol", "open", "high", "low", "close"}) {
      if (available.find(required) == available.end()) {
        cleanup();
        return Result<ImportStats>::fail(make_error(
            Status::numeric_parse_error, std::string{"Parquet 缺少必需列："} + required));
      }
    }
    const auto optional_int = [&available](const char* name) {
      return available.find(name) == available.end()
                 ? std::string{"CAST(0 AS BIGINT)"}
                 : "CAST(COALESCE(s." + std::string{name} + ", 0) AS BIGINT)";
    };
    const std::string close_ts_expr =
        available.find("close_ts") == available.end()
            ? "CAST(s.ts + " + std::to_string(*tf_ns) + " AS BIGINT)"
            : "CAST(COALESCE(s.close_ts, s.ts + " + std::to_string(*tf_ns) + ") AS BIGINT)";
    const std::string bar_index_expr =
        available.find("bar_index") == available.end()
            ? std::string{"CAST(0 AS INTEGER)"}
            : "CAST(COALESCE(s.bar_index, 0) AS INTEGER)";
    const std::string source_sql =
        "SELECT s.ts AS ts, " + close_ts_expr + " AS close_ts, "
        "CAST(s.symbol AS VARCHAR) AS symbol, "
        "CAST(s.open AS BIGINT) AS open, CAST(s.high AS BIGINT) AS high, "
        "CAST(s.low AS BIGINT) AS low, CAST(s.close AS BIGINT) AS close, " +
        optional_int("settlement") + " AS settlement, " + optional_int("volume") +
        " AS volume, " + optional_int("turnover") + " AS turnover, " +
        optional_int("open_interest") + " AS open_interest, " + bar_index_expr + " AS bar_index, "
        "CAST(strftime(to_timestamp(s.ts / 1000000000.0), '%Y') AS BIGINT) AS year "
        "FROM (SELECT * FROM " + parquet_read + ") AS s";
    auto created = run_sql(connection, "CREATE TEMP TABLE normalized AS " + source_sql);
    if (!created.ok()) {
      cleanup();
      return Result<ImportStats>::fail(created.error("读取 Parquet schema 失败"));
    }
    const auto checked = run_sql(
        connection,
        "SELECT count(*) FROM normalized WHERE ts IS NULL OR symbol IS NULL OR open IS NULL "
        "OR high IS NULL OR low IS NULL OR close IS NULL OR high < low");
    if (!checked.ok()) {
      cleanup();
      return Result<ImportStats>::fail(checked.error("校验 Parquet 行失败"));
    }
    if (checked.result->GetValue<std::int64_t>(0, 0) != 0) {
      cleanup();
      return Result<ImportStats>::fail(make_error(
          Status::numeric_parse_error, "Parquet 含空值或 high < low 的行，拒绝导入"));
    }

    ImportOptions lake;
    lake.data_root = options.data_root;
    lake.timeframe = options.timeframe;
    lake.exchange = options.exchange;
    auto committed = commit_normalized(connection, lake, "SELECT * FROM normalized", parquet_dir,
                                       ImportStats{});
    cleanup();
    if (!committed) return Result<ImportStats>::fail(committed.error());
    return Result<ImportStats>::ok(std::move(*committed));
  } catch (const std::exception& error) {
    cleanup();
    return Result<ImportStats>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

std::vector<std::filesystem::path> list_bar_files(const std::filesystem::path& data_root,
                                                   const std::string& timeframe,
                                                   const std::string& exchange) {
  std::vector<std::filesystem::path> result;
  if (data_root.empty()) return result;
  auto base = data_root / "bars" / ("tf=" + timeframe);
  if (!exchange.empty()) base /= "exchange=" + exchange;
  std::error_code ec;
  if (!std::filesystem::is_directory(base, ec)) return result;
  std::filesystem::recursive_directory_iterator it(base, ec), end;
  while (!ec && it != end) {
    if (it->is_regular_file(ec) && it->path().extension() == ".parquet") {
      result.push_back(it->path());
    }
    it.increment(ec);
  }
  std::sort(result.begin(), result.end());
  return result;
}

Result<BarVerification> verify_bars(const VerifyOptions& options) {
  const auto files = list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<BarVerification>::fail(
        make_error(Status::data_dir_not_writable, "没有找到可校验的 bars Parquet 文件"));
  }
  const auto tf_ns = timeframe_ns(options.timeframe);
  if (!tf_ns) return Result<BarVerification>::fail(tf_ns.error());

  std::string where = " WHERE 1=1";
  if (!options.symbol.empty()) where += " AND symbol = " + sql_literal(options.symbol);
  if (options.from_ns != 0) where += " AND ts >= " + std::to_string(options.from_ns);
  if (options.to_ns != 0) where += " AND ts <= " + std::to_string(options.to_ns);

  // 四项质量检查 + 行数/范围。base 用 lag() 计算同 symbol 相邻 ts 间隔，
  // 重复行数用分组 HAVING 的 sum(c-1)，避免依赖 count(DISTINCT struct) 的版本差异。
  const std::string sql =
      "WITH base AS ("
      "SELECT ts, close_ts, symbol, open, high, low, close, "
      "lag(ts) OVER (PARTITION BY symbol ORDER BY ts) AS prev_ts "
      "FROM read_parquet(" +
      path_list_sql(files) + ", hive_partitioning=true)" + where +
      ") SELECT count(*) AS rows, coalesce(min(ts), 0) AS min_ts, coalesce(max(ts), 0) AS max_ts, "
      "count(*) FILTER (WHERE high < low) AS bad_hl, "
      "count(*) FILTER (WHERE ts IS NULL OR close_ts IS NULL OR symbol IS NULL OR open IS NULL "
      "OR high IS NULL OR low IS NULL OR close IS NULL) AS bad_null, "
      "count(*) FILTER (WHERE open < low OR open > high OR close < low OR close > high) "
      "AS bad_ohlc, "
      "(SELECT coalesce(sum(c - 1), 0) FROM (SELECT count(*) AS c FROM base "
      "GROUP BY symbol, ts HAVING count(*) > 1)) AS bad_dup, "
      "count(*) FILTER (WHERE prev_ts IS NOT NULL AND ts - prev_ts > " +
      std::to_string(*tf_ns) + ") AS bad_gap FROM base";

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    auto queried = run_sql(connection, sql);
    if (!queried.ok()) {
      return Result<BarVerification>::fail(queried.error("校验查询失败"));
    }
    BarVerification report;
    report.rows = queried.result->GetValue<std::int64_t>(0, 0);
    report.min_ts = queried.result->GetValue<std::int64_t>(1, 0);
    report.max_ts = queried.result->GetValue<std::int64_t>(2, 0);
    report.high_low_violations = queried.result->GetValue<std::int64_t>(3, 0);
    report.null_violations = queried.result->GetValue<std::int64_t>(4, 0);
    report.ohlc_violations = queried.result->GetValue<std::int64_t>(5, 0);
    report.duplicate_violations = queried.result->GetValue<std::int64_t>(6, 0);
    report.gap_violations = queried.result->GetValue<std::int64_t>(7, 0);
    // 查询成功即返回完整报告（含各项异常计数），由调用方用 ok() 决定
    // 是否视为验收失败，这样即使数据有问题也能拿到完整质量报告。
    return Result<BarVerification>::ok(std::move(report));
  } catch (const std::exception& error) {
    return Result<BarVerification>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

Result<std::int64_t> count_bars(const CountBarsOptions& options) {
  const auto files = list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<std::int64_t>::fail(
        make_error(Status::data_dir_not_writable, "没有可查询的 bars Parquet 文件"));
  }
  std::string where;
  if (!options.symbol.empty()) {
    where = " WHERE symbol = " + sql_literal(options.symbol);
  }
  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    auto queried = run_sql(connection, "SELECT count(*) FROM read_parquet(" +
                                           path_list_sql(files) +
                                           ", hive_partitioning=true)" + where);
    if (!queried.ok()) return Result<std::int64_t>::fail(queried.error("聚合查询失败"));
    return Result<std::int64_t>::ok(queried.result->GetValue<std::int64_t>(0, 0));
  } catch (const std::exception& error) {
    return Result<std::int64_t>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

Result<std::vector<BarRow>> load_recent_bars(const RecentBarsOptions& options) {
  const auto files =
      list_bar_files(options.data_root, options.timeframe, options.exchange);
  if (files.empty()) {
    return Result<std::vector<BarRow>>::fail(
        make_error(Status::data_dir_not_writable, "没有可查询的 bars Parquet 文件"));
  }
  std::string where = " WHERE 1=1";
  if (!options.symbol.empty()) {
    where += " AND symbol = " + sql_literal(options.symbol);
  }
  if (options.before_ns > 0) {
    where += " AND ts < " + std::to_string(options.before_ns);
  }
  const std::string sql =
      "SELECT ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
      "open_interest, bar_index FROM (SELECT ts, close_ts, symbol, open, high, low, close, "
      "settlement, volume, turnover, open_interest, bar_index FROM read_parquet(" +
      path_list_sql(files) + ", hive_partitioning=true)" + where +
      " ORDER BY ts DESC LIMIT " + std::to_string(options.limit == 0 ? 1000 : options.limit) +
      ") ORDER BY ts";

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection connection(db);
    auto queried = run_sql(connection, sql);
    if (!queried.ok()) {
      return Result<std::vector<BarRow>>::fail(queried.error("查询最近 K 线失败"));
    }
    return Result<std::vector<BarRow>>::ok(rows_from_result(*queried.result));
  } catch (const std::exception& error) {
    return Result<std::vector<BarRow>>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

std::vector<std::string> list_bar_timeframes(const std::filesystem::path& data_root,
                                              const std::string& exchange) {
  std::vector<std::string> result;
  const auto bars_root = data_root / "bars";
  std::error_code ec;
  if (!std::filesystem::is_directory(bars_root, ec)) return result;
  for (std::filesystem::directory_iterator it(bars_root, ec), end; !ec && it != end;
       it.increment(ec)) {
    const auto name = it->path().filename().string();
    if (name.rfind("tf=", 0) != 0 || !it->is_directory(ec)) continue;
    const auto tf = name.substr(3);
    if (tf.empty()) continue;
    if (list_bar_files(data_root, tf, exchange).empty()) continue;
    result.push_back(tf);
  }
  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

Result<std::vector<BarRow>> load_aggregated_bars(const AggregatedBarsOptions& options) {
  const auto bucket = timeframe_ns(options.timeframe);
  if (!bucket) return Result<std::vector<BarRow>>::fail(bucket.error());
  const auto source = timeframe_ns(options.source_timeframe);
  if (!source) return Result<std::vector<BarRow>>::fail(source.error());
  if (*bucket < *source) {
    return Result<std::vector<BarRow>>::fail(make_error(
        Status::numeric_parse_error,
        "目标周期 " + options.timeframe + " 不能小于源周期 " + options.source_timeframe));
  }
  if (options.timeframe == options.source_timeframe) {
    RecentBarsOptions recent;
    recent.data_root = options.data_root;
    recent.timeframe = options.source_timeframe;
    recent.exchange = options.exchange;
    recent.symbol = options.symbol;
    recent.limit = options.limit;
    recent.before_ns = options.before_ns;
    return load_recent_bars(recent);
  }

  const auto files =
      list_bar_files(options.data_root, options.source_timeframe, options.exchange);
  if (files.empty()) {
    return Result<std::vector<BarRow>>::fail(make_error(
        Status::data_dir_not_writable,
        "没有 " + options.source_timeframe + " 数据，无法聚合出 " + options.timeframe));
  }
  std::string where = " WHERE 1=1";
  if (!options.symbol.empty()) where += " AND symbol = " + sql_literal(options.symbol);
  if (options.before_ns > 0) where += " AND ts < " + std::to_string(options.before_ns);

  const auto bucket_ns = std::to_string(*bucket);
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);

  // 切周期只需最近 limit 个桶，没必要把整年 1m 都聚合。max(ts) 可以由
  // Parquet row-group 统计直接回答；据此给扫描加下界，DuckDB 再跳过整个 row group。
  const std::string scan_source = " FROM read_parquet(" + path_list_sql(files) +
                                  ", hive_partitioning=true) WHERE 1=1" +
                                  (options.symbol.empty()
                                       ? ""
                                       : " AND symbol = " + sql_literal(options.symbol));
  const auto newest = run_sql(connection, "SELECT max(ts)" + scan_source);
  if (newest.ok() && newest.result->RowCount() > 0 &&
      !newest.result->GetValue(0, 0).IsNull()) {
    const std::int64_t anchor =
        options.before_ns > 0 ? options.before_ns : newest.result->GetValue<std::int64_t>(0, 0);
    const std::int64_t lookback = static_cast<std::int64_t>(
        std::min<std::size_t>(options.limit == 0 ? 1000 : options.limit, 100000));
    const auto window = lookback * (*bucket) * 2;
    if (anchor > 0 && window > 0) {
      const std::int64_t cutoff = anchor > window ? anchor - window : 0;
      where += " AND ts >= " + std::to_string(cutoff);
    }
  }

  const std::string sql =
      "WITH src AS (SELECT ts, close_ts, symbol, open, high, low, close, settlement, volume, "
      "turnover, open_interest FROM read_parquet(" +
      path_list_sql(files) + ", hive_partitioning=true)" + where + "), "
      "grouped AS (SELECT CAST(floor(ts / " + bucket_ns + ") * " + bucket_ns +
      " AS BIGINT) AS ts, arg_max(close_ts, ts) AS close_ts, symbol, "
      "arg_min(open, ts) AS open, max(high) AS high, min(low) AS low, "
      "arg_max(close, ts) AS close, arg_max(settlement, ts) AS settlement, "
      "sum(volume) AS volume, sum(turnover) AS turnover, "
      "arg_max(open_interest, ts) AS open_interest FROM src GROUP BY 1, symbol) "
      "SELECT ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
      "open_interest, CAST(row_number() OVER (ORDER BY ts) - 1 AS INTEGER) AS bar_index "
      "FROM (SELECT * FROM grouped ORDER BY ts DESC LIMIT " +
      std::to_string(options.limit == 0 ? 1000 : options.limit) + ") ORDER BY ts";
  try {
    auto queried = run_sql(connection, sql);
    if (!queried.ok()) {
      return Result<std::vector<BarRow>>::fail(queried.error("多周期聚合查询失败"));
    }
    return Result<std::vector<BarRow>>::ok(rows_from_result(*queried.result));
  } catch (const std::exception& error) {
    return Result<std::vector<BarRow>>::fail(
        make_error(Status::internal_error, std::string{"DuckDB 异常："} + error.what()));
  }
}

}  // namespace qft::storage
