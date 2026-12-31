#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "qft/archive/archive.hpp"
#include "qft/core/config.hpp"
#include "qft/core/log.hpp"
#include "qft/market/history.hpp"
#include "qft/market/http_feed.hpp"
#include "qft/market/instrument.hpp"
#include "qft/market/tencent_quote.hpp"
#include "qft/storage/import.hpp"
#include "qft/storage/lake.hpp"
#include "qft/strategy/sandbox.hpp"
#include "qft/strategy/strategy.hpp"

namespace {

struct Options {
  std::string mode;
  std::vector<std::string> symbols{"sh600519", "sz000001"};
  std::string file;
  std::string lake;
  std::string record_lake;
  std::string config{"config/config.toml"};
  std::string candidate;
  std::string model{"ma_cross"};
  std::map<std::string, std::string> params;
  std::int64_t seconds{0};
  std::int64_t interval_ms{3000};
  std::string cash{"10000000.00"};
  std::string min_fee{"0.00"};
  std::int64_t slippage_bps{2};
  std::int64_t fee_bps{3};
  std::int64_t max_volume_ratio_bps{0};
  std::string pricing{"next_quote"};
  bool enforce_rules{false};
  bool no_lot_size{false};
  bool no_t1{false};
  bool no_price_limit{false};
  std::string scenarios{"0,1,2,4"};
  std::int64_t timer_ms{0};
  std::string timeframe{"m1"};
  std::string archive_dir;
  std::string experiment;
  std::string decision;
  std::string instruments{"config/instruments.csv"};
  std::string holidays{"config/holidays.csv"};
  std::string report_dir;
  std::string out;
  std::map<std::string, std::string> mapping;
  std::string symbol;
  int limit{320};
};

std::string trim(std::string text) {
  const auto not_space = [](unsigned char c) { return c != ' ' && c != '\t' && c != '\r'; };
  while (!text.empty() && !not_space(static_cast<unsigned char>(text.front()))) {
    text.erase(text.begin());
  }
  while (!text.empty() && !not_space(static_cast<unsigned char>(text.back()))) {
    text.pop_back();
  }
  return text;
}

bool parse_i64(const std::string& text, std::int64_t& out) {
  try {
    std::size_t consumed = 0;
    const long long value = std::stoll(text, &consumed);
    if (consumed != text.size()) return false;
    out = static_cast<std::int64_t>(value);
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

bool apply_candidate(const std::string& path, Options& opt) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    std::cerr << "无法读取候选模型文件: " << path << "\n";
    return false;
  }
  std::string line;
  std::size_t line_no = 0;
  while (std::getline(in, line)) {
    ++line_no;
    line = trim(line);
    if (line.empty() || line.front() == '#') continue;
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) {
      std::cerr << "候选模型文件第 " << line_no << " 行缺少 '='\n";
      return false;
    }
    const std::string key = trim(line.substr(0, eq));
    std::string value = trim(line.substr(eq + 1));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      value = value.substr(1, value.size() - 2);
    }
    if (key.empty() || value.empty()) {
      std::cerr << "候选模型文件第 " << line_no << " 行内容不完整\n";
      return false;
    }
    if (key == "model") {
      opt.model = value;
    } else {
      opt.params[key] = value;
    }
  }
  return true;
}

