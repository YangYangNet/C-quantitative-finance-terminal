#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "qft/core/config.hpp"
#include "qft/core/log.hpp"
#include "qft/market/http_feed.hpp"
#include "qft/market/tencent_quote.hpp"
#include "qft/strategy/sandbox.hpp"
#include "qft/strategy/strategy.hpp"

namespace {

struct Options {
  std::string mode;
  std::vector<std::string> symbols{"sh600519", "sz000001"};
  std::string file;
  std::string config{"config/config.toml"};
  std::string model{"ma_cross"};
  std::map<std::string, std::string> params;
  std::int64_t seconds{0};
  std::int64_t interval_ms{3000};
  std::string cash{"10000000.00"};
};

std::vector<std::string> split_csv(const std::string& text) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (c == ',') {
      if (!cur.empty()) out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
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
      opt.symbols = split_csv(next());
    } else if (arg == "--file") {
      opt.file = next();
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
      try {
        opt.seconds = std::stoll(next());
      } catch (const std::exception&) {
        return false;
      }
    } else if (arg == "--interval-ms") {
      try {
        opt.interval_ms = std::stoll(next());
      } catch (const std::exception&) {
        return false;
      }
    } else if (arg == "--cash") {
      opt.cash = next();
    } else {
      std::cerr << "未知参数: " << arg << "\n";
      return false;
    }
  }
  return opt.mode == "snapshot" || opt.mode == "sandbox";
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

