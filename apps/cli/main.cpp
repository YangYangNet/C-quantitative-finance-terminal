#include <qft/core/config.hpp>
#include <qft/core/decimal.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>
#include <qft/engine/engine.hpp>
#include <qft/engine/report.hpp>
#include <qft/market/bar_writer.hpp>
#include <qft/market/tick_recorder.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/dataset.hpp>
#include <qft/storage/replay_feed.hpp>
#include <qft/storage/reference_data.hpp>

#include "optimize_selection.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <unordered_set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr std::string_view kDefaultConfigPath = "config/config.toml";

void print_usage() {
  std::cout << "qft-cli " << qft::core::kVersion << "\n"
            << "用法:\n"
            << "  qft-cli --version\n"
            << "  qft-cli config check [--file <path>]\n"
            << "  qft-cli config init  [--file <path>] [--force]\n"
            << "  qft-cli import csv     --file <csv> --tf <tf> --exchange <X> [--data-dir <dir>]\n"
            << "  qft-cli import parquet --file <parquet> --tf <tf> --exchange <X> [--data-dir <dir>]\n"
            << "  qft-cli verify --dataset bars --tf <tf> [--exchange <X>] [--symbol <S>]\n"
            << "                 [--data-dir <dir>] [--expect-rows <n>] [--from <ts>] [--to <ts>]\n"
            << "  qft-cli verify --dataset ticks --file <parquet> [--symbol <S>]\n"
            << "  qft-cli merge --parts <part-*.parquet> --out <parquet>  (合并中断录制分片)\n"
            << "  qft-cli compact --data-root <数据湖根目录> --tf <tf> [--exchange <X>]\n"
               "                  [--live-root <dir>]  (合并 <root>/live/bars 下按日分片)\n"
            << "                 (把 <dir>/live 下同一天的实时 bar 分片合并为单文件)\n"
            << "  qft-cli replay --dataset bars --tf <tf> [--symbol <S>] [--exchange <X>]\n"
            << "                 [--data-dir <dir>] [--limit <n>]  (默认 5，0 = 全部)\n"
            << "  qft-cli snapshot --data-dir <dir> [--tf <tf>]   (数据集快照 ID)\n"
            << "  qft-cli export --dataset bars --tf <tf> [--symbol <S>] [--exchange <X>]\n"
            << "                 [--data-dir <dir>] --out <file.parquet> [--from <ts>] [--to <ts>]\n"
            << "  qft-cli reference import --kind instruments|calendar|actions --file <csv>\n"
            << "                 [--data-dir <dir>] [--force]  (空表默认拒绝，--force 可清空)\n"
            << "  qft-cli reference show --kind instruments|calendar|actions [--data-dir <dir>]\n"
            << "                 [--exchange <X>] [--symbol <S>]\n"
            << "  qft-cli calendar check --date YYYY-MM-DD [--exchange <X>] [--data-dir <dir>]\n"
            << "                 [--strict]  (日历未覆盖时退出码 3)\n"
            << "  qft-cli action factor --symbol <S> --as-of YYYY-MM-DD [--data-dir <dir>]\n"
            << "  qft-cli bench query --dataset bars --tf <tf> --symbol <S> [--exchange <X>]\n"
            << "  qft-cli bench page  --dataset bars --tf <tf> --symbol <S> [--exchange <X>]\n"
            << "                      [--data-dir <dir>]  (只计时，不打印每行)\n"
            << "  qft-cli backtest --tf <tf> --symbol <S> [--exchange <X>] [--data-dir <dir>]\n"
            << "                   [--fast <n>] [--slow <n>] [--cash <yuan>] [--fee <rate>]\n"
            << "                   [--slippage <bps>] [--step <qty>] [--min-notional <yuan>]\n"
            << "                   [--reserve <ratio>] [--out <equity.csv>]\n"
            << "                   [--trades <trades.csv>] [--report <metrics.json>]\n"
            << "                   [--html <equity.html>]  (信号次根 open 成交 + buy&hold 对比)\n"
            << "                   [--run-dir <dir> | --run-id <id>]\n"
            << "                      (归档到 <dir> 或 runs/<id>/：equity.csv / trades.csv /\n"
            << "                       metrics.json / report.html / manifest.json，含月度收益表)\n"
            << "  qft-cli optimize --tf <tf> --symbol <S> [--exchange <X>] [--data-dir <dir>]\n"
            << "                   --fast <lo-hi> --slow <lo-hi> [--walk] [--folds <n>]\n"
            << "                   [--cash <yuan>] [--fee <rate>] [--slippage <bps>]\n"
            << "                   [--out <optimize.csv>]  (网格搜索 + 样本外结果表)\n";
}

// 未指定返回 nullopt；出现但没有值返回空串（调用方按错误处理）。
std::optional<std::string> option_value(const std::vector<std::string>& args,
                                        std::string_view name,
                                        std::string_view short_name = {}) {
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args[i] == name || (!short_name.empty() && args[i] == short_name)) {
      if (i + 1 >= args.size() || args[i + 1].starts_with("--")) return std::string{};
      return args[i + 1];
    }
  }
  return std::nullopt;
}

std::optional<std::string> option_file(const std::vector<std::string>& args) {
  return option_value(args, "--file", "-f");
}

bool has_flag(const std::vector<std::string>& args, std::string_view flag) {
  return std::find(args.begin(), args.end(), flag) != args.end();
}

int report_error(const qft::core::Error& error) {
  std::cerr << "错误（" << static_cast<int>(error.code) << "）：" << error.message << "\n";
  return 1;
}

std::filesystem::path resolve_data_dir(const std::vector<std::string>& args) {
  if (const auto value = option_value(args, "--data-dir"); value) {
    return std::filesystem::path{*value};
  }
  std::error_code ec;
  if (std::filesystem::exists(kDefaultConfigPath, ec)) {
    const auto config = qft::core::load_config(kDefaultConfigPath);
    if (config) return config->general.data_dir;
  }
  return std::filesystem::path{"data"};
}

// 1e-8 定点整数转人读小数：50000000 -> "0.5"，123456789 -> "1.23456789"。
std::string format_fixed8(std::int64_t value) {
  constexpr std::int64_t kScale = 100000000;
  const bool negative = value < 0;
  const std::uint64_t magnitude = negative
                                      ? static_cast<std::uint64_t>(-(value + 1)) + 1
                                      : static_cast<std::uint64_t>(value);
  std::string out = negative ? "-" : "";
  out += std::to_string(magnitude / static_cast<std::uint64_t>(kScale));
  std::string fraction = std::to_string(magnitude % static_cast<std::uint64_t>(kScale));
  fraction.insert(0, 8 - fraction.size(), '0');  // 定点小数必须补足 8 位再去尾零
  while (fraction.size() > 1 && fraction.back() == '0') fraction.pop_back();
  if (fraction != "0") {
    out.push_back('.');
    out += fraction;
  }
  return out;
}

int parse_int_option(const std::optional<std::string>& text, std::int64_t& out,
                     std::string_view name) {
  if (!text) return 0;
  if (text->empty()) {
    std::cerr << name << " 缺少值\n";
    return 2;
  }
  const auto [end, ec] = std::from_chars(text->data(), text->data() + text->size(), out);
  if (ec != std::errc{} || end != text->data() + text->size()) {
    std::cerr << name << " 应为整数：" << *text << "\n";
    return 2;
  }
  return 0;
}

