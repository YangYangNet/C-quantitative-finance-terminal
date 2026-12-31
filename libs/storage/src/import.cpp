#include "qft/storage/import.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include <duckdb.hpp>

#include "qft/core/decimal.hpp"
#include "qft/core/sha256.hpp"
#include "qft/market/tencent_quote.hpp"

namespace qft::storage {

namespace {

namespace fs = std::filesystem;

core::Error io_err(const std::string& message) {
  return core::make_error(core::Status::io_error, message, __FILE__, __LINE__);
}
core::Error arg_err(const std::string& message) {
  return core::make_error(core::Status::invalid_argument, message, __FILE__, __LINE__);
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string norm_header(const std::string& raw) {
  std::string s = lower(trim(raw));
  std::string out;
  for (char c : s) {
    if (c == ' ' || c == '-' || c == '/') {
      out.push_back('_');
    } else if (c != '\t' && c != '\r' && c != '"') {
      out.push_back(c);
    }
  }
  return out;
}

std::string strip_underscore(std::string s) {
  s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
  return s;
}

const std::map<std::string, std::string>& alias_table() {
  static const std::map<std::string, std::string> kAliases = {
      {"ts", "ts"},
      {"timestamp", "ts"},
      {"datetime", "ts"},
      {"date_time", "ts"},
      {"日期时间", "ts"},
      {"date", "date"},
      {"trade_date", "date"},
      {"日期", "date"},
      {"time", "time"},
      {"时刻", "time"},
      {"symbol", "symbol"},
      {"code", "symbol"},
      {"ts_code", "symbol"},
      {"ticker", "symbol"},
      {"合约", "symbol"},
      {"代码", "symbol"},
      {"股票代码", "symbol"},
      {"last", "last"},
      {"close", "last"},
      {"price", "last"},
      {"last_price", "last"},
      {"收盘", "last"},
      {"收盘价", "last"},
      {"现价", "last"},
      {"最新价", "last"},
      {"prev_close", "prev_close"},
      {"pre_close", "prev_close"},
      {"昨收", "prev_close"},
      {"昨收价", "prev_close"},
      {"open", "open"},
      {"开盘", "open"},
      {"开盘价", "open"},
      {"high", "high"},
      {"最高", "high"},
      {"最高价", "high"},
      {"low", "low"},
      {"最低", "low"},
      {"最低价", "low"},
      {"volume_lots", "volume_lots"},
      {"volume", "volume_lots"},
      {"vol", "volume_lots"},
      {"成交量", "volume_lots"},
      {"turnover", "turnover"},
      {"amount", "turnover"},
      {"成交额", "turnover"},
      {"quality", "quality"},
      {"quality_flags", "quality"},
  };
  return kAliases;
}

// 返回规范化字段名；无法识别返回空串。
std::string canonical_of(const std::string& header) {
  const std::string n = norm_header(header);
  const auto& table = alias_table();
  if (auto it = table.find(n); it != table.end()) return it->second;
  const std::string bare = strip_underscore(n);
  for (const auto& [alias, canon] : table) {
    if (strip_underscore(alias) == bare) return canon;
  }
  return {};
}

std::vector<std::string> split_csv_line(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  bool quoted = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (quoted) {
      if (c == '"') {
        if (i + 1 < line.size() && line[i + 1] == '"') {
          cur.push_back('"');
          ++i;
        } else {
          quoted = false;
        }
      } else {
        cur.push_back(c);
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == ',') {
      out.push_back(trim(cur));
      cur.clear();
    } else if (c != '\r') {
      cur.push_back(c);
    }
  }
  out.push_back(trim(cur));
  return out;
}

std::string read_file_bytes(const fs::path& path, core::Result<std::string>& err_out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    err_out = core::Result<std::string>::fail(io_err("无法读取导入文件: " + path.string()));
    return {};
  }
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return data;
}

bool parse_ts_value(const std::string& raw_ts, const std::string& date_text,
                    const std::string& time_text, core::Timestamp& out, std::string& err) {
  const auto digits_only = [](const std::string& s) {
    std::string d;
    for (char c : s) {
      if (std::isdigit(static_cast<unsigned char>(c))) d.push_back(c);
    }
    return d;
  };
  if (!date_text.empty()) {
    const std::string d = digits_only(date_text);
    std::string t = digits_only(time_text);
    if (d.size() != 8) {
      err = "日期非法: " + date_text;
      return false;
    }
    if (t.empty()) {
      t = "000000";
    } else if (t.size() == 6) {
      // ok
    } else if (t.size() == 4) {
      t += "00";
    } else {
      err = "时间非法: " + time_text;
      return false;
    }
    const auto parsed = market::parse_cst_timestamp(d + t);
    if (!parsed.has_value()) {
      err = "时间戳非法: " + date_text + " " + time_text;
      return false;
    }
    out = *parsed;
    return true;
  }
  const std::string text = trim(raw_ts);
  if (text.empty()) {
    err = "缺少时间戳";
    return false;
  }
  const std::string digits = digits_only(text);
  try {
    if (digits.size() == 14) {
      const auto parsed = market::parse_cst_timestamp(digits);
      if (!parsed.has_value()) {
        err = "时间戳非法: " + text;
        return false;
      }
      out = *parsed;
      return true;
    }
    if (digits.size() == 8) {
      const auto parsed = market::parse_cst_timestamp(digits + "000000");
      if (!parsed.has_value()) {
        err = "日期非法: " + text;
        return false;
      }
      out = *parsed;
      return true;
    }
    // 纯数字按 Unix 纪元启发式：19 位纳秒、13 位毫秒、10 位秒。
    if (digits.size() == 19 || digits.size() == 13 || digits.size() == 10) {
      const long long v = std::stoll(digits);
      if (digits.size() == 19) {
        out = static_cast<core::Timestamp>(v);
      } else if (digits.size() == 13) {
        out = static_cast<core::Timestamp>(v) * 1'000'000LL;
      } else {
        out = static_cast<core::Timestamp>(v) * 1'000'000'000LL;
      }
      return true;
    }
  } catch (const std::exception&) {
  }
  err = "时间戳无法识别: " + text;
  return false;
}

void append_json_string(std::string& out, std::string_view text) {
  out.push_back('"');
  for (const unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += '?';
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

// 逐行解析器：CSV 与通用 Parquet 共用。
class RowProcessor {
 public:
  RowProcessor(const ImportOptions& options, ParquetLake& lake) : opt_(options), lake_(lake) {}

  void set_columns(const std::map<std::string, std::size_t>& cols) { cols_ = cols; }

  void reject(std::size_t line, const std::string& message) {
    ++report_.lines_total;
    ++report_.rejected;
    if (report_.errors.size() < 200) report_.errors.push_back(ImportError{line, message});
  }

  // 返回 true 表示行被接受。
  bool process(const std::vector<std::string>& cells, std::size_t line,
               std::vector<market::Quote>& accepted) {
    ++report_.lines_total;
    auto cell = [&](const std::string& canon) -> std::string {
      const auto it = cols_.find(canon);
      if (it == cols_.end() || it->second >= cells.size()) return {};
      return trim(cells[it->second]);
    };
    const auto fail = [&](const std::string& msg) {
      ++report_.rejected;
      if (report_.errors.size() < 200) report_.errors.push_back(ImportError{line, msg});
      return false;
    };

    const std::string symbol_raw = cell("symbol");
    const std::string symbol = market::normalize_symbol(symbol_raw);
    if (symbol.empty()) return fail("合约代码非法: " + symbol_raw);
    if (opt_.instruments != nullptr && opt_.instruments->find(symbol) == nullptr) {
      return fail("合约元数据缺失: " + symbol);
    }

    core::Timestamp ts = 0;
    std::string ts_err;
    if (!parse_ts_value(cell("ts"), cell("date"), cell("time"), ts, ts_err)) {
      return fail(ts_err);
    }

    auto price = [&](const std::string& name, core::Price fallback, bool& ok) -> core::Price {
      const std::string text = cell(name);
      if (text.empty()) return fallback;
      const auto parsed = core::Decimal::parse(text);
      if (!parsed.has_value()) {
        ok = false;
        return fallback;
      }
      return core::Price{*parsed};
    };
    bool ok = true;
    const std::string last_text = cell("last");
    if (last_text.empty()) return fail("缺少最新价");
    const auto last_parsed = core::Decimal::parse(last_text);
    if (!last_parsed.has_value()) return fail("最新价非法: " + last_text);
    const core::Price last{*last_parsed};
    if (last.v.raw() <= 0) return fail("最新价必须为正: " + last_text);
    const core::Price open = price("open", last, ok);
    const core::Price high = price("high", last, ok);
    const core::Price low = price("low", last, ok);
    const core::Price prev_close = price("prev_close", last, ok);
    if (!ok) return fail("价格字段不是合法定点数");

    std::int64_t volume = 0;
    const std::string vol_text = cell("volume_lots");
    if (!vol_text.empty()) {
      try {
        std::size_t consumed = 0;
        const double v = std::stod(vol_text, &consumed);
        if (consumed != vol_text.size()) return fail("成交量非法: " + vol_text);
        volume = static_cast<std::int64_t>(v);
      } catch (const std::exception&) {
        return fail("成交量非法: " + vol_text);
      }
    }
    core::Money turnover{};
    const std::string turn_text = cell("turnover");
    if (!turn_text.empty()) {
      const auto parsed = core::Decimal::parse(turn_text);
      if (!parsed.has_value()) return fail("成交额非法: " + turn_text);
      turnover = core::Money{*parsed};
    }
    std::uint16_t flags = 0;
    const std::string q_text = cell("quality");
    if (!q_text.empty()) {
      try {
        flags = static_cast<std::uint16_t>(std::stoi(q_text));
      } catch (const std::exception&) {
        return fail("质量标记非法: " + q_text);
      }
    }

    // 质量检查：显式拒绝非法结构，不插值、不改价。
    if (high.v < low.v || high.v < open.v || high.v < last.v || low.v > open.v || low.v > last.v ||
        open.v.raw() <= 0 || high.v.raw() <= 0 || low.v.raw() <= 0 || prev_close.v.raw() <= 0) {
      return fail("OHLC 关系非法（高/低/开/收不一致）");
    }
    if (volume <= 0) flags |= static_cast<std::uint16_t>(market::QualityFlag::zero_volume);

    const auto key = std::make_pair(ts, symbol);
    if (!seen_.insert(key).second) {
      report_.flag_counts["duplicate"]++;
      return fail("重复行情（同一时间与合约）");
    }
    const auto last_it = last_ts_.find(symbol);
    if (last_it != last_ts_.end() && ts < last_it->second) {
      report_.flag_counts["out_of_order"]++;
      return fail("时间乱序（早于上一条同合约行情）");
    }
    last_ts_[symbol] = ts;

    market::Quote q;
    q.ts = ts;
    q.symbol = symbol;
    q.last = last;
    q.prev_close = prev_close;
    q.open = open;
    q.high = high;
    q.low = low;
    q.volume_lots = volume;
    q.turnover = turnover;
    q.quality = flags;

    if (flags & static_cast<std::uint16_t>(market::QualityFlag::anomalous_jump)) {
      report_.flag_counts["anomalous_jump"]++;
    }
    if (flags & static_cast<std::uint16_t>(market::QualityFlag::zero_volume)) {
      report_.flag_counts["zero_volume"]++;
    }
    if (flags & static_cast<std::uint16_t>(market::kSevereFlags)) {
      return fail("质量标记为严重问题，阻止入库: flags=" + std::to_string(flags));
    }

    ++report_.accepted;
    report_.from_ts = report_.accepted == 1 ? ts : std::min(report_.from_ts, ts);
    report_.to_ts = report_.accepted == 1 ? ts : std::max(report_.to_ts, ts);
    accepted.push_back(std::move(q));
    return true;
  }

  void merge(const std::vector<market::Quote>& extra) {
    for (const auto& q : extra) {
      const auto key = std::make_pair(q.ts, q.symbol);
      if (!seen_.insert(key).second) {
        report_.flag_counts["duplicate"]++;
        ++report_.lines_total;
        ++report_.rejected;
        if (report_.errors.size() < 200) {
          report_.errors.push_back(ImportError{report_.lines_total, "重复行情: " + q.symbol});
        }
        continue;
      }
      ++report_.lines_total;
      ++report_.accepted;
      report_.from_ts = report_.accepted == 1 ? q.ts : std::min(report_.from_ts, q.ts);
      report_.to_ts = report_.accepted == 1 ? q.ts : std::max(report_.to_ts, q.ts);
      if (q.volume_lots <= 0) report_.flag_counts["zero_volume"]++;
      if (q.quality & static_cast<std::uint16_t>(market::QualityFlag::anomalous_jump)) {
        report_.flag_counts["anomalous_jump"]++;
      }
      accepted_.push_back(q);
    }
  }

  std::vector<market::Quote>& buffered() { return accepted_; }

  core::VoidResult flush() {
    constexpr std::size_t kBatch = 5000;
    std::size_t offset = 0;
    while (offset < accepted_.size()) {
      const std::size_t count = std::min(kBatch, accepted_.size() - offset);
      std::vector<market::Quote> batch(accepted_.begin() + static_cast<std::ptrdiff_t>(offset),
                                       accepted_.begin() + static_cast<std::ptrdiff_t>(offset + count));
      auto written = lake_.write_quotes(batch);
      if (!written.has_value()) return core::VoidResult::fail(written.error());
      report_.partitions.push_back(written->path);
      offset += count;
    }
    accepted_.clear();
    return core::make_void_ok();
  }

  core::Result<ImportReport> finish(const std::string& source, const std::string& format,
                                    const std::string& sha) {
    report_.source = source;
    report_.format = format;
    report_.file_sha256 = sha;
    for (const auto& q : accepted_) {
      if (std::find(report_.symbols.begin(), report_.symbols.end(), q.symbol) ==
          report_.symbols.end()) {
        report_.symbols.push_back(q.symbol);
      }
    }
    std::sort(report_.symbols.begin(), report_.symbols.end());
    auto flushed = flush();
    if (!flushed.has_value()) return core::Result<ImportReport>::fail(flushed.error());

    if (opt_.write_report) {
      const fs::path dir = opt_.report_dir.empty() ? fs::path(lake_.root()) / "reports"
                                                    : fs::path(opt_.report_dir);
      std::error_code ec;
      fs::create_directories(dir, ec);
      if (ec) {
        return core::Result<ImportReport>::fail(
            io_err("无法创建导入报告目录: " + ec.message()));
      }
      const fs::path report_path = dir / ("import_" + sha.substr(0, 16) + ".json");
      report_.report_path = report_path.generic_string();
      if (!fs::exists(report_path)) {
        std::ofstream out(report_path, std::ios::binary | std::ios::trunc);
        if (!out) {
          return core::Result<ImportReport>::fail(io_err("无法写入导入报告: " +
                                                         report_path.string()));
        }
        const std::string text = import_report_json(report_);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) return core::Result<ImportReport>::fail(io_err("写入导入报告失败"));
      }
    }
    return core::Result<ImportReport>::ok(report_);
  }

 private:
  const ImportOptions& opt_;
  ParquetLake& lake_;
  std::map<std::string, std::size_t> cols_;
  ImportReport report_;
  std::set<std::pair<core::Timestamp, std::string>> seen_;
  std::map<std::string, core::Timestamp> last_ts_;
  std::vector<market::Quote> accepted_;
};

std::map<std::string, std::size_t> build_columns(const std::vector<std::string>& header,
                                                 const ImportOptions& options) {
  std::map<std::string, std::size_t> cols;
  for (std::size_t i = 0; i < header.size(); ++i) {
    const std::string canon = canonical_of(header[i]);
    if (!canon.empty() && cols.find(canon) == cols.end()) cols[canon] = i;
  }
  for (const auto& [canon, source] : options.column_map) {
    const std::string want = norm_header(source);
    bool found = false;
    for (std::size_t i = 0; i < header.size(); ++i) {
      if (norm_header(header[i]) == want || strip_underscore(norm_header(header[i])) ==
                                                strip_underscore(want)) {
        cols[canon] = i;
        found = true;
        break;
      }
    }
    if (!found) cols.erase(canon);
  }
  return cols;
}

bool validate_required(const std::map<std::string, std::size_t>& cols, std::string& err) {
  if (cols.find("symbol") == cols.end()) {
    err = "表头缺少合约列（symbol/code）";
    return false;
  }
  if (cols.find("last") == cols.end()) {
    err = "表头缺少价格列（last/close/price）";
    return false;
  }
  if (cols.find("ts") == cols.end() && cols.find("date") == cols.end()) {
    err = "表头缺少时间列（ts/datetime/date+time）";
    return false;
  }
  return true;
}

}  // namespace

std::string import_report_json(const ImportReport& report) {
  std::string out;
  out += "{\"schema_version\":1,\"source\":";
  append_json_string(out, report.source);
  out += ",\"format\":";
  append_json_string(out, report.format);
  out += ",\"file_sha256\":";
  append_json_string(out, report.file_sha256);
  out += ",\"lines_total\":" + std::to_string(report.lines_total);
  out += ",\"accepted\":" + std::to_string(report.accepted);
  out += ",\"rejected\":" + std::to_string(report.rejected);
  out += ",\"from_ts\":";
  append_json_string(out, std::to_string(report.from_ts));
  out += ",\"to_ts\":";
  append_json_string(out, std::to_string(report.to_ts));
  out += ",\"flag_counts\":{";
  bool first = true;
  for (const auto& [k, v] : report.flag_counts) {
    if (!first) out.push_back(',');
    first = false;
    append_json_string(out, k);
    out += ":" + std::to_string(v);
  }
  out += "},\"symbols\":[";
  for (std::size_t i = 0; i < report.symbols.size(); ++i) {
    if (i != 0) out.push_back(',');
    append_json_string(out, report.symbols[i]);
  }
  out += "],\"partitions\":[";
  for (std::size_t i = 0; i < report.partitions.size(); ++i) {
    if (i != 0) out.push_back(',');
    append_json_string(out, report.partitions[i]);
  }
  out += "],\"errors\":[";
  for (std::size_t i = 0; i < report.errors.size(); ++i) {
    if (i != 0) out.push_back(',');
    out += "{\"line\":" + std::to_string(report.errors[i].line) + ",\"message\":";
    append_json_string(out, report.errors[i].message);
    out.push_back('}');
  }
  out += "]}\n";
  return out;
}

core::Result<ImportReport> import_csv(const std::string& path, ParquetLake& lake,
                                      const ImportOptions& options) {
  core::Result<std::string> read_err =
      core::Result<std::string>::ok(std::string{});
  const std::string content = read_file_bytes(path, read_err);
  if (!read_err.has_value()) {
    return core::Result<ImportReport>::fail(read_err.error());
  }
  std::string text = content;
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
    text.erase(0, 3);
  }
  const std::string sha = core::sha256_hex(content);