qft::core::Result<std::vector<qft::market::Quote>> load_quotes(const Options& opt) {
  if (!opt.file.empty()) {
    return qft::market::parse_tencent_quotes(read_file(opt.file));
  }
  auto fetched = qft::market::fetch_tencent_quotes(opt.symbols);
  if (!fetched.has_value()) {
    return qft::core::Result<std::vector<qft::market::Quote>>::fail(fetched.error());
  }
  return qft::core::Result<std::vector<qft::market::Quote>>::ok(std::move(fetched->quotes));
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

void report_events(const qft::strategy::RunResult& res, std::size_t& dec_seen, std::size_t& fill_seen,
                   std::size_t& sample_seen, std::size_t& rej_seen, std::size_t& flag_seen) {
  for (; flag_seen < res.flagged_quotes.size(); ++flag_seen) {
    const auto& q = res.flagged_quotes[flag_seen];
    std::cout << "[" << format_ts(q.ts) << "] 质量标记 " << q.symbol << " flags=" << q.quality
              << "（已披露，不交易不聚合）\n";
  }
  for (; dec_seen < res.decisions.size(); ++dec_seen) {
    const auto& d = res.decisions[dec_seen];
    std::cout << "[" << format_ts(d.ts) << "] 决策 " << d.decision_id << " "
              << qft::engine::to_string(d.action) << " " << d.symbol << " x" << d.qty
              << " 模型=" << d.model_version << " 原因=" << d.reason << "\n";
  }
  for (; fill_seen < res.fills.size(); ++fill_seen) {
    const auto& f = res.fills[fill_seen];
    std::cout << "[" << format_ts(f.ts) << "] 成交 " << f.decision_id << " "
              << qft::engine::to_string(f.action) << " " << f.symbol << " x" << f.qty
              << " @" << qft::core::to_string(f.price)
              << " 费用=" << qft::core::to_string(f.fee, 4)
              << " 盈亏=" << qft::core::to_string(f.realized_pnl) << "\n";
  }
  for (; sample_seen < res.samples.size(); ++sample_seen) {
    const auto& s = res.samples[sample_seen];
    std::cout << "[" << format_ts(s.ts) << "] 抛出样本 " << s.sample_id << " 来源=" << s.decision_id
              << " " << s.symbol << " x" << s.qty << " @" << qft::core::to_string(s.fill_price)
              << " 已实现=" << qft::core::to_string(s.realized_pnl)
              << " 假设(滑点bp/手续费bp)=" << s.assumptions.slippage_bps << "/"
              << s.assumptions.fee_bps << " 原因=" << s.reason << "\n";
  }
  for (; rej_seen < res.rejections.size(); ++rej_seen) {
    const auto& r = res.rejections[rej_seen];
    std::cout << "拒绝 " << r.decision_id << " " << r.reason << "\n";
  }
}

int run_snapshot(const Options& opt) {
  auto quotes = load_quotes(opt);
  if (!quotes.has_value()) {
    std::cerr << "获取行情失败: " << quotes.error().message << "\n";
    return 2;
  }
  print_quotes(*quotes);
  return 0;
}

int run_sandbox(const Options& opt) {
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
  const auto params = strategy->schema().validate(opt.params);
  if (!params.has_value()) {
    std::cerr << "参数校验失败: " << params.error().message << "\n";
    return 2;
  }

  qft::strategy::RunConfig cfg;
  cfg.initial_cash = qft::core::Money{*cash};
  cfg.assumptions.slippage_bps = 2;
  cfg.assumptions.fee_bps = 3;
  cfg.timeframe = qft::market::Timeframe::m1;

  qft::strategy::SandboxRunner runner(cfg, *strategy, *params);
  if (auto started = runner.start(); !started.has_value()) {
    std::cerr << "启动失败: " << started.error().message << "\n";
    return 2;
  }

  std::size_t dec_seen = 0, fill_seen = 0, sample_seen = 0, rej_seen = 0, flag_seen = 0;

  if (!opt.file.empty()) {
    auto quotes = load_quotes(opt);
    if (!quotes.has_value()) {
      std::cerr << "读取行情失败: " << quotes.error().message << "\n";
      return 2;
    }
    for (const auto& q : *quotes) {
      if (auto r = runner.on_quote(q); !r.has_value()) {
        std::cerr << "处理行情失败: " << r.error().message << "\n";
        return 2;
      }
      report_events(runner.result(), dec_seen, fill_seen, sample_seen, rej_seen, flag_seen);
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
      for (const auto& q : fetched->quotes) {
        if (auto r = runner.on_quote(q); !r.has_value()) {
          std::cerr << "处理行情失败: " << r.error().message << "\n";
          return 2;
        }
        report_events(runner.result(), dec_seen, fill_seen, sample_seen, rej_seen, flag_seen);
      }
      if (opt.seconds <= 0 || std::chrono::steady_clock::now() >= deadline) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(opt.interval_ms));
    }
  }

  if (auto stopped = runner.stop(); !stopped.has_value()) {
    std::cerr << "停止失败: " << stopped.error().message << "\n";
    return 2;
  }
  report_events(runner.result(), dec_seen, fill_seen, sample_seen, rej_seen, flag_seen);

  const auto& res = runner.result();
  std::cout << "汇总 行情=" << res.quotes_processed << " 标记=" << res.flagged_quotes.size()
            << " Bar=" << res.bars.size() << " 决策=" << res.decisions.size()
            << " 成交=" << res.fills.size() << " 样本=" << res.samples.size()
            << " 拒绝=" << res.rejections.size() << " 现金=" << qft::core::to_string(res.final_cash)
            << " 权益=" << qft::core::to_string(res.final_equity)
            << " 指纹=" << res.fingerprint().substr(0, 16) << "\n";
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
              << "  qft-cli snapshot [--symbols sh600519,sz000001] [--file <原始行情样本>]\n"
              << "  qft-cli sandbox  [--model ma_cross] [--fast 5] [--slow 20] [--lots 100]\n"
              << "                   [--cash 10000000.00] [--seconds 60] [--interval-ms 3000]\n"
              << "                   [--symbols ...] [--file <原始行情样本>]\n";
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
  } else {
    code = run_sandbox(opt);
  }
  qft::core::log_info("qft-cli 退出 code=" + std::to_string(code));
  qft::core::flush_log();
  return code;
}