bool parse_args(int argc, char** argv, Options& opt) {
  if (argc < 2) return false;
  opt.mode = argv[1];
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    const auto next = [&]() -> std::string {
      if (i + 1 >= argc) return {};
      return argv[++i];
    };
    if (arg == "--symbols") {
      const std::string raw = next();
      opt.symbols.clear();
      std::string cur;
      for (const char c : raw) {
        if (c == ',') {
          if (!cur.empty()) opt.symbols.push_back(cur);
          cur.clear();
        } else {
          cur.push_back(c);
        }
      }
      if (!cur.empty()) opt.symbols.push_back(cur);
    } else if (arg == "--file") {
      opt.file = next();
    } else if (arg == "--lake") {
      opt.lake = next();
    } else if (arg == "--record-lake") {
      opt.record_lake = next();
    } else if (arg == "--archive-dir") {
      opt.archive_dir = next();
    } else if (arg == "--candidate") {
      if (!apply_candidate(next(), opt)) return false;
    } else if (arg == "--config") {
      opt.config = next();
    } else if (arg == "--model") {
      opt.model = next();
    } else if (arg == "--fast") {
      opt.params["fast"] = next();
    } else if (arg == "--slow") {
      opt.params["slow"] = next();
    } else if (arg == "--lots") {
      opt.params["lots"] = next();
    } else if (arg == "--seconds") {
      if (!parse_i64(next(), opt.seconds)) return false;
    } else if (arg == "--interval-ms") {
      if (!parse_i64(next(), opt.interval_ms)) return false;
    } else if (arg == "--cash") {
      opt.cash = next();
    } else if (arg == "--min-fee") {
      opt.min_fee = next();
    } else if (arg == "--slippage-bps") {
      if (!parse_i64(next(), opt.slippage_bps)) return false;
    } else if (arg == "--fee-bps") {
      if (!parse_i64(next(), opt.fee_bps)) return false;
    } else if (arg == "--timeframe") {
      opt.timeframe = next();
    } else if (arg == "--experiment") {
      opt.experiment = next();
    } else if (arg == "--decision") {
      opt.decision = next();
    } else if (arg == "--max-volume-ratio-bps") {
      if (!parse_i64(next(), opt.max_volume_ratio_bps)) return false;
    } else if (arg == "--pricing") {
      opt.pricing = next();
    } else if (arg == "--enforce-rules") {
      opt.enforce_rules = true;
    } else if (arg == "--no-lot-size") {
      opt.no_lot_size = true;
    } else if (arg == "--no-t1") {
      opt.no_t1 = true;
    } else if (arg == "--no-price-limit") {
      opt.no_price_limit = true;
    } else if (arg == "--scenarios") {
      opt.scenarios = next();
    } else if (arg == "--timer-ms") {
      if (!parse_i64(next(), opt.timer_ms)) return false;
    } else if (arg == "--instruments") {
      opt.instruments = next();
    } else if (arg == "--holidays") {
      opt.holidays = next();
    } else if (arg == "--report-dir") {
      opt.report_dir = next();
    } else if (arg == "--out") {
      opt.out = next();
    } else if (arg == "--symbol") {
      opt.symbol = next();
    } else if (arg == "--limit") {
      std::int64_t value = 0;
      if (!parse_i64(next(), value) || value <= 0) return false;
      opt.limit = static_cast<int>(value);
    } else if (arg == "--mapping") {
      const std::string raw = next();
      const std::size_t eq = raw.find('=');
      if (eq == std::string::npos || eq == 0 || eq + 1 >= raw.size()) {
        std::cerr << "非法 --mapping（需要 字段=源表头）: " << raw << "\n";
        return false;
      }
      opt.mapping[raw.substr(0, eq)] = raw.substr(eq + 1);
    } else {
      std::cerr << "未知参数: " << arg << "\n";
      return false;
    }
  }
  return opt.mode == "snapshot" || opt.mode == "sandbox" || opt.mode == "cost-scenarios" ||
         opt.mode == "decision" || opt.mode == "experiment" || opt.mode == "import" ||
         opt.mode == "instruments" || opt.mode == "export" || opt.mode == "backup" ||
         opt.mode == "history";
}

bool parse_timeframe(const std::string& text, qft::market::Timeframe& out) {
  if (text == "m1") {
    out = qft::market::Timeframe::m1;
  } else if (text == "m5") {
    out = qft::market::Timeframe::m5;
  } else if (text == "m15") {
    out = qft::market::Timeframe::m15;
  } else if (text == "h1") {
    out = qft::market::Timeframe::h1;
  } else if (text == "d1") {
    out = qft::market::Timeframe::d1;
  } else {
    return false;
  }
  return true;
}

bool parse_pricing(const std::string& text, qft::engine::FillPricing& out) {
  if (text == "next_quote") {
    out = qft::engine::FillPricing::next_quote;
  } else if (text == "next_bar_open") {
    out = qft::engine::FillPricing::next_bar_open;
  } else if (text == "limit") {
    out = qft::engine::FillPricing::limit;
  } else {
    return false;
  }
  return true;
}

std::string format_ts(std::int64_t ts_ns) {
  const std::time_t seconds = static_cast<std::time_t>(ts_ns / 1'000'000'000LL) + 8 * 3600;
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &seconds);
#else
  gmtime_r(&seconds, &tm);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
  return buf;
}

std::string read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

qft::core::Result<std::vector<qft::market::Quote>> load_file_quotes(const std::string& path) {
  if (path.empty()) {
    return qft::core::Result<std::vector<qft::market::Quote>>::fail(
        qft::core::make_error(qft::core::Status::invalid_argument, "缺少 --file 路径", __FILE__,
                              __LINE__));
  }
  return qft::market::parse_tencent_quotes(read_file(path));
}

void print_quotes(const std::vector<qft::market::Quote>& quotes) {
  for (const auto& q : quotes) {
    std::cout << "[" << format_ts(q.ts) << "] 快照 " << q.symbol
              << " 现价=" << qft::core::to_string(q.last)
              << " 昨收=" << qft::core::to_string(q.prev_close)
              << " 开盘=" << qft::core::to_string(q.open)
              << " 最高=" << qft::core::to_string(q.high)
              << " 最低=" << qft::core::to_string(q.low)
              << " 成交量(手)=" << q.volume_lots
              << " 成交额=" << qft::core::to_string(q.turnover);
    if (q.quality != 0) std::cout << " 质量标记=" << q.quality;
    std::cout << "\n";
  }
}

struct ReportState {
  std::size_t decisions{0};
  std::size_t fills{0};
  std::size_t samples{0};
  std::size_t rejections{0};
  std::size_t flags{0};
};

