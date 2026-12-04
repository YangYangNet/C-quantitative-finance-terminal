#include <qft/core/config.hpp>
#include <qft/core/decimal.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>
#include <qft/engine/engine.hpp>
#include <qft/engine/report.hpp>
#include <qft/storage/bar_store.hpp>
#include <qft/storage/dataset.hpp>
#include <qft/storage/replay_feed.hpp>
#include <qft/storage/reference_data.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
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
            << "                   [--out <equity.csv>] [--report <metrics.json>]\n"
            << "                   [--html <equity.html>]  (双均线 → equity 曲线 + 绩效指标)\n";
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
  if (dataset != "bars") {
    std::cerr << "当前仅支持 --dataset bars\n";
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

  std::int64_t fast = 5;
  std::int64_t slow = 20;
  std::int64_t cash_yuan = 1000000;
  double fee_rate = 0.0;
  if (const auto rc = parse_int_option(option_value(args, "--fast"), fast, "--fast"); rc != 0)
    return rc;
  if (const auto rc = parse_int_option(option_value(args, "--slow"), slow, "--slow"); rc != 0)
    return rc;
  if (const auto rc = parse_int_option(option_value(args, "--cash"), cash_yuan, "--cash"); rc != 0)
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
            << " bars=" << result.bars_processed << " trades=" << metrics.trade_count
            << " initial=" << money(config.initial_cash_raw)
            << " final=" << money(result.final_equity_raw)
            << " total_return=" << metrics.total_return << " cagr=" << metrics.cagr
            << " max_drawdown=" << metrics.max_drawdown
            << " win_rate=" << metrics.win_rate << '\n';
  if (result.arithmetic_saturated) {
    std::cerr << "警告：第 " << result.termination_bar << " 根 ("
              << qft::storage::format_timestamp_ns(result.termination_ts)
              << ") 因定点溢出终止；仅回测了 " << result.bars_processed << " 根，"
              << "结果仅供流程验证，不代表真实收益。请降低 --cash 或缩短区间。\n";
  }
  if (result.invalid_bars > 0) {
    std::cerr << "提示：" << result.invalid_bars << " 根 bar 价格非法(<=0)，未撮合、按上一有效价盯市。\n";
  }

  if (const auto out = option_value(args, "--out")) {
    std::ofstream csv(*out);
    if (!csv) {
      std::cerr << "无法写入 --out: " << *out << '\n';
      return 2;
    }
    csv << "ts,equity,position\n";
    for (const auto& point : result.equity_curve) {
      csv << qft::storage::format_timestamp_ns(point.ts) << ',' << money(point.equity_raw) << ','
          << point.position << '\n';
    }
    std::cout << "equity 曲线已写入 " << *out << " (" << result.equity_curve.size() << " 行)\n";
  }
  if (const auto report = option_value(args, "--report")) {
    if (!qft::engine::write_metrics_json(metrics, *report)) {
      std::cerr << "无法写入 --report: " << *report << '\n';
      return 2;
    }
    std::cout << "绩效报告已写入 " << *report << '\n';
  }
  if (const auto html = option_value(args, "--html")) {
    if (!qft::engine::write_equity_html(result, *html)) {
      std::cerr << "无法写入 --html: " << *html << '\n';
      return 2;
    }
    std::cout << "equity 曲线 HTML 已写入 " << *html << '\n';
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
  if (args[0] == "replay") return run_replay(args);
  if (args[0] == "snapshot") return run_snapshot(args);
  if (args[0] == "export") return run_export(args);
  if (args[0] == "reference") return run_reference(args);
  if (args[0] == "calendar") return run_calendar(args);
  if (args[0] == "action") return run_action(args);
  if (args[0] == "bench") return run_bench(args);
  if (args[0] == "backtest") return run_backtest(args);

  print_usage();
  return 2;
}