// 解析 "3-20" 形式的闭区间。
bool parse_range(const std::string& text, std::int64_t& low, std::int64_t& high) {
  const auto dash = text.find('-');
  if (dash == std::string::npos || dash == 0 || dash + 1 == text.size()) return false;
  const auto parse_part = [](std::string_view part, std::int64_t& out) {
    const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), out);
    return ec == std::errc{} && end == part.data() + part.size();
  };
  return parse_part(std::string_view{text}.substr(0, dash), low) &&
         parse_part(std::string_view{text}.substr(dash + 1), high) && low > 0 && high >= low;
}

// manifest 里的字符串只来自命令行参数，做最小 JSON 转义即可。
std::string json_text(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

// 文件内容指纹用 FNV-1a 64（无新增依赖），仅用于归档自检；不冒充 SHA-256。
std::uint64_t fnv1a64_file(const std::filesystem::path& path) {
  std::uint64_t hash = 14695981039346656037ULL;
  std::ifstream in(path, std::ios::binary);
  char buffer[8192];
  while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
    for (std::streamsize i = 0; i < in.gcount(); ++i) {
      hash ^= static_cast<unsigned char>(buffer[i]);
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

// 参数扫描用的切片 Feed：只持有原始 bars 的引用与 [begin,end) 区间，不复制数据。
class SliceFeed {
 public:
  SliceFeed(const std::vector<qft::storage::BarRow>& bars, std::size_t begin, std::size_t end)
      : bars_(bars), cursor_(begin), end_(std::min(end, bars.size())) {}
  bool next(qft::storage::BarRow& out) {
    if (cursor_ >= end_) return false;
    out = bars_[cursor_++];
    return true;
  }

 private:
  const std::vector<qft::storage::BarRow>& bars_;
  std::size_t cursor_ = 0;
  std::size_t end_ = 0;
};

bool load_bars(const qft::storage::ReplayOptions& options,
               std::vector<qft::storage::BarRow>& bars) {
  qft::storage::ReplayFeed feed;
  const auto opened = feed.open(options);
  if (!opened) {
    report_error(opened.error());
    return false;
  }
  bars.clear();
  bars.reserve(feed.size());
  qft::storage::BarRow bar;
  while (true) {
    const auto next = feed.next(bar);
    if (!next) {
      report_error(next.error());
      return false;
    }
    if (!*next) break;
    bars.push_back(bar);
  }
  return true;
}

int parse_slippage_option(const std::optional<std::string>& text, std::int64_t& out) {
  if (!text) return 0;
  const int rc = parse_int_option(text, out, "--slippage");
  if (rc != 0) return rc;
  if (out < 0 || out >= 10000) {
    std::cerr << "--slippage 必须在 [0, 10000) 基点内\n";
    return 2;
  }
  return 0;
}

// 解析 1e-8 定点小数选项（--step 0.0001、--min-notional 10）。
int parse_decimal_option(const std::optional<std::string>& text, std::int64_t& out,
                         std::string_view name, std::int64_t fallback) {
  if (!text) {
    out = fallback;
    return 0;
  }
  if (text->empty()) {
    std::cerr << name << " 缺少值\n";
    return 2;
  }
  const auto parsed = qft::core::Decimal::parse(*text);
  if (!parsed) return report_error(parsed.error());
  if (parsed->raw() <= 0) {
    std::cerr << name << " 必须为正数：" << *text << '\n';
    return 2;
  }
  out = parsed->raw();
  return 0;
}

// 解析 [0, 0.5] 的现金预留比例。
int parse_reserve_option(const std::optional<std::string>& text, double& out) {
  if (!text) {
    out = 0.01;
    return 0;
  }
  try {
    out = std::stod(*text);
  } catch (...) {
    std::cerr << "--reserve 不是合法数字：" << *text << '\n';
    return 2;
  }
  if (!std::isfinite(out) || out < 0.0 || out > 0.5) {
    std::cerr << "--reserve 必须在 [0, 0.5]\n";
    return 2;
  }
  return 0;
}

int run_import_parquet(const std::vector<std::string>& args) {
  const auto file = option_file(args);
  if (!file || file->empty()) {
    std::cerr << "import parquet 需要 --file <parquet>\n";
    return 2;
  }
  qft::storage::ParquetImportOptions options;
  options.parquet_file = *file;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("SHFE");
  if (options.timeframe.empty() || options.exchange.empty()) {
    std::cerr << "--tf 与 --exchange 不能为空\n";
    return 2;
  }
  const auto result = qft::storage::import_bars_parquet(options);
  if (!result) return report_error(result.error());
  std::cout << "导入完成：" << result->rows << " 行，重复跳过 " << result->duplicates
            << " 行，文件 " << result->written.size() << " 个\n";
  for (const auto& path : result->written) {
    std::cout << "  " << path.generic_string() << "\n";
  }
  return 0;
}

int run_import(const std::vector<std::string>& args) {
  if (args.size() < 2 || (args[1] != "csv" && args[1] != "parquet")) {
    std::cerr << "用法：qft-cli import csv|parquet --file <path> [--tf <tf>] [--exchange <X>]\n";
    return 2;
  }
  if (args[1] == "parquet") return run_import_parquet(args);

  const auto file = option_file(args);
  if (!file || file->empty()) {
    std::cerr << "import csv 需要 --file <csv>\n";
    return 2;
  }
  qft::storage::ImportOptions options;
  options.csv_file = *file;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("SHFE");
  if (options.timeframe.empty() || options.exchange.empty()) {
    std::cerr << "--tf 与 --exchange 不能为空\n";
    return 2;
  }

  const auto result = qft::storage::import_bars_csv(options);
  if (!result) return report_error(result.error());
  std::cout << "导入完成：" << result->rows << " 行，重复跳过 " << result->duplicates
            << " 行，文件 " << result->written.size() << " 个\n";
  for (const auto& path : result->written) {
    std::cout << "  " << path.generic_string() << "\n";
  }
  return 0;
}

int run_verify(const std::vector<std::string>& args) {
  const auto dataset = option_value(args, "--dataset").value_or("bars");
  if (dataset == "ticks") {
    const auto file = option_value(args, "--file");
    if (!file || file->empty()) {
      std::cerr << "verify --dataset ticks 需要 --file <parquet>\n";
      return 2;
    }
    const auto result =
        qft::market::verify_ticks(*file, option_value(args, "--symbol").value_or(""));
    if (!result) return report_error(result.error());
    const bool passed = result->ok();
    std::cout << (passed ? "校验通过" : "校验未通过") << "：ticks\n"
              << "  行数：" << result->rows << "\n"
              << "  时间范围：" << qft::storage::format_timestamp_ns(result->min_ts) << " ~ "
              << qft::storage::format_timestamp_ns(result->max_ts) << "\n"
              << "  空值/合约不符：" << result->null_violations << "\n"
              << "  价格非法/买卖交叉：" << result->crossed_violations << "\n"
              << "  回退/乱序 ts：" << result->duplicate_violations << "\n"
              << "  同一毫秒 ts（仅报告）：" << result->duplicate_ts << "\n";
    return passed ? 0 : 1;
  }
  if (dataset != "bars") {
    std::cerr << "仅支持 --dataset bars|ticks\n";
    return 2;
  }
  qft::storage::VerifyOptions options;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("");
  options.symbol = option_value(args, "--symbol").value_or("");

  if (const auto rc = parse_int_option(option_value(args, "--expect-rows"), options.expect_rows,
                                       "--expect-rows");
      rc != 0) {
    return rc;
  }
  for (const auto [name, field] :
       {std::pair<std::string_view, qft::storage::TimestampNs*>{
            "--from", &options.from_ns},
        std::pair<std::string_view, qft::storage::TimestampNs*>{"--to", &options.to_ns}}) {
    const auto text = option_value(args, name);
    if (!text) continue;
    const auto parsed = qft::storage::parse_timestamp_ns(*text);
    if (!parsed) return report_error(parsed.error());
    *field = *parsed;
  }

  const auto result = qft::storage::verify_bars(options);
  if (!result) return report_error(result.error());
  const bool passed = result->ok(options.expect_rows);
  std::cout << (passed ? "校验通过" : "校验未通过") << "：bars/tf=" << options.timeframe << "\n"
            << "  行数：" << result->rows << "\n"
            << "  时间范围：" << qft::storage::format_timestamp_ns(result->min_ts) << " ~ "
            << qft::storage::format_timestamp_ns(result->max_ts) << "\n"
            << "  质量报告（均为异常计数，0 为正常）：\n"
            << "    high < low：" << result->high_low_violations << "\n"
            << "    空值：" << result->null_violations << "\n"
            << "    OHLC 越界：" << result->ohlc_violations << "\n"
            << "    重复 (symbol,ts)：" << result->duplicate_violations << "\n"
            << "    间隔>周期（仅报告，不参与判定）：" << result->gap_violations << "\n";
  return passed ? 0 : 1;
}

int run_merge(const std::vector<std::string>& args) {
  const auto parts = option_value(args, "--parts");
  const auto out = option_value(args, "--out");
  if (!parts || parts->empty() || !out || out->empty()) {
    std::cerr << "merge 需要 --parts <part-*.parquet> --out <parquet>\n";
    return 2;
  }
  const auto result = qft::market::merge_tick_parts(*parts, *out);
  if (!result) return report_error(result.error());
  const auto verified = qft::market::verify_ticks(*out);
  if (!verified) return report_error(verified.error());
  std::cout << "已合并分片到 " << *out << "（" << verified->rows << " 行，回退 ts "
            << verified->duplicate_violations << "）\n";
  return verified->ok() ? 0 : 1;
}

int run_compact(const std::vector<std::string>& args) {
  const auto root = option_value(args, "--data-root");
  const auto tf = option_value(args, "--tf");
  if (!root || root->empty() || !tf || tf->empty()) {
    std::cerr << "compact 需要 --data-root <数据湖根目录> --tf <tf> [--exchange <X>]\n"
                 "（实时分区固定为 <data-root>/live/bars/...）\n";
    return 2;
  }
  const auto exchange = option_value(args, "--exchange").value_or("BINANCE");
  auto live_root = std::filesystem::path(*root) / "live";
  // 常见误用：把 qft-live --bars-root 传进来的又一层 live 补上，变成 live/live。
  if (std::filesystem::path(*root).filename() == "live") {
    live_root = *root;
    std::cerr << "提示：--data-root 应为数据湖根目录；已按 <dir>/live 处理，不再追加 live\n";
  }
  if (const auto explicit_live = option_value(args, "--live-root")) {
    live_root = *explicit_live;
  }
  const auto target = live_root / "bars" / ("tf=" + *tf) / ("exchange=" + exchange);
  std::cout << "compact 目标：" << target.string() << '\n';
  const auto result = qft::market::compact_live_bars(live_root, *tf, exchange);
  if (!result) return report_error(result.error());
  std::cout << "compact 完成：输入 " << result->input_files << " 个文件，输出 "
            << result->output_files << " 个按日文件，" << result->rows << " 行\n";
  return 0;
}

int run_replay(const std::vector<std::string>& args) {
  const auto dataset = option_value(args, "--dataset").value_or("bars");
  if (dataset != "bars") {
    std::cerr << "当前仅支持 --dataset bars\n";
    return 2;
  }
  qft::storage::ReplayOptions options;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("");
  options.symbol = option_value(args, "--symbol").value_or("");
  std::int64_t limit = 5;
  if (const auto rc = parse_int_option(option_value(args, "--limit"), limit, "--limit");
      rc != 0) {
    return rc;
  }
  if (limit < 0) {
    std::cerr << "--limit 不能为负数\n";
    return 2;
  }
  options.limit = static_cast<std::size_t>(limit);

  qft::storage::ReplayFeed feed;
  if (const auto opened = feed.open(options); !opened) return report_error(opened.error());
  std::cout << "回放准备完成：" << feed.size() << " 根 K 线，输出最多 " << options.limit
            << " 根\n";
  qft::storage::BarRow bar;
  std::size_t printed = 0;
  while (true) {
    const auto next = feed.next(bar);
    if (!next) return report_error(next.error());
    if (!*next) break;
    const auto price = [](std::int64_t raw) {
      return qft::core::Decimal::from_raw(raw).to_string(4);
    };
    std::cout << qft::storage::format_timestamp_ns(bar.ts) << ' ' << bar.symbol << " O="
              << price(bar.open) << " H=" << price(bar.high) << " L=" << price(bar.low)
              << " C=" << price(bar.close) << " V=" << bar.volume << '\n';
    ++printed;
  }
  std::cout << "回放结束，实际输出 " << printed << " 根\n";
  return 0;
}

int run_snapshot(const std::vector<std::string>& args) {
  qft::storage::SnapshotOptions options;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("");
  const auto result = qft::storage::make_snapshot(options);
  if (!result) return report_error(result.error());
  std::cout << "snapshot_id=" << result->id << "\n"
            << "行数=" << result->rows << "\n"
            << "文件数=" << result->files.size() << "\n"
            << "schema_version=" << result->schema_version << "\n";
  return 0;
}

int run_export(const std::vector<std::string>& args) {
  const auto out = option_value(args, "--out");
  if (!out || out->empty()) {
    std::cerr << "export 需要 --out <file.parquet>\n";
    return 2;
  }
  qft::storage::ExportOptions options;
  options.data_root = resolve_data_dir(args);
  options.out_file = *out;
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("");
  options.symbol = option_value(args, "--symbol").value_or("");
  for (const auto [name, field] :
       {std::pair<std::string_view, qft::storage::TimestampNs*>{
            "--from", &options.from_ns},
        std::pair<std::string_view, qft::storage::TimestampNs*>{"--to", &options.to_ns}}) {
    const auto text = option_value(args, name);
    if (!text) continue;
    const auto parsed = qft::storage::parse_timestamp_ns(*text);
    if (!parsed) return report_error(parsed.error());
    *field = *parsed;
  }
  const auto result = qft::storage::export_bars(options);
  if (!result) return report_error(result.error());
  std::cout << "导出完成：" << *result << " 行 -> " << options.out_file.generic_string() << "\n";
  return 0;
}

bool parse_reference_kind(const std::string& text, qft::storage::ReferenceKind& kind) {
  if (text == "instruments") {
    kind = qft::storage::ReferenceKind::instruments;
  } else if (text == "calendar" || text == "calendars") {
    kind = qft::storage::ReferenceKind::calendars;
  } else if (text == "actions" || text == "corporate_actions") {
    kind = qft::storage::ReferenceKind::actions;
  } else {
    return false;
  }
  return true;
}

int run_reference(const std::vector<std::string>& args) {
  if (args.size() < 2 || (args[1] != "import" && args[1] != "show")) {
    std::cerr << "用法：qft-cli reference import|show --kind <kind> ...\n";
    return 2;
  }
  const auto kind_text = option_value(args, "--kind");
  if (!kind_text || kind_text->empty()) {
    std::cerr << "reference 需要 --kind instruments|calendar|actions\n";
    return 2;
  }
  qft::storage::ReferenceKind kind{};
  if (!parse_reference_kind(*kind_text, kind)) {
    std::cerr << "未知 --kind：" << *kind_text << "\n";
    return 2;
  }
  const auto data_root = resolve_data_dir(args);

  if (args[1] == "import") {
    const auto file = option_file(args);
    if (!file || file->empty()) {
      std::cerr << "reference import 需要 --file <csv>\n";
      return 2;
    }
    const auto result =
        qft::storage::import_reference_csv(kind, *file, data_root, has_flag(args, "--force"));
    if (!result) return report_error(result.error());
    std::cout << "参考数据已写入：" << qft::storage::reference_file_name(kind) << "\n";
    return 0;
  }

  const auto exchange = option_value(args, "--exchange").value_or("");
  const auto symbol = option_value(args, "--symbol").value_or("");
  switch (kind) {
    case qft::storage::ReferenceKind::instruments: {
      const auto rows = qft::storage::load_instruments(data_root);
      if (!rows) return report_error(rows.error());
      std::cout << "合约 " << rows->size() << " 条\n";
      for (const auto& row : *rows) {
        std::cout << "  " << row.symbol << ' ' << row.exchange << " x" << row.multiplier
                  << " tick=" << format_fixed8(row.tick_size) << " " << row.valid_from << " ~ "
                  << row.valid_to << "\n";
      }
      return 0;
    }
    case qft::storage::ReferenceKind::calendars: {
      const auto rows = qft::storage::load_calendar(data_root, exchange);
      if (!rows) return report_error(rows.error());
      std::size_t trading = 0;
      for (const auto& row : *rows) trading += row.is_trading_day ? 1U : 0U;
      std::cout << "日历 " << rows->size() << " 条，交易日 " << trading << " 条\n";
      return 0;
    }
    case qft::storage::ReferenceKind::actions: {
      const auto rows = qft::storage::load_corporate_actions(data_root, symbol);
      if (!rows) return report_error(rows.error());
      std::cout << "公司行动 " << rows->size() << " 条\n";
      for (const auto& row : *rows) {
        std::cout << "  " << row.symbol << ' ' << row.ex_date << ' ' << row.kind
                  << " value=" << row.value << " ratio=" << row.ratio << "\n";
      }
      return 0;
    }
  }
  return 2;
}

int run_calendar(const std::vector<std::string>& args) {
  if (args.size() < 2 || args[1] != "check") {
    std::cerr << "用法：qft-cli calendar check --date YYYY-MM-DD [--exchange <X>]\n";
    return 2;
  }
  const auto date = option_value(args, "--date");
  if (!date || date->empty()) {
    std::cerr << "calendar check 需要 --date YYYY-MM-DD\n";
    return 2;
  }
  const auto exchange = option_value(args, "--exchange").value_or("SHFE");
  const auto result = qft::storage::calendar_day_status(resolve_data_dir(args), exchange, *date);
  if (!result) return report_error(result.error());
  switch (*result) {
    case qft::storage::CalendarDayStatus::trading:
      std::cout << exchange << ' ' << *date << "：交易日\n";
      return 0;
    case qft::storage::CalendarDayStatus::non_trading:
      std::cout << exchange << ' ' << *date << "：非交易日\n";
      return 0;
    case qft::storage::CalendarDayStatus::not_covered:
      std::cout << exchange << ' ' << *date << "：日历未覆盖（按非交易日处理）\n";
      return has_flag(args, "--strict") ? 3 : 0;
  }
  return 2;
}

int run_action(const std::vector<std::string>& args) {
  if (args.size() < 2 || args[1] != "factor") {
    std::cerr << "用法：qft-cli action factor --symbol <S> --as-of YYYY-MM-DD\n";
    return 2;
  }
  const auto symbol = option_value(args, "--symbol");
  const auto as_of = option_value(args, "--as-of");
  if (!symbol || symbol->empty() || !as_of || as_of->empty()) {
    std::cerr << "action factor 需要 --symbol 与 --as-of YYYY-MM-DD\n";
    return 2;
  }
  const auto result =
      qft::storage::adjustment_info(resolve_data_dir(args), *symbol, *as_of);
  if (!result) return report_error(result.error());
  std::cout << *symbol << " 截至 " << *as_of << "：拆分因子=" << result->split_factor
            << "，累计现金分红=" << result->cash_dividend << "\n";
  return 0;
}

int bench_page(const std::vector<std::string>& args) {
  const auto symbol = option_value(args, "--symbol");
  if (!symbol || symbol->empty()) {
    std::cerr << "bench page 需要 --symbol <S>\n";
    return 2;
  }
  qft::storage::RecentBarsOptions options;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("BINANCE");
  options.symbol = *symbol;
  options.limit = 5000;

  std::unordered_set<qft::storage::TimestampNs> seen;
  std::size_t pages = 0;
  std::size_t total = 0;
  std::size_t duplicates = 0;
  std::size_t order_violations = 0;
  qft::storage::TimestampNs last_before = 0;
  const auto started = std::chrono::steady_clock::now();
  while (pages < 1000) {
    const auto batch = qft::storage::load_recent_bars(options);
    if (!batch) return report_error(batch.error());
    if (batch->empty()) break;
    ++pages;
    for (std::size_t i = 0; i < batch->size(); ++i) {
      const auto ts = (*batch)[i].ts;
      if (i > 0 && ts <= (*batch)[i - 1].ts) ++order_violations;
      if (!seen.insert(ts).second) ++duplicates;
    }
    if (last_before != 0 && batch->back().ts >= last_before) ++order_violations;
    last_before = batch->front().ts;
    total += batch->size();
    options.before_ns = last_before;
  }
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "PAGE symbol=" << *symbol << " tf=" << options.timeframe << " pages=" << pages
            << " rows=" << total << " unique=" << seen.size() << " duplicates=" << duplicates
            << " order_violations=" << order_violations << " elapsed_ms=" << elapsed << '\n';
  return (duplicates == 0 && order_violations == 0) ? 0 : 1;
}

int run_backtest(const std::vector<std::string>& args) {
  qft::storage::ReplayOptions feed_options;
  feed_options.data_root = resolve_data_dir(args);
  feed_options.timeframe = option_value(args, "--tf").value_or("1m");
  feed_options.exchange = option_value(args, "--exchange").value_or("");
  feed_options.symbol = option_value(args, "--symbol").value_or("");
  if (feed_options.symbol.empty()) {
    std::cerr << "backtest 需要 --symbol\n";
    return 2;
  }

  const auto run_dir_arg = option_value(args, "--run-dir");
  const auto run_id_arg = option_value(args, "--run-id");
  if (run_dir_arg && run_id_arg) {
    std::cerr << "--run-dir 与 --run-id 不能同时使用\n";
    return 2;
  }
  if (run_id_arg) {
    const bool safe = !run_id_arg->empty() && run_id_arg->find("..") == std::string::npos &&
                      std::all_of(run_id_arg->begin(), run_id_arg->end(), [](char c) {
                        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' ||
                               c == '_' || c == '.';
                      });
    if (!safe) {
      std::cerr << "--run-id 只允许字母、数字、'-'、'_'、'.'，且不能含 '..'\n";
      return 2;
    }
  }
  const bool archive_run = run_dir_arg || run_id_arg;
  if (archive_run && (option_value(args, "--out") || option_value(args, "--trades") ||
                      option_value(args, "--report") || option_value(args, "--html"))) {
    std::cerr << "归档模式（--run-dir/--run-id）不能与 --out/--trades/--report/--html 混用\n";
    return 2;
  }

  std::int64_t fast = 5;
  std::int64_t slow = 20;
  std::int64_t cash_yuan = 1000000;
  std::int64_t slippage_bps = 0;
  double fee_rate = 0.0;
  if (const auto rc = parse_int_option(option_value(args, "--fast"), fast, "--fast"); rc != 0)
    return rc;
  if (const auto rc = parse_int_option(option_value(args, "--slow"), slow, "--slow"); rc != 0)
    return rc;
  if (const auto rc = parse_int_option(option_value(args, "--cash"), cash_yuan, "--cash"); rc != 0)
    return rc;
  if (const auto rc = parse_slippage_option(option_value(args, "--slippage"), slippage_bps);
      rc != 0)
    return rc;
  std::int64_t step_raw = 0, min_notional_raw = 0;
  double reserve = 0.01;
  if (const auto rc = parse_decimal_option(option_value(args, "--step"), step_raw, "--step", 10000);
      rc != 0)
    return rc;
  if (const auto rc = parse_decimal_option(option_value(args, "--min-notional"), min_notional_raw,
                                           "--min-notional",
                                           10 * qft::core::Decimal::kScale);
      rc != 0)
    return rc;
  if (const auto rc = parse_reserve_option(option_value(args, "--reserve"), reserve); rc != 0)
    return rc;
  if (fast <= 0 || slow <= 0 || fast > slow) {
    std::cerr << "--fast/--slow 必须是正整数且 --fast <= --slow\n";
    return 2;
  }
  if (cash_yuan <= 0) {
    std::cerr << "--cash 必须为正整数（元）\n";
    return 2;
  }
  if (const auto fee = option_value(args, "--fee")) {
    try {
      fee_rate = std::stod(*fee);
    } catch (...) {
      std::cerr << "--fee 不是合法数字: " << *fee << '\n';
      return 2;
    }
    if (fee_rate < 0.0 || fee_rate >= 1.0) {
      std::cerr << "--fee 必须在 [0, 1)\n";
      return 2;
    }
  }

  qft::engine::BacktestConfig config;
  config.initial_cash_raw = qft::core::saturated_mul(cash_yuan, qft::core::Decimal::kScale);
  config.fee_rate = fee_rate;
  config.slippage_bps = slippage_bps;
  config.quantity_step_raw = step_raw;
  config.min_notional_raw = min_notional_raw;
  config.cash_reserve_ratio = reserve;

  qft::storage::ReplayFeed feed;
  if (const auto opened = feed.open(feed_options); !opened) return report_error(opened.error());
  if (feed.size() == 0) {
    std::cerr << "没有可回测的 K 线\n";
    return 2;
  }
  qft::engine::MaCrossStrategy strategy(static_cast<std::size_t>(fast),
                                        static_cast<std::size_t>(slow));
  const auto result = qft::engine::run_backtest(feed, strategy, config);
  const auto money = [](std::int64_t raw) {
    return qft::core::Decimal::from_raw(raw).to_string(2);
  };

  const auto metrics = qft::engine::compute_metrics(result, config.initial_cash_raw);
  std::cout << "BACKTEST symbol=" << feed_options.symbol << " tf=" << feed_options.timeframe
            << " bars=" << result.bars_processed << " closed_trades=" << metrics.trade_count
            << " initial=" << money(config.initial_cash_raw)
            << " final=" << money(result.final_equity_raw)
            << " total_return=" << metrics.total_return
            << " cagr=" << (metrics.cagr_available ? std::to_string(metrics.cagr)
                                                    : std::string("null(early_termination)"))
            << " max_drawdown=" << metrics.max_drawdown
            << " win_rate=" << metrics.win_rate
            << " slippage_bps=" << slippage_bps
            << " lookahead_violations=" << result.lookahead_violations
            << " expired_orders=" << result.expired_orders
            << " ended_reason=" << qft::cli::end_reason_name(result.ended_reason) << '\n';
  if (!metrics.cagr_available) {
    std::cerr << "提示：回测提前终止，cagr 写 null（原因：arithmetic_saturated/lookahead/"
              << "insufficient_cash），不用 0 冒充年化收益。\n";
  }
  if (result.expired_orders > 0) {
    std::cerr << "挂单撤销 " << result.expired_orders << " 张：其中资金不足 "
              << result.expired_insufficient_cash << " 张、开盘价非法 "
              << result.expired_invalid_price << " 张、已有持仓 "
              << result.expired_already_held << " 张。\n";
  }
  if (result.ended_reason == qft::engine::EndReason::LookaheadViolation) {
    std::cerr << "错误：第 " << result.termination_bar << " 根 ("
              << qft::storage::format_timestamp_ns(result.termination_ts)
              << ") 成交时间未严格晚于信号时间（未来函数），"
              << "结果无效（lookahead_violation），与算术溢出无关。\n";
    return 1;
  }
  if (result.arithmetic_saturated) {
    std::cerr << "警告：第 " << result.termination_bar << " 根 ("
              << qft::storage::format_timestamp_ns(result.termination_ts)
              << ") 因定点溢出终止；仅回测了 " << result.bars_processed << " 根，"
              << "结果仅供流程验证，不代表真实收益。请降低 --cash 或缩短区间。\n";
  }
  if (result.ended_reason == qft::engine::EndReason::InsufficientCash) {
    std::cerr << "警告：第 " << result.termination_bar << " 根 ("
              << qft::storage::format_timestamp_ns(result.termination_ts)
              << ") 现金低于 --min-notional 或可买数量不足 --step，"
              << "继续回测只会逐根空转，已显式终止；样本不覆盖完整区间。"
              << "可减小 --min-notional / --step 或增加 --cash。\n";
  }
  if (result.invalid_bars > 0) {
    std::cerr << "提示：" << result.invalid_bars << " 根 bar 价格非法(<=0)，未撮合、按上一有效价盯市。\n";
  }

  std::optional<std::string> out_path = option_value(args, "--out");
  std::optional<std::string> trades_path = option_value(args, "--trades");
  std::optional<std::string> report_path = option_value(args, "--report");
  std::optional<std::string> html_path = option_value(args, "--html");
  std::optional<std::filesystem::path> archive_dir;
  if (archive_run) {
    archive_dir = run_dir_arg ? std::filesystem::path(*run_dir_arg)
                              : std::filesystem::path("runs") / *run_id_arg;
    std::error_code ec;
    std::filesystem::create_directories(*archive_dir, ec);
    if (ec || !std::filesystem::is_directory(*archive_dir)) {
      std::cerr << "无法创建归档目录: " << archive_dir->string() << ' ' << ec.message() << '\n';
      return 2;
    }
    out_path = (*archive_dir / "equity.csv").string();
    trades_path = (*archive_dir / "trades.csv").string();
    report_path = (*archive_dir / "metrics.json").string();
    html_path = (*archive_dir / "report.html").string();
  }

  if (out_path) {
    std::ofstream csv(*out_path);
    if (!csv) {
      std::cerr << "无法写入 equity: " << *out_path << '\n';
      return 2;
    }
    csv << "ts,equity,position\n";  // position 为小数数量（1e-8 定点转人读）
    for (const auto& point : result.equity_curve) {
      csv << qft::storage::format_timestamp_ns(point.ts) << ',' << money(point.equity_raw) << ','
          << qft::core::Decimal::from_raw(point.position_raw).to_string(8) << '\n';
    }
    std::cout << "equity 曲线已写入 " << *out_path << " (" << result.equity_curve.size()
              << " 行)\n";
  }
  if (trades_path) {
    if (!qft::engine::write_trades_csv(result, *trades_path)) {
      std::cerr << "无法写入 trades: " << *trades_path << '\n';
      return 2;
    }
    std::cout << "交易明细已写入 " << *trades_path << " (" << result.trades.size() << " 行)\n";
  }
  if (report_path) {
    if (!qft::engine::write_metrics_json(metrics, *report_path)) {
      std::cerr << "无法写入 metrics: " << *report_path << '\n';
      return 2;
    }
    std::cout << "绩效报告已写入 " << *report_path << '\n';
  }
  if (html_path) {
    if (!qft::engine::write_equity_html(result, *html_path)) {
      std::cerr << "无法写入 HTML: " << *html_path << '\n';
      return 2;
    }
    std::cout << "equity 报告（含月度收益表）已写入 " << *html_path << '\n';
  }

  if (archive_dir) {
    const std::string run_id = run_id_arg ? *run_id_arg : archive_dir->filename().string();
    const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::vector<std::pair<std::string, std::filesystem::path>> files = {
        {"equity.csv", out_path ? std::filesystem::path(*out_path) : std::filesystem::path{}},
        {"trades.csv", trades_path ? std::filesystem::path(*trades_path) : std::filesystem::path{}},
        {"metrics.json", report_path ? std::filesystem::path(*report_path) : std::filesystem::path{}},
        {"report.html", html_path ? std::filesystem::path(*html_path) : std::filesystem::path{}}};
    std::ofstream mf(*archive_dir / "manifest.json", std::ios::binary);
    if (!mf) {
      std::cerr << "无法写入 manifest.json\n";
      return 2;
    }
    mf << "{\n  \"schema_version\": 1,\n"
       << "  \"run_id\": \"" << json_text(run_id) << "\",\n"
       << "  \"created_at\": \"" << qft::storage::format_timestamp_ns(now_ns) << "\",\n"
       << "  \"symbol\": \"" << json_text(feed_options.symbol) << "\",\n"
       << "  \"timeframe\": \"" << json_text(feed_options.timeframe) << "\",\n"
       << "  \"exchange\": \"" << json_text(feed_options.exchange) << "\",\n"
       << "  \"fast\": " << fast << ",\n  \"slow\": " << slow << ",\n"
       << "  \"cash\": " << cash_yuan << ",\n"
       << "  \"fee_rate\": " << fee_rate << ",\n"
       << "  \"slippage_bps\": " << slippage_bps << ",\n"
       << "  \"bars_processed\": " << result.bars_processed << ",\n"
       << "  \"ended_reason\": \"" << qft::cli::end_reason_name(result.ended_reason) << "\",\n"
       << "  \"files\": [\n";
    bool first = true;
    for (const auto& [name, path] : files) {
      if (path.empty() || !std::filesystem::exists(path)) continue;
      if (!first) mf << ",\n";
      first = false;
      mf << "    {\"name\": \"" << name << "\", \"size_bytes\": " << std::filesystem::file_size(path)
         << ", \"fnv1a64\": \"" << std::hex << fnv1a64_file(path) << std::dec << "\"}";
    }
    mf << "\n  ]\n}\n";
    if (!mf) {
      std::cerr << "manifest.json 写入失败\n";
      return 2;
    }
    std::cout << "回测归档已写入 " << archive_dir->string() << " (manifest.json)\n";
  }
  return 0;
}

struct OptimizeFold {
  std::size_t train_bars = 0;
  std::size_t test_begin = 0;
  std::size_t test_end = 0;
  std::string train_from, train_to, oos_from, oos_to;  // 起止时间，便于看出窗口确实变了
  std::int64_t fast = 0;
  std::int64_t slow = 0;
  double train_return = 0.0;
  double train_drawdown = 0.0;
  double score = 0.0;
  double oos_return = 0.0;
  double oos_drawdown = 0.0;
  double oos_fee_ratio = 0.0;
  int oos_trades = 0;
  qft::engine::EndReason ended_reason = qft::engine::EndReason::EndOfFeed;  // 训练集最优组合
  std::size_t train_bars_processed = 0;
  qft::engine::EndReason oos_ended_reason = qft::engine::EndReason::EndOfFeed;
  std::size_t oos_bars_processed = 0;
  std::size_t bankrupt_combos = 0;  // 训练窗内因资金不足终止的组合数
  std::size_t min_bankrupt_bar = 0;
  std::size_t max_bankrupt_bar = 0;
  std::vector<qft::cli::OptimizeCandidate> candidates;  // 全部候选（含破产），供诊断表用
};

int run_optimize(const std::vector<std::string>& args) {
  qft::storage::ReplayOptions feed_options;
  feed_options.data_root = resolve_data_dir(args);
  feed_options.timeframe = option_value(args, "--tf").value_or("1m");
  feed_options.exchange = option_value(args, "--exchange").value_or("");
  feed_options.symbol = option_value(args, "--symbol").value_or("");
  if (feed_options.symbol.empty()) {
    std::cerr << "optimize 需要 --symbol\n";
    return 2;
  }

  const auto fast_text = option_value(args, "--fast");
  const auto slow_text = option_value(args, "--slow");
  if (!fast_text || !slow_text) {
    std::cerr << "optimize 需要 --fast <lo-hi> 与 --slow <lo-hi>\n";
    return 2;
  }
  std::int64_t fast_low = 0, fast_high = 0, slow_low = 0, slow_high = 0;
  if (!parse_range(*fast_text, fast_low, fast_high) ||
      !parse_range(*slow_text, slow_low, slow_high)) {
    std::cerr << "--fast/--slow 应为正整数字闭区间，例如 3-20\n";
    return 2;
  }

  std::int64_t cash_yuan = 1000000;
  std::int64_t slippage_bps = 0;
  std::int64_t folds = 2;
  double fee_rate = 0.0;
  if (const auto rc = parse_int_option(option_value(args, "--cash"), cash_yuan, "--cash"); rc != 0)
    return rc;
  if (const auto rc = parse_slippage_option(option_value(args, "--slippage"), slippage_bps);
      rc != 0)
    return rc;
  std::int64_t step_raw = 0, min_notional_raw = 0;
  double reserve = 0.01;
  if (const auto rc = parse_decimal_option(option_value(args, "--step"), step_raw, "--step", 10000);
      rc != 0)
    return rc;
  if (const auto rc = parse_decimal_option(option_value(args, "--min-notional"), min_notional_raw,
                                           "--min-notional",
                                           10 * qft::core::Decimal::kScale);
      rc != 0)
    return rc;
  if (const auto rc = parse_reserve_option(option_value(args, "--reserve"), reserve); rc != 0)
    return rc;
  if (const auto rc = parse_int_option(option_value(args, "--folds"), folds, "--folds"); rc != 0)
    return rc;
  if (cash_yuan <= 0 || folds < 1 || folds > 20) {
    std::cerr << "--cash 必须为正整数；--folds 必须在 [1, 20]\n";
    return 2;
  }
  if (const auto fee = option_value(args, "--fee")) {
    try {
      fee_rate = std::stod(*fee);
    } catch (...) {
      std::cerr << "--fee 不是合法数字: " << *fee << '\n';
      return 2;
    }
    if (fee_rate < 0.0 || fee_rate >= 1.0) {
      std::cerr << "--fee 必须在 [0, 1)\n";
      return 2;
    }
  }

  std::vector<qft::storage::BarRow> bars;
  if (!load_bars(feed_options, bars)) return 1;
  if (bars.empty()) {
    std::cerr << "没有可优化的 K 线\n";
    return 2;
  }

  std::vector<std::pair<std::int64_t, std::int64_t>> combos;
  for (std::int64_t fast = fast_low; fast <= fast_high; ++fast) {
    for (std::int64_t slow = slow_low; slow <= slow_high; ++slow) {
      // fast==slow 永不产生金叉/死叉（零笔交易、score=0），会 pretending 成
      // "最优"，必须用严格小于排除这种退化组合。
      if (fast < slow) combos.emplace_back(fast, slow);
    }
  }
  if (combos.empty()) {
    std::cerr << "参数区间内没有 --fast < --slow 的组合\n";
    return 2;
  }

  const bool walk = has_flag(args, "--walk");
  const std::size_t n = bars.size();
  std::vector<OptimizeFold> splits;
  if (walk) {
    const std::size_t fold_count = static_cast<std::size_t>(folds);
    const std::size_t segments = fold_count + 1;
    for (std::size_t k = 1; k <= fold_count; ++k) {
      const std::size_t train_end = n * k / segments;
      const std::size_t test_begin = train_end;
      const std::size_t test_end = k == fold_count ? n : n * (k + 1) / segments;
      if (train_end > 0 && test_begin < test_end) {
        splits.push_back(OptimizeFold{.train_bars = train_end,
                                      .test_begin = test_begin,
                                      .test_end = test_end});
      }
    }
  } else {
    const std::size_t train_end = n * 7 / 10;
    splits.push_back(
        OptimizeFold{.train_bars = train_end, .test_begin = train_end, .test_end = n});
  }
  if (splits.empty()) {
    std::cerr << "数据太短，无法构造样本外切分\n";
    return 2;
  }
  for (auto& split : splits) {
    const auto ts = [&](std::size_t i) {
      return qft::storage::format_timestamp_ns(bars[std::min(i, bars.size() - 1)].ts);
    };
    split.train_from = ts(0);
    split.train_to = ts(split.train_bars - 1);
    split.oos_from = ts(split.test_begin);
    split.oos_to = ts(split.test_end - 1);
  }

  const std::int64_t initial_cash = qft::core::saturated_mul(cash_yuan, qft::core::Decimal::kScale);
  auto make_config = [&]() {
    qft::engine::BacktestConfig config;
    config.initial_cash_raw = initial_cash;
    config.fee_rate = fee_rate;
    config.slippage_bps = slippage_bps;
    config.quantity_step_raw = step_raw;
    config.min_notional_raw = min_notional_raw;
    config.cash_reserve_ratio = reserve;
    return config;
  };
  const auto ret_of = [&](const qft::engine::BacktestSummary& s) {
    return static_cast<double>(s.final_equity_raw) / static_cast<double>(initial_cash) - 1.0;
  };

  for (std::size_t fold_index = 0; fold_index < splits.size(); ++fold_index) {
    auto& split = splits[fold_index];
    std::size_t hard_errors = 0;
    for (const auto& [fast, slow] : combos) {
      qft::engine::MaCrossStrategy strategy(static_cast<std::size_t>(fast),
                                            static_cast<std::size_t>(slow));
      SliceFeed train_feed(bars, 0, split.train_bars);
      const auto summary =
          qft::engine::run_backtest_summary(train_feed, strategy, make_config());
      // 溢出/未来函数是结果不可信；资金不足是策略在真实成本下破产的有效观测。
      if (summary.lookahead_violations > 0 ||
          qft::cli::is_hard_error(summary.ended_reason)) {
        ++hard_errors;
        continue;
      }
      const double ret = ret_of(summary);
      qft::cli::OptimizeCandidate candidate{
          .fast = fast,
          .slow = slow,
          .ret = ret,
          .drawdown = summary.max_drawdown,
          .score = ret - summary.max_drawdown,  // 目标：净收益 - 回撤
          .ended_reason = summary.ended_reason,
          .bars_processed = summary.bars_processed,
          .termination_bar = summary.termination_bar};
      if (qft::cli::is_bankrupt(candidate)) {
        ++split.bankrupt_combos;
        if (split.min_bankrupt_bar == 0 || candidate.termination_bar < split.min_bankrupt_bar) {
          split.min_bankrupt_bar = candidate.termination_bar;
        }
        split.max_bankrupt_bar = std::max(split.max_bankrupt_bar, candidate.termination_bar);
      }
      split.candidates.push_back(candidate);
    }
    if (split.candidates.empty()) {
      std::cerr << "训练区间内没有可用参数组合：" << combos.size() << " 组中 " << hard_errors
                << " 组因定点溢出或未来函数被淘汰\n";
      return 2;
    }
    std::sort(split.candidates.begin(), split.candidates.end(), qft::cli::prefer_candidate);
    const auto& best = split.candidates.front();
    split.fast = best.fast;
    split.slow = best.slow;
    split.train_return = best.ret;
    split.train_drawdown = best.drawdown;
    split.score = best.score;
    split.ended_reason = best.ended_reason;
    split.train_bars_processed = best.bars_processed;

    if (split.bankrupt_combos == split.candidates.size()) {
      std::cerr << "诊断：第 " << (fold_index + 1) << " 折训练窗 "
                << split.bankrupt_combos << "/" << split.candidates.size()
                << " 组均以 insufficient_cash 终止（第 " << split.min_bankrupt_bar << "~"
                << split.max_bankrupt_bar << " 根）；这是真实成本下的策略破产结论，"
                << "已保留并排在候选表末尾。建议降低换手或费率。\n";
    }
    qft::engine::MaCrossStrategy best_strategy(static_cast<std::size_t>(split.fast),
                                               static_cast<std::size_t>(split.slow));
    SliceFeed test_feed(bars, split.test_begin, split.test_end);
    const auto oos = qft::engine::run_backtest_summary(test_feed, best_strategy, make_config());
    split.oos_return = ret_of(oos);
    split.oos_drawdown = oos.max_drawdown;
    split.oos_fee_ratio = static_cast<double>(oos.total_fee_raw) / static_cast<double>(initial_cash);
    split.oos_trades = static_cast<int>(oos.trade_count);
    split.oos_ended_reason = oos.ended_reason;
    split.oos_bars_processed = oos.bars_processed;
    if (oos.lookahead_violations > 0) {
      std::cerr << "错误：样本外发现 " << oos.lookahead_violations << " 次未来函数违规\n";
      return 1;
    }
  }

  std::cout << "OPTIMIZE symbol=" << feed_options.symbol << " tf=" << feed_options.timeframe
            << " bars=" << n << " combos=" << combos.size()
            << " mode=" << (walk ? "walk-forward" : "single-split")
            << " objective=total_return-max_drawdown\n";
  std::cout << std::fixed << std::setprecision(4);
  const auto date_of = [](const std::string& iso) { return iso.substr(0, 10); };
  std::cout << std::left << std::setw(6) << "fold" << std::setw(10) << "train" << std::setw(10)
            << "oobars" << std::setw(7) << "fast" << std::setw(7) << "slow" << std::setw(11)
            << "train_ret" << std::setw(11) << "train_dd" << std::setw(20) << "ended_reason"
            << std::setw(16) << "bars_processed" << std::setw(11) << "oos_ret"
            << std::setw(11) << "oos_dd" << std::setw(12) << "oos_trades" << std::setw(11)
            << "oos_fee" << std::setw(20) << "oos_ended_reason" << std::setw(18)
            << "oos_bars" << std::setw(23) << "train_window" << std::setw(23) << "oos_window"
            << '\n';
  for (std::size_t i = 0; i < splits.size(); ++i) {
    const auto& s = splits[i];
    const std::string train_window = date_of(s.train_from) + "~" + date_of(s.train_to);
    const std::string oos_window = date_of(s.oos_from) + "~" + date_of(s.oos_to);
    std::cout << std::left << std::setw(6) << (i + 1) << std::setw(10) << s.train_bars
              << std::setw(10) << (s.test_end - s.test_begin) << std::setw(7) << s.fast
              << std::setw(7) << s.slow << std::setw(11) << s.train_return
              << std::setw(11) << s.train_drawdown << std::setw(20)
              << qft::cli::end_reason_name(s.ended_reason) << std::setw(16)
              << s.train_bars_processed << std::setw(11) << s.oos_return
              << std::setw(11) << s.oos_drawdown << std::setw(12) << s.oos_trades
              << std::setw(11) << s.oos_fee_ratio << std::setw(20)
              << qft::cli::end_reason_name(s.oos_ended_reason) << std::setw(18)
              << s.oos_bars_processed << std::setw(23) << train_window << std::setw(23)
              << oos_window << '\n';
  }

  // 全部候选都破产时仍给一张逐组合诊断表，避免用户以为工具坏了。
  for (std::size_t i = 0; i < splits.size(); ++i) {
    const auto& s = splits[i];
    if (s.bankrupt_combos != s.candidates.size()) continue;
    std::cout << "\n诊断表：第 " << (i + 1) << " 折训练窗全部组合破产（按存活根数排序）\n"
              << std::left << std::setw(7) << "fast" << std::setw(7) << "slow"
              << std::setw(12) << "train_ret" << std::setw(12) << "train_dd"
              << std::setw(20) << "ended_reason" << std::setw(16) << "bars_processed" << '\n';
    for (const auto& c : s.candidates) {
      std::cout << std::left << std::setw(7) << c.fast << std::setw(7) << c.slow
                << std::setw(12) << c.ret << std::setw(12) << c.drawdown
                << std::setw(20) << qft::cli::end_reason_name(c.ended_reason)
                << std::setw(16) << c.bars_processed << '\n';
    }
  }

  if (const auto out = option_value(args, "--out")) {
    std::ofstream csv(*out);
    if (!csv) {
      std::cerr << "无法写入 --out: " << *out << '\n';
      return 2;
    }
    csv << "fold,train_bars,oos_bars,fast,slow,train_return,train_drawdown,ended_reason,"
           "bars_processed,oos_return,oos_drawdown,oos_trades,oos_fee_ratio,"
           "oos_ended_reason,oos_bars_processed,train_from,train_to,oos_from,oos_to\n";
    for (std::size_t i = 0; i < splits.size(); ++i) {
      const auto& s = splits[i];
      csv << (i + 1) << ',' << s.train_bars << ',' << (s.test_end - s.test_begin) << ','
          << s.fast << ',' << s.slow << ',' << s.train_return << ',' << s.train_drawdown << ','
          << qft::cli::end_reason_name(s.ended_reason) << ',' << s.train_bars_processed << ','
          << s.oos_return << ',' << s.oos_drawdown << ',' << s.oos_trades << ','
          << s.oos_fee_ratio << ',' << qft::cli::end_reason_name(s.oos_ended_reason) << ','
          << s.oos_bars_processed << ',' << s.train_from << ',' << s.train_to << ','
          << s.oos_from << ',' << s.oos_to << '\n';
    }
    std::cout << "样本外结果表已写入 " << *out << '\n';
  }
  return 0;
}

int run_bench(const std::vector<std::string>& args) {
  if (args.size() >= 2 && args[1] == "page") return bench_page(args);
  if (args.size() < 2 || args[1] != "query") {
    std::cerr << "用法：qft-cli bench query|page --dataset bars --tf <tf> --symbol <S>\n";
    return 2;
  }
  const auto symbol = option_value(args, "--symbol");
  if (!symbol || symbol->empty()) {
    std::cerr << "bench query 需要 --symbol <S>\n";
    return 2;
  }
  qft::storage::ReplayOptions options;
  options.data_root = resolve_data_dir(args);
  options.timeframe = option_value(args, "--tf").value_or("1m");
  options.exchange = option_value(args, "--exchange").value_or("BINANCE");
  options.symbol = *symbol;
  options.limit = 0;

  qft::storage::CountBarsOptions count_options;
  count_options.data_root = options.data_root;
  count_options.timeframe = options.timeframe;
  count_options.exchange = options.exchange;
  count_options.symbol = options.symbol;

  auto started = std::chrono::steady_clock::now();
  auto counted = qft::storage::count_bars(count_options);
  const auto scan_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  if (!counted) return report_error(counted.error());

  started = std::chrono::steady_clock::now();
  qft::storage::ReplayFeed feed;
  const auto opened = feed.open(options);
  const auto replay_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
  if (!opened) return report_error(opened.error());
  std::cout << "QUERY " << options.symbol << ' ' << options.timeframe << " rows=" << feed.size()
            << " scan_ms=" << scan_ms << " replay_ms=" << replay_ms << '\n';
  return 0;
}

int run_config(const std::vector<std::string>& args) {
  if (args.size() < 2) {
    print_usage();
    return 2;
  }
  const auto file_option = option_file(args);
  if (file_option && file_option->empty()) {
    std::cerr << "--file 缺少路径\n";
    return 2;
  }
  const auto path = file_option.value_or(std::string{kDefaultConfigPath});
  if (args[1] == "init") {
    const bool force = has_flag(args, "--force");
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && !force) {
      std::cerr << "配置已存在：" << path << "。如确需覆盖，请加 --force。\n";
      return 1;
    }
    std::filesystem::create_directories(std::filesystem::path{path}.parent_path(), ec);
    if (ec) {
      std::cerr << "无法创建目录 " << std::filesystem::path{path}.parent_path().string() << "\n";
      return 1;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      std::cerr << "无法写入 " << path << "\n";
      return 1;
    }
    out << qft::core::default_config_toml();
    std::cout << "已生成 " << path << "\n";
    return 0;
  }
  if (args[1] == "check") {
    const auto result = qft::core::load_config(path);
    if (result) {
      std::cout << "配置有效：" << path << "\n";
      return 0;
    }
    return report_error(result.error());
  }
  return 2;
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::vector<std::string> args(argv + 1, argv + argc);

  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    print_usage();
    return 0;
  }
  if (args[0] == "--version" || args[0] == "-v") {
    std::cout << "qft-cli " << qft::core::kVersion << " (" << qft::core::kBuildLabel << ")\n";
    return 0;
  }
  if (args[0] == "config") return run_config(args);
  if (args[0] == "import") return run_import(args);
  if (args[0] == "verify") return run_verify(args);
  if (args[0] == "merge") return run_merge(args);
  if (args[0] == "compact") return run_compact(args);
  if (args[0] == "replay") return run_replay(args);
  if (args[0] == "snapshot") return run_snapshot(args);
  if (args[0] == "export") return run_export(args);
  if (args[0] == "reference") return run_reference(args);
  if (args[0] == "calendar") return run_calendar(args);
  if (args[0] == "action") return run_action(args);
  if (args[0] == "bench") return run_bench(args);
  if (args[0] == "backtest") return run_backtest(args);
  if (args[0] == "optimize") return run_optimize(args);

  print_usage();
  return 2;
}