void report_events(const qft::strategy::RunResult& res, ReportState& seen) {
  for (; seen.flags < res.flagged_quotes.size(); ++seen.flags) {
    const auto& q = res.flagged_quotes[seen.flags];
    std::cout << "[" << format_ts(q.ts) << "] 质量标记 " << q.symbol << " flags=" << q.quality
              << "（已披露，不交易不聚合）\n";
  }
  for (; seen.decisions < res.decisions.size(); ++seen.decisions) {
    const auto& d = res.decisions[seen.decisions];
    std::cout << "[" << format_ts(d.ts) << "] 决策 " << d.decision_id << " "
              << qft::engine::to_string(d.action) << " " << d.symbol << " x" << d.qty
              << " 模型=" << d.model_version << " 原因=" << d.reason << "\n";
  }
  for (; seen.fills < res.fills.size(); ++seen.fills) {
    const auto& f = res.fills[seen.fills];
    std::cout << "[" << format_ts(f.ts) << "] 成交 " << f.decision_id << " "
              << qft::engine::to_string(f.action) << " " << f.symbol << " x" << f.qty
              << " @" << qft::core::to_string(f.price)
              << " 费用=" << qft::core::to_string(f.fee, 4)
              << " 盈亏=" << qft::core::to_string(f.realized_pnl) << "\n";
  }
  for (; seen.samples < res.samples.size(); ++seen.samples) {
    const auto& s = res.samples[seen.samples];
    std::cout << "[" << format_ts(s.ts) << "] 抛出样本 " << s.sample_id << " 来源=" << s.decision_id
              << " " << s.symbol << " x" << s.qty << " @" << qft::core::to_string(s.fill_price)
              << " 已实现=" << qft::core::to_string(s.realized_pnl)
              << " 假设(滑点bp/手续费bp)=" << s.assumptions.slippage_bps << "/"
              << s.assumptions.fee_bps << " 原因=" << s.reason << "\n";
  }
  for (; seen.rejections < res.rejections.size(); ++seen.rejections) {
    const auto& r = res.rejections[seen.rejections];
    std::cout << "拒绝 " << r.decision_id << " " << r.reason << "\n";
  }
}

int run_snapshot(const Options& opt) {
  qft::core::Result<std::vector<qft::market::Quote>> quotes =
      qft::core::Result<std::vector<qft::market::Quote>>::fail(
          qft::core::make_error(qft::core::Status::invalid_argument, "未指定行情源", __FILE__,
                                __LINE__));
  if (!opt.file.empty()) {
    quotes = load_file_quotes(opt.file);
  } else if (!opt.lake.empty()) {
    qft::storage::ParquetLake lake(opt.lake);
    quotes = lake.read_quotes();
  } else {
    auto fetched = qft::market::fetch_tencent_quotes(opt.symbols);
    if (!fetched.has_value()) {
      quotes = qft::core::Result<std::vector<qft::market::Quote>>::fail(fetched.error());
    } else {
      quotes = qft::core::Result<std::vector<qft::market::Quote>>::ok(std::move(fetched->quotes));
    }
  }
  if (!quotes.has_value()) {
    std::cerr << "获取行情失败: " << quotes.error().message << "\n";
    return 2;
  }
  print_quotes(*quotes);
  return 0;
}

std::map<std::string, std::string> canonical_params(const qft::strategy::Strategy& strategy,
                                                    const qft::strategy::ParamSet& params) {
  std::map<std::string, std::string> out;
  for (const auto& spec : strategy.schema().specs()) {
    if (!params.contains(spec.name)) continue;
    switch (spec.type) {
      case qft::strategy::ParamType::integer:
        out.emplace(spec.name, std::to_string(params.integer(spec.name)));
        break;
      case qft::strategy::ParamType::decimal:
        out.emplace(spec.name, params.decimal(spec.name).to_string(8));
        break;
      case qft::strategy::ParamType::boolean:
        out.emplace(spec.name, params.boolean(spec.name) ? "true" : "false");
        break;
      case qft::strategy::ParamType::text:
        out.emplace(spec.name, params.text(spec.name));
        break;
    }
  }
  return out;
}

int run_decision(const Options& opt, const std::string& data_root) {
  const std::string root = opt.archive_dir.empty() ? data_root : opt.archive_dir;
  if (opt.experiment.empty() || opt.decision.empty()) {
    std::cerr << "用法: qft-cli decision --archive-dir <根> --experiment <id> --decision <id>\n";
    return 2;
  }
  qft::archive::ExperimentArchive archive(root);
  auto json = archive.decision_json(opt.experiment, opt.decision);
  if (!json.has_value()) {
    std::cerr << "读取决策失败: " << json.error().message << "\n";
    return 2;
  }
  std::cout << *json;
  return 0;
}

int run_experiment(const Options& opt, const std::string& data_root) {
  const std::string root = opt.archive_dir.empty() ? data_root : opt.archive_dir;
  if (opt.experiment.empty()) {
    std::cerr << "用法: qft-cli experiment --archive-dir <根> --experiment <id>\n";
    return 2;
  }
  qft::archive::ExperimentArchive archive(root);
  auto json = archive.experiment_json(opt.experiment);
  if (!json.has_value()) {
    std::cerr << "读取实验档案失败: " << json.error().message << "\n";
    return 2;
  }
  std::cout << *json;
  return 0;
}

