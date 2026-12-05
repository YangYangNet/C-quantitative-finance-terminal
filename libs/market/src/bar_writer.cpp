#include <qft/market/bar_writer.hpp>

#include <duckdb.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>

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

std::string sql_path(const std::filesystem::path& path) { return sql_text(path.generic_string()); }

// part-YYYY-MM-DD.parquet 是 compact 产物。旧实现用 name[7]/name[10] 判横线，
// 但 "part-2026-12-05" 的横线在 [9]/[12]，导致已合并文件被误认成分片。
bool is_compacted_part(const std::string& name) {
  if (name.size() != 23 || name.compare(0, 5, "part-") != 0 ||
      name.compare(15, 8, ".parquet") != 0) {
    return false;
  }
  if (name[9] != '-' || name[12] != '-') return false;
  for (std::size_t i = 5; i < 15; ++i) {
    if (i == 9 || i == 12) continue;
    if (!std::isdigit(static_cast<unsigned char>(name[i]))) return false;
  }
  return true;
}

}  // namespace

Result<CompactStats> compact_live_bars(const std::filesystem::path& data_root,
                                       const std::string& timeframe,
                                       const std::string& exchange) {
  CompactStats stats;
  std::error_code ec;
  const auto base = data_root / "bars" / ("tf=" + timeframe) / ("exchange=" + exchange);
  if (!std::filesystem::is_directory(base, ec)) {
    return Result<CompactStats>::fail(
        Error{qft::core::Status::data_dir_not_writable, "实时分区不存在：" + base.string()});
  }
  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);

  const std::string day_expr =
      "strftime(to_timestamp(CAST(ts AS DOUBLE) / 1000000000.0), '%Y-%m-%d')";
  const std::string columns =
      "ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
      "open_interest, bar_index";

  for (std::filesystem::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_directory(ec)) continue;
    std::vector<std::filesystem::path> inputs;
    std::error_code pec;
    for (std::filesystem::directory_iterator part(it->path(), pec), pend;
         !pec && part != pend; part.increment(pec)) {
      if (!part->is_regular_file(pec)) continue;
      const auto name = part->path().filename().string();
      if (part->path().extension() == ".parquet" && name.compare(0, 5, "part-") == 0 &&
          name.compare(0, 9, ".compact-") != 0) {
        // 已合并文件也是输入：否则同一天后来追加的分片会把旧文件的行整体覆盖掉。
        inputs.push_back(part->path());
      }
    }
    if (inputs.empty()) continue;
    if (inputs.size() == 1 && is_compacted_part(inputs.front().filename().string())) {
      continue;  // 已经是单个按日文件，重复执行不再产生写入
    }

    std::string paths = "[";
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      if (i != 0) paths += ", ";
      paths += sql_path(inputs[i]);
    }
    paths += ']';
    const auto days = connection.Query("SELECT DISTINCT " + day_expr + " AS d FROM read_parquet(" +
                                       paths + ") ORDER BY d");
    if (!days || days->HasError()) {
      return Result<CompactStats>::fail(Error{qft::core::Status::numeric_parse_error,
                                              "扫描实时分区日期失败：" +
                                                  (days ? days->GetError() : std::string{"无结果"})});
    }

    const auto temp_suffix = ".compact-" +
                             std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) +
                             ".tmp.parquet";
    std::vector<std::filesystem::path> produced;
    for (duckdb::idx_t row = 0; row < days->RowCount(); ++row) {
      const auto day = days->GetValue(0, row).ToString();
      const auto output = it->path() / ("part-" + day + ".parquet");
      const auto temp = it->path() / ("part-" + day + temp_suffix);
      std::filesystem::remove(temp, ec);
      // QUALIFY 按 (symbol, ts) 去重：同一根 bar 在多个分片/已合并文件里重复出现时只保留一行。
      // 排序键全字段化，保证重复运行结果稳定。
      std::ostringstream sql;
      sql << "COPY (SELECT " << columns << " FROM read_parquet(" << paths << ") WHERE "
          << day_expr << " = " << sql_text(day)
          << " QUALIFY row_number() OVER (PARTITION BY symbol, ts ORDER BY close_ts DESC, volume "
             "DESC, turnover DESC, open, high, low, close, settlement, open_interest, bar_index) "
             "= 1 ORDER BY ts, symbol) TO "
          << sql_path(temp) << " (FORMAT PARQUET, COMPRESSION ZSTD)";
      const auto written = connection.Query(sql.str());
      if (!written || written->HasError()) {
        std::filesystem::remove(temp, ec);
        return Result<CompactStats>::fail(
            Error{qft::core::Status::data_dir_not_writable,
                  "合并实时 bar 失败：" + (written ? written->GetError() : std::string{"无结果"})});
      }
      const auto counted = connection.Query("SELECT count(*) FROM read_parquet(" +
                                            sql_path(temp) + ")");
      if (counted && !counted->HasError() && counted->RowCount() > 0) {
        stats.rows += static_cast<std::size_t>(counted->GetValue(0, 0).GetValue<std::int64_t>());
      }
      // 先写临时文件再替换，失败时旧文件仍在，不会把数据弄丢。
      std::filesystem::remove(output, ec);
      std::filesystem::rename(temp, output, ec);
      if (ec) {
        return Result<CompactStats>::fail(Error{qft::core::Status::data_dir_not_writable,
                                                "替换按日文件失败：" + output.string()});
      }
      ++stats.output_files;
      produced.push_back(output);
    }
    // 已合并文件本身也在 inputs 里；删输入时必须跳过刚写出的同名输出，
    // 否则会把本次合并结果又删掉（目录变空，回放报"没有可回放的 bars"）。
    for (const auto& input : inputs) {
      if (std::find(produced.begin(), produced.end(), input) != produced.end()) continue;
      std::filesystem::remove(input, ec);
    }
    stats.input_files += inputs.size();
  }
  return Result<CompactStats>::ok(stats);
}