  std::istringstream in(text);
  std::string line;
  std::size_t line_no = 0;
  std::vector<std::string> header;
  while (std::getline(in, line)) {
    ++line_no;
    const std::string t = trim(line);
    if (t.empty() || t[0] == '#') continue;
    header = split_csv_line(t);
    break;
  }
  if (header.empty()) {
    return core::Result<ImportReport>::fail(arg_err("CSV 文件为空或缺少表头: " + path));
  }
  const auto cols = build_columns(header, options);
  std::string missing;
  if (!validate_required(cols, missing)) {
    return core::Result<ImportReport>::fail(arg_err(path + " " + missing));
  }

  RowProcessor proc(options, lake);
  proc.set_columns(cols);
  std::vector<market::Quote> accepted;
  while (std::getline(in, line)) {
    ++line_no;
    const std::string t = trim(line);
    if (t.empty() || t[0] == '#') continue;
    const auto cells = split_csv_line(line);
    proc.process(cells, line_no, accepted);
  }
  for (auto& q : accepted) proc.buffered().push_back(std::move(q));
  return proc.finish(path, "csv", sha);
}

core::Result<ImportReport> import_parquet(const std::string& path, ParquetLake& lake,
                                          const ImportOptions& options) {
  core::Result<std::string> read_err = core::Result<std::string>::ok(std::string{});
  const std::string content = read_file_bytes(path, read_err);
  if (!read_err.has_value()) {
    return core::Result<ImportReport>::fail(read_err.error());
  }
  const std::string sha = core::sha256_hex(content);

  try {
    duckdb::DuckDB db(nullptr);
    duckdb::Connection con(db);
    std::string escaped;
    for (char c : path) {
      if (c == '\'') escaped.push_back('\'');
      escaped.push_back(c);
    }
    auto desc = con.Query("DESCRIBE SELECT * FROM read_parquet('" + escaped + "')");
    if (desc->HasError()) {
      return core::Result<ImportReport>::fail(
          arg_err("读取 Parquet 元数据失败: " + desc->GetError()));
    }
    std::vector<std::string> names;
    std::vector<std::string> types;
    for (duckdb::idx_t r = 0; r < desc->RowCount(); ++r) {
      names.push_back(desc->GetValue(0, r).GetValue<std::string>());
      types.push_back(desc->GetValue(1, r).GetValue<std::string>());
    }

    // 快速路径：与数据湖 quotes 分片 schema 完全一致。
    const std::vector<std::string> lake_cols = {"ts",      "symbol",    "last",   "prev_close",
                                                "open",    "high",      "low",    "volume_lots",
                                                "turnover", "quality"};
    bool is_lake_schema = names.size() == lake_cols.size();
    if (is_lake_schema) {
      for (const auto& c : lake_cols) {
        if (std::find(names.begin(), names.end(), c) == names.end()) {
          is_lake_schema = false;
          break;
        }
      }
    }
    if (is_lake_schema) {
      auto res = con.Query("SELECT ts, symbol, last, prev_close, open, high, low, volume_lots, "
                           "turnover, quality FROM read_parquet('" +
                           escaped + "') ORDER BY ts, symbol");
      if (res->HasError()) {
        return core::Result<ImportReport>::fail(
            arg_err("读取 Parquet 失败: " + res->GetError()));
      }
      std::vector<market::Quote> quotes;
      quotes.reserve(static_cast<std::size_t>(res->RowCount()));
      for (duckdb::idx_t r = 0; r < res->RowCount(); ++r) {
        market::Quote q;
        q.ts = res->GetValue<std::int64_t>(0, r);
        q.symbol = res->GetValue(1, r).GetValue<std::string>();
        q.last = core::price_from_raw(res->GetValue<std::int64_t>(2, r));
        q.prev_close = core::price_from_raw(res->GetValue<std::int64_t>(3, r));
        q.open = core::price_from_raw(res->GetValue<std::int64_t>(4, r));
        q.high = core::price_from_raw(res->GetValue<std::int64_t>(5, r));
        q.low = core::price_from_raw(res->GetValue<std::int64_t>(6, r));
        q.volume_lots = res->GetValue<std::int64_t>(7, r);
        q.turnover = core::money_from_raw(res->GetValue<std::int64_t>(8, r));
        q.quality = static_cast<std::uint16_t>(res->GetValue<std::int64_t>(9, r));
        if (options.instruments != nullptr &&
            options.instruments->find(q.symbol) == nullptr) {
          return core::Result<ImportReport>::fail(
              arg_err("合约元数据缺失: " + q.symbol));
        }
        quotes.push_back(std::move(q));
      }
      RowProcessor proc(options, lake);
      proc.merge(quotes);
      return proc.finish(path, "parquet", sha);
    }

    // 通用路径：按表头自动映射，逐列转为字符串后复用行解析器。
    std::map<std::string, std::size_t> cols;
    for (std::size_t i = 0; i < names.size(); ++i) {
      const std::string canon = canonical_of(names[i]);
      if (!canon.empty() && cols.find(canon) == cols.end()) cols[canon] = i;
    }
    for (const auto& [canon, source] : options.column_map) {
      for (std::size_t i = 0; i < names.size(); ++i) {
        if (norm_header(names[i]) == norm_header(source)) {
          cols[canon] = i;
          break;
        }
      }
    }
    std::string missing;
    if (!validate_required(cols, missing)) {
      return core::Result<ImportReport>::fail(arg_err(path + " " + missing));
    }
    // 按列序生成 SELECT 表达式。
    std::vector<std::string> select_exprs;
    std::map<std::size_t, std::string> col_names;
    for (const auto& [canon, idx] : cols) {
      const std::string& type = types[idx];
      const bool numeric = type.find("INT") != std::string::npos ||
                           type.find("DOUBLE") != std::string::npos ||
                           type.find("FLOAT") != std::string::npos ||
                           type.find("DECIMAL") != std::string::npos ||
                           type.find("HUGEINT") != std::string::npos;
      std::string expr;
      const std::string quoted = "\"" + names[idx] + "\"";
      if (numeric && canon != "symbol" && canon != "ts" && canon != "date" && canon != "time") {
        expr = "CAST(CAST(" + quoted + " AS DECIMAL(20,8)) AS VARCHAR)";
      } else {
        expr = "CAST(" + quoted + " AS VARCHAR)";
      }
      col_names[idx] = expr;
    }
    // 按列索引重建列映射。
    std::map<std::string, std::size_t> out_cols;
    for (const auto& [canon, idx] : cols) {
      out_cols[canon] = idx;
    }
    std::string select_list;
    for (std::size_t i = 0; i < names.size(); ++i) {
      if (i != 0) select_list += ", ";
      select_list += (col_names.find(i) == col_names.end()) ? "NULL" : col_names[i];
    }
    auto res = con.Query("SELECT " + select_list + " FROM read_parquet('" + escaped + "')");
    if (res->HasError()) {
      return core::Result<ImportReport>::fail(
          arg_err("读取 Parquet 失败: " + res->GetError()));
    }
    RowProcessor proc(options, lake);
    proc.set_columns(out_cols);
    std::vector<market::Quote> accepted;
    for (duckdb::idx_t r = 0; r < res->RowCount(); ++r) {
      std::vector<std::string> cells(names.size());
      for (std::size_t c = 0; c < names.size(); ++c) {
        if (res->GetValue(c, r).IsNull()) continue;
        cells[c] = res->GetValue(c, r).ToString();
      }
      proc.process(cells, static_cast<std::size_t>(r) + 2, accepted);
    }
    for (auto& q : accepted) proc.buffered().push_back(std::move(q));
    return proc.finish(path, "parquet", sha);
  } catch (const std::exception& e) {
    return core::Result<ImportReport>::fail(
        arg_err(std::string("Parquet 导入异常: ") + e.what()));
  }
}

}  // namespace qft::storage