int run_history(const Options& opt) {
  const std::string raw = opt.symbol.empty()
                              ? (opt.symbols.empty() ? std::string("sh600519") : opt.symbols.front())
                              : opt.symbol;
  const std::string sym = qft::market::normalize_symbol(raw);
  if (sym.empty()) {
    std::cerr << "非法合约代码: " << raw << "\n";
    return 2;
  }
  qft::market::Timeframe tf{};
  if (!parse_timeframe(opt.timeframe, tf)) {
    std::cerr << "非法周期: " << opt.timeframe << "\n";
    return 2;
  }
  const int limit = opt.limit > 0 ? opt.limit : 320;
  auto bars = qft::market::fetch_tencent_history(sym, tf, limit);
  if (!bars.has_value()) {
    std::cerr << "历史 K 线拉取失败: " << bars.error().message << "\n";
    return 2;
  }
  std::cout << "历史 K 线 " << sym << " 周期=" << qft::market::timeframe_code(tf)
            << " 根数=" << bars->size() << "（仅已封口 Bar）\n";
  const std::size_t show = std::min<std::size_t>(bars->size(), 10);
  for (std::size_t i = bars->size() - show; i < bars->size(); ++i) {
    const auto& b = (*bars)[i];
    std::cout << "[" << format_ts(b.ts) << "] " << b.symbol << " 开=" << qft::core::to_string(b.open)
              << " 高=" << qft::core::to_string(b.high) << " 低=" << qft::core::to_string(b.low)
              << " 收=" << qft::core::to_string(b.close) << " 量=" << b.volume_lots << " 手\n";
  }
  return 0;
}