Result<qft::storage::ImportStats> write_live_bars(
    const std::vector<qft::storage::BarRow>& bars, const LiveBarWriteOptions& options) {
  if (bars.empty()) {
    return Result<qft::storage::ImportStats>::ok(qft::storage::ImportStats{});
  }
  std::error_code ec;
  std::filesystem::create_directories(options.staging_parquet.parent_path(), ec);

  std::ostringstream sql;
  sql << "COPY (SELECT * FROM (VALUES ";
  for (std::size_t i = 0; i < bars.size(); ++i) {
    if (i != 0) sql << ", ";
    const auto& b = bars[i];
    sql << '(' << b.ts << ", " << b.close_ts << ", " << sql_text(b.symbol) << ", " << b.open
        << ", " << b.high << ", " << b.low << ", " << b.close << ", " << b.settlement << ", "
        << b.volume << ", " << b.turnover << ", " << b.open_interest << ", " << b.bar_index
        << ')';
  }
  sql << ") AS t(ts, close_ts, symbol, open, high, low, close, settlement, volume, turnover, "
         "open_interest, bar_index)) TO "
      << sql_path(options.staging_parquet) << " (FORMAT PARQUET, COMPRESSION ZSTD)";

  duckdb::DuckDB db(nullptr);
  duckdb::Connection connection(db);
  auto written = connection.Query(sql.str());
  if (!written || written->HasError()) {
    return Result<qft::storage::ImportStats>::fail(
        Error{qft::core::Status::data_dir_not_writable,
              "写实时 bars Parquet 失败：" + (written ? written->GetError() : std::string{"无结果"})});
  }

  qft::storage::ParquetImportOptions import;
  import.parquet_file = options.staging_parquet;
  import.data_root = options.data_root;
  import.timeframe = options.timeframe;
  import.exchange = options.exchange;
  auto result = qft::storage::import_bars_parquet(import);
  std::filesystem::remove(options.staging_parquet, ec);
  return result;
}

}  // namespace qft::market