int run_import(const Options& opt) {
  if (opt.file.empty() || opt.lake.empty()) {
    std::cerr << "用法: qft-cli import --file <csv|parquet> --lake <湖目录> [--mapping 字段=表头]"
                 " [--report-dir <目录>] [--instruments <合约表>]\n";
    return 2;
  }
  auto registry = qft::market::InstrumentRegistry::load_csv(opt.instruments);
  if (!registry.has_value()) {
    std::cerr << "合约元数据加载失败: " << registry.error().message << "\n";
    return 2;
  }
  qft::storage::ParquetLake lake(opt.lake);
  const auto pruned = lake.prune_incomplete();
  if (pruned > 0) std::cout << "清理中断临时分片: " << pruned << "\n";

  qft::storage::ImportOptions io;
  io.column_map = opt.mapping;
  io.report_dir = opt.report_dir;
  io.instruments = &(*registry);

  std::string lower_path = opt.file;
  for (char& c : lower_path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  const bool is_parquet = lower_path.size() >= 8 &&
                          lower_path.compare(lower_path.size() - 8, 8, ".parquet") == 0;
  auto report = is_parquet ? qft::storage::import_parquet(opt.file, lake, io)
                           : qft::storage::import_csv(opt.file, lake, io);
  if (!report.has_value()) {
    std::cerr << "导入失败: " << report.error().message << "\n";
    return 2;
  }
  std::cout << qft::storage::import_report_json(*report);
  std::cout << "导入完成 接受=" << report->accepted << " 拒绝=" << report->rejected
            << " 分片=" << report->partitions.size() << " 报告=" << report->report_path << "\n";
  return report->rejected > 0 && report->accepted == 0 ? 1 : 0;
}

int run_instruments(const Options& opt) {
  auto registry = qft::market::InstrumentRegistry::load_csv(opt.instruments);
  if (!registry.has_value()) {
    std::cerr << "合约元数据加载失败: " << registry.error().message << "\n";
    return 2;
  }
  auto calendar = qft::market::TradingCalendar::load_csv(opt.holidays);
  if (!calendar.has_value()) {
    std::cerr << "交易日历加载失败: " << calendar.error().message << "\n";
    return 2;
  }
  if (!opt.symbol.empty()) {
    auto found = registry->require(qft::market::normalize_symbol(opt.symbol));
    if (!found.has_value()) {
      std::cerr << found.error().message << "\n";
      return 1;
    }
    std::cout << "合约 " << found->code << " 交易所=" << found->exchange
              << " 名称=" << found->name << " 品种=" << found->product
              << " 行业=" << (found->industry.empty() ? "-" : found->industry)
              << " 市值(亿)="
              << (found->market_cap_yi > 0.0
                      ? std::to_string(static_cast<long long>(found->market_cap_yi + 0.5))
                      : std::string("-"))
              << " 乘数=" << found->multiplier
              << " 最小变动=" << qft::core::to_string(found->tick_size, 2)
              << " 每手=" << found->lot_size << " 时段数=" << found->sessions.size() << "\n";
    return 0;
  }
  for (const auto& [code, inst] : registry->all()) {
    std::cout << code << " " << inst.exchange << " " << inst.name << " " << inst.product
              << " 行业=" << (inst.industry.empty() ? "-" : inst.industry)
              << " 市值(亿)="
              << (inst.market_cap_yi > 0.0
                      ? std::to_string(static_cast<long long>(inst.market_cap_yi + 0.5))
                      : std::string("-"))
              << " tick=" << qft::core::to_string(inst.tick_size, 2) << " lot=" << inst.lot_size
              << " sessions=" << inst.sessions.size() << "\n";
  }
  return 0;
}

int run_export(const Options& opt, const std::string& data_root) {
  const std::string root = opt.archive_dir.empty() ? data_root : opt.archive_dir;
  if (opt.experiment.empty() || opt.out.empty()) {
    std::cerr << "用法: qft-cli export --archive-dir <根> --experiment <id> --out <目录>\n";
    return 2;
  }
  qft::archive::ExperimentArchive archive(root);
  auto exported = archive.export_experiment(opt.experiment, opt.out);
  if (!exported.has_value()) {
    std::cerr << "导出失败: " << exported.error().message << "\n";
    return 2;
  }
  std::cout << "已导出实验档案: " << *exported << "\n";
  return 0;
}

int run_backup(const Options& opt, const std::string& data_root) {
  const std::string root = opt.archive_dir.empty() ? data_root : opt.archive_dir;
  if (opt.out.empty()) {
    std::cerr << "用法: qft-cli backup --archive-dir <根> --out <目录>\n";
    return 2;
  }
  qft::archive::ExperimentArchive archive(root);
  auto backed = archive.backup(opt.out);
  if (!backed.has_value()) {
    std::cerr << "备份失败: " << backed.error().message << "\n";
    return 2;
  }
  std::cout << "备份完成: " << opt.out << "/experiments 新增文件=" << *backed << "\n";
  return 0;
}

int run_sandbox(const Options& opt, const std::string& data_root) {
  qft::strategy::register_builtin_strategies();
  auto strategy = qft::strategy::StrategyRegistry::instance().create(opt.model);
  if (!strategy) {
    std::cerr << "未知模型: " << opt.model << "\n";
    return 2;
  }
  const auto cash = qft::core::Decimal::parse(opt.cash);
  if (!cash.has_value()) {
    std::cerr << "非法初始资金: " << opt.cash << "\n";
    return 2;
  }
  const auto min_fee = qft::core::Decimal::parse(opt.min_fee);
  if (!min_fee.has_value()) {
    std::cerr << "非法最小手续费: " << opt.min_fee << "\n";
    return 2;
  }
  qft::market::Timeframe timeframe{};
  if (!parse_timeframe(opt.timeframe, timeframe)) {
    std::cerr << "非法周期: " << opt.timeframe << "\n";
    return 2;
  }
  qft::engine::FillPricing pricing{};
  if (!parse_pricing(opt.pricing, pricing)) {
    std::cerr << "非法成交价规则: " << opt.pricing << "\n";
    return 2;
  }
  if (opt.max_volume_ratio_bps < 0 || opt.timer_ms < 0) {
    std::cerr << "成交量占比上限与定时间隔不能为负\n";
    return 2;
  }
  auto registry = qft::market::InstrumentRegistry::load_csv(opt.instruments);
  if (!registry.has_value()) {
    std::cerr << "合约元数据加载失败: " << registry.error().message << "\n";
    return 2;
  }
  auto calendar = qft::market::TradingCalendar::load_csv(opt.holidays);
  if (!calendar.has_value()) {
    std::cerr << "交易日历加载失败: " << calendar.error().message << "\n";
    return 2;
  }
  for (const auto& sym : opt.symbols) {
    auto inst = registry->require(qft::market::normalize_symbol(sym));
    if (!inst.has_value()) {
      std::cerr << "启动决策失败: " << inst.error().message << "\n";
      return 2;
    }
  }
  const auto params = strategy->schema().validate(opt.params);
  if (!params.has_value()) {
    std::cerr << "参数校验失败: " << params.error().message << "\n";
    return 2;
  }

  qft::strategy::RunConfig cfg;
  cfg.initial_cash = qft::core::Money{*cash};
  cfg.assumptions.slippage_bps = opt.slippage_bps;
  cfg.assumptions.fee_bps = opt.fee_bps;
  cfg.assumptions.min_fee = qft::core::Money{*min_fee};
  cfg.assumptions.max_volume_ratio_bps = opt.max_volume_ratio_bps;
  cfg.assumptions.pricing = pricing;
  cfg.assumptions.rules.enforce_lot_size = opt.enforce_rules && !opt.no_lot_size;
  cfg.assumptions.rules.lot_size = 100;
  cfg.assumptions.rules.t_plus_one = opt.enforce_rules && !opt.no_t1;
  cfg.assumptions.rules.price_limit = opt.enforce_rules && !opt.no_price_limit;
  cfg.timeframe = timeframe;
  cfg.timer_interval_ns = opt.timer_ms * 1'000'000LL;

  qft::strategy::SandboxRunner runner(cfg, *strategy, *params);
  if (auto started = runner.start(); !started.has_value()) {
    std::cerr << "启动失败: " << started.error().message << "\n";
    return 2;
  }

  ReportState seen;
  std::vector<qft::market::Quote> all_quotes;
  std::string lake_fingerprint;
  std::unique_ptr<qft::storage::ParquetLake> recorder;
  if (!opt.record_lake.empty()) {
    recorder = std::make_unique<qft::storage::ParquetLake>(opt.record_lake);
    const auto pruned = recorder->prune_incomplete();
    if (pruned > 0) std::cout << "录制湖清理中断临时分片: " << pruned << "\n";
  }

  const auto record_batch = [&](const std::vector<qft::market::Quote>& batch) -> bool {
    if (!recorder) return true;
    auto written = recorder->write_quotes(batch);
    if (!written.has_value()) {
      std::cerr << "录制写入数据湖失败: " << written.error().message << "\n";
      return false;
    }
    return true;
  };

  if (!opt.lake.empty()) {
    qft::storage::ParquetLake lake(opt.lake);
    auto loaded = lake.read_quotes();
    if (!loaded.has_value()) {
      std::cerr << "读取数据湖失败: " << loaded.error().message << "\n";
      return 2;
    }
    auto snap = lake.snapshot();
    if (!snap.has_value()) {
      std::cerr << "读取数据湖快照失败: " << snap.error().message << "\n";
      return 2;
    }
    lake_fingerprint = snap->fingerprint;
    all_quotes = *loaded;
    if (!record_batch(all_quotes)) return 2;
    for (const auto& q : all_quotes) {
      if (auto r = runner.on_quote(q); !r.has_value()) {
        std::cerr << "处理行情失败: " << r.error().message << "\n";
        return 2;
      }
      report_events(runner.result(), seen);
    }
  } else if (!opt.file.empty()) {
    auto loaded = load_file_quotes(opt.file);
    if (!loaded.has_value()) {
      std::cerr << "读取行情失败: " << loaded.error().message << "\n";
      return 2;
    }
    all_quotes = *loaded;
    if (!record_batch(all_quotes)) return 2;
    for (const auto& q : all_quotes) {
      if (auto r = runner.on_quote(q); !r.has_value()) {
        std::cerr << "处理行情失败: " << r.error().message << "\n";
        return 2;
      }
      report_events(runner.result(), seen);
    }
  } else {
    const auto deadline = [&] {
      return std::chrono::steady_clock::now() + std::chrono::seconds(opt.seconds);
    }();
    qft::market::Backoff backoff(1000, 30000);
    while (true) {
      auto fetched = qft::market::fetch_tencent_quotes(opt.symbols);
      if (!fetched.has_value()) {
        const auto wait = backoff.on_failure();
        std::cerr << "拉取失败: " << fetched.error().message << "；" << wait << "ms 后重试\n";
        std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        continue;
      }
      backoff.on_success();
      if (!record_batch(fetched->quotes)) return 2;
      for (const auto& q : fetched->quotes) {
        all_quotes.push_back(q);
        if (auto r = runner.on_quote(q); !r.has_value()) {
          std::cerr << "处理行情失败: " << r.error().message << "\n";
          return 2;
        }
        report_events(runner.result(), seen);
      }
      if (opt.seconds <= 0 || std::chrono::steady_clock::now() >= deadline) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(opt.interval_ms));
    }
  }

  if (auto stopped = runner.stop(); !stopped.has_value()) {
    std::cerr << "停止失败: " << stopped.error().message << "\n";
    return 2;
  }
  report_events(runner.result(), seen);

  const auto& res = runner.result();
  std::cout << "汇总 行情=" << res.quotes_processed << " 标记=" << res.flagged_quotes.size()
            << " Bar=" << res.bars.size() << " 决策=" << res.decisions.size()
            << " 成交=" << res.fills.size() << " 样本=" << res.samples.size()
            << " 拒绝=" << res.rejections.size() << " 现金=" << qft::core::to_string(res.final_cash)
            << " 权益=" << qft::core::to_string(res.final_equity)
            << " 模型禁用=" << (res.model_disabled ? "是" : "否")
            << " 指纹=" << res.fingerprint().substr(0, 16) << "\n";

  qft::archive::ExperimentMeta meta;
  meta.model = std::string(strategy->name());
  meta.model_version = std::string(strategy->version());
  meta.params = canonical_params(*strategy, *params);
  meta.initial_cash = cfg.initial_cash;
  meta.assumptions = cfg.assumptions;
  meta.timeframe = cfg.timeframe;
  meta.symbols = opt.symbols;
  meta.lake_fingerprint = lake_fingerprint;

  const std::string archive_root = opt.archive_dir.empty() ? data_root : opt.archive_dir;
  qft::archive::ExperimentArchive archive(archive_root);
  auto stored = archive.save(meta, all_quotes, res);
  if (!stored.has_value()) {
    std::cerr << "写入实验档案失败: " << stored.error().message << "\n";
    return 2;
  }
  std::cout << "实验档案 experiment=" << stored->experiment_id
            << " comparable=" << stored->comparability_key
            << " dir=" << stored->dir << "\n";
  return 0;
}

// 成本情景对比：同一批行情、同一模型，在滑点/手续费/最低费用的不同倍数下各跑一遍。
// 每个情景都重新决策（不是事后改收益），因此能如实反映成本变化对换手与信号的连锁影响。
int run_cost_scenarios(const Options& opt) {
  if (opt.file.empty() && opt.lake.empty()) {
    std::cerr << "cost-scenarios 需要 --file <原始行情样本> 或 --lake <湖目录>\n";
    return 2;
  }
  qft::strategy::register_builtin_strategies();
  auto probe = qft::strategy::StrategyRegistry::instance().create(opt.model);
  if (!probe) {
    std::cerr << "未知模型: " << opt.model << "\n";
    return 2;
  }
  const auto cash = qft::core::Decimal::parse(opt.cash);
  const auto min_fee = qft::core::Decimal::parse(opt.min_fee);
  if (!cash.has_value() || cash->raw() <= 0) {
    std::cerr << "非法初始资金: " << opt.cash << "\n";
    return 2;
  }
  if (!min_fee.has_value() || min_fee->raw() < 0) {
    std::cerr << "非法最小手续费: " << opt.min_fee << "\n";
    return 2;
  }
  qft::market::Timeframe timeframe{};
  if (!parse_timeframe(opt.timeframe, timeframe)) {
    std::cerr << "非法周期: " << opt.timeframe << "\n";
    return 2;
  }
  qft::engine::FillPricing pricing{};
  if (!parse_pricing(opt.pricing, pricing)) {
    std::cerr << "非法成交价规则: " << opt.pricing << "\n";
    return 2;
  }
  const auto params = probe->schema().validate(opt.params);
  if (!params.has_value()) {
    std::cerr << "参数校验失败: " << params.error().message << "\n";
    return 2;
  }

  std::vector<qft::market::Quote> quotes;
  if (!opt.lake.empty()) {
    qft::storage::ParquetLake lake(opt.lake);
    auto loaded = lake.read_quotes();
    if (!loaded.has_value()) {
      std::cerr << "读取数据湖失败: " << loaded.error().message << "\n";
      return 2;
    }
    quotes = *loaded;
  } else {
    auto loaded = load_file_quotes(opt.file);
    if (!loaded.has_value()) {
      std::cerr << "读取行情失败: " << loaded.error().message << "\n";
      return 2;
    }
    quotes = *loaded;
  }
  if (quotes.empty()) {
    std::cerr << "行情为空，无法做成本情景对比\n";
    return 2;
  }

  std::vector<std::int64_t> multipliers;
  std::string token;
  const std::string& text = opt.scenarios;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == ',') {
      if (!token.empty()) {
        std::int64_t value = 0;
        if (!parse_i64(token, value) || value < 0 || value > 1000) {
          std::cerr << "非法 --scenarios（需为 0..1000 的整数，逗号分隔）: " << token << "\n";
          return 2;
        }
        multipliers.push_back(value);
      }
      token.clear();
    } else if (text[i] != ' ') {
      token.push_back(text[i]);
    }
  }
  if (multipliers.empty()) {
    std::cerr << "未提供有效的 --scenarios\n";
    return 2;
  }

  std::cout << "成本情景对比：模型=" << opt.model << " 行情=" << quotes.size()
            << " 条 约束(需 --enforce-rules) 整手="
            << ((opt.enforce_rules && !opt.no_lot_size) ? "开" : "关")
            << " T+1=" << ((opt.enforce_rules && !opt.no_t1) ? "开" : "关")
            << " 涨跌停=" << ((opt.enforce_rules && !opt.no_price_limit) ? "开" : "关") << "\n";
  for (const std::int64_t m : multipliers) {
    qft::strategy::RunConfig cfg;
    cfg.initial_cash = qft::core::Money{*cash};
    cfg.assumptions.slippage_bps = opt.slippage_bps * m;
    cfg.assumptions.fee_bps = opt.fee_bps * m;
    cfg.assumptions.min_fee = qft::core::Money{*min_fee} * m;
    cfg.assumptions.max_volume_ratio_bps = opt.max_volume_ratio_bps;
    cfg.assumptions.pricing = pricing;
    cfg.assumptions.rules.enforce_lot_size = opt.enforce_rules && !opt.no_lot_size;
    cfg.assumptions.rules.lot_size = 100;
    cfg.assumptions.rules.t_plus_one = opt.enforce_rules && !opt.no_t1;
    cfg.assumptions.rules.price_limit = opt.enforce_rules && !opt.no_price_limit;
    cfg.timeframe = timeframe;

    auto strat = qft::strategy::StrategyRegistry::instance().create(opt.model);
    if (!strat) {
      std::cerr << "未知模型: " << opt.model << "\n";
      return 2;
    }
    qft::strategy::SandboxRunner runner(cfg, *strat, *params);
    if (auto started = runner.start(); !started.has_value()) {
      std::cerr << "启动失败: " << started.error().message << "\n";
      return 2;
    }
    for (const auto& q : quotes) {
      if (auto r = runner.on_quote(q); !r.has_value()) {
        std::cerr << "处理行情失败: " << r.error().message << "\n";
        return 2;
      }
    }
    if (auto stopped = runner.stop(); !stopped.has_value()) {
      std::cerr << "停止失败: " << stopped.error().message << "\n";
      return 2;
    }
    const auto& res = runner.result();
    const std::int64_t diff = res.final_equity.v.raw() - cfg.initial_cash.v.raw();
    const std::int64_t bp_raw =
        qft::core::mul_div_round(diff, 10000LL * qft::core::Decimal::kScale,
                                 cfg.initial_cash.v.raw());
    std::cout << "情景 x" << m << " 滑点=" << cfg.assumptions.slippage_bps
              << "bp 手续费=" << cfg.assumptions.fee_bps << "bp 最低费="
              << qft::core::to_string(cfg.assumptions.min_fee)
              << " 权益=" << qft::core::to_string(res.final_equity)
              << " 收益=" << qft::core::Decimal::from_raw(bp_raw).to_string(2) << "bp"
              << " 决策=" << res.decisions.size() << " 成交=" << res.fills.size()
              << " 拒绝=" << res.rejections.size()
              << " 指纹=" << res.fingerprint().substr(0, 16) << "\n";
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
#endif
  Options opt;
  if (!parse_args(argc, argv, opt)) {
    std::cerr << "用法:\n"
              << "  qft-cli snapshot [--symbols ...] [--file <原始行情样本>] [--lake <湖目录>]\n"
              << "  qft-cli sandbox  [--model ma_cross] [--fast 5] [--slow 20] [--lots 100]\n"
              << "                   [--candidate <candidate.toml>] [--cash 10000000.00]\n"
              << "                   [--slippage-bps 2] [--fee-bps 3] [--min-fee 0.00]\n"
              << "                   [--max-volume-ratio-bps 0] [--pricing next_quote|next_bar_open|limit]\n"
              << "                   [--timer-ms 0] [--timeframe m1|m5|m15|h1|d1] [--symbols ...]\n"
              << "                   [--instruments config/instruments.csv] [--holidays config/holidays.csv]\n"
              << "                   [--file <原始行情样本> | --lake <湖目录>]\n"
              << "                   [--record-lake <湖目录>] [--archive-dir <实验根目录>]\n"
              << "                   [--enforce-rules] [--no-lot-size] [--no-t1] [--no-price-limit]\n"
              << "                   [--seconds 60] [--interval-ms 3000]\n"
              << "  qft-cli cost-scenarios --file <原始行情样本> | --lake <湖目录>\n"
              << "                   [--model ma_cross] [--scenarios 0,1,2,4]\n"
              << "                   [--cash 10000000.00] [--slippage-bps 2] [--fee-bps 3] [--min-fee 0.00]\n"
              << "                   [--enforce-rules] [--no-lot-size] [--no-t1] [--no-price-limit]\n"
              << "  qft-cli import   --file <csv|parquet> --lake <湖目录> [--mapping 字段=表头]\n"
              << "                   [--report-dir <目录>] [--instruments <合约表>]\n"
              << "  qft-cli instruments [--instruments <合约表>] [--holidays <节假日表>] [--symbol <代码>]\n"
              << "  qft-cli decision --archive-dir <根> --experiment <id> --decision <id>\n"
              << "  qft-cli experiment --archive-dir <根> --experiment <id>\n"
              << "  qft-cli history  [--symbol sh600519] [--timeframe m1|m5|m15|h1|d1] [--limit 320]\n"
              << "  qft-cli export   --archive-dir <根> --experiment <id> --out <目录>\n"
              << "  qft-cli backup   --archive-dir <根> --out <目录>\n";
    return 2;
  }

  const auto cfg = qft::core::load_config({opt.config});
  if (!cfg.has_value()) {
    std::cerr << "配置错误: " << cfg.error().message << "\n";
    return 2;
  }
  if (auto log = qft::core::init_log(cfg->log_dir, cfg->log_level); !log.has_value()) {
    std::cerr << "日志初始化失败: " << log.error().message << "\n";
    return 2;
  }
  qft::core::log_info("qft-cli 启动 mode=" + opt.mode);

  int code = 0;
  if (opt.mode == "snapshot") {
    code = run_snapshot(opt);
  } else if (opt.mode == "import") {
    code = run_import(opt);
  } else if (opt.mode == "instruments") {
    code = run_instruments(opt);
  } else if (opt.mode == "history") {
    code = run_history(opt);
  } else if (opt.mode == "export") {
    code = run_export(opt, cfg->data_root);
  } else if (opt.mode == "backup") {
    code = run_backup(opt, cfg->data_root);
  } else if (opt.mode == "decision") {
    code = run_decision(opt, cfg->data_root);
  } else if (opt.mode == "experiment") {
    code = run_experiment(opt, cfg->data_root);
  } else if (opt.mode == "cost-scenarios") {
    code = run_cost_scenarios(opt);
  } else {
    code = run_sandbox(opt, cfg->data_root);
  }
  qft::core::log_info("qft-cli 退出 code=" + std::to_string(code));
  qft::core::flush_log();
  return code;
}
