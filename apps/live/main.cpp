#include <qft/market/bar_writer.hpp>
#include <qft/market/binance_feed.hpp>
#include <qft/market/cross_flow_validator.hpp>
#include <qft/market/tick_recorder.hpp>

#include "ctp_main.hpp"

#include <QCoreApplication>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

// 控制台信号在独立线程送达，不能碰 Qt 对象；只置标志，由主线程 QTimer 轮询后 quit()。
std::atomic<bool> g_stop_requested{false};

std::int64_t wall_now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::int64_t epoch_s() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string utc_day(std::int64_t ts_ns) {
  const std::time_t seconds = static_cast<std::time_t>(ts_ns / 1'000'000'000LL);
  char buffer[16] = {};
#ifdef _WIN32
  std::tm parts{};
  gmtime_s(&parts, &seconds);
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%d", &parts);
#else
  const std::tm* parts = std::gmtime(&seconds);
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%d", parts);
#endif
  return buffer;
}

#ifdef _WIN32
BOOL WINAPI console_ctrl_handler(DWORD type) {
  if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
    g_stop_requested.store(true, std::memory_order_relaxed);
    return TRUE;  // 吞掉默认"立即终止进程"，交给主线程优雅收口
  }
  return FALSE;
}
#else
void posix_signal_handler(int) { g_stop_requested.store(true, std::memory_order_relaxed); }
#endif

class ConsoleSink final : public qft::market::MarketDataSink {
 public:
  ConsoleSink(qft::market::BoundedQueue<qft::market::KlineRow>* kline_queue,
              qft::market::CrossFlowValidator* validator,
              std::atomic<std::uint64_t>* bars_written)
      : kline_queue_(kline_queue), validator_(validator), bars_written_(bars_written) {}

  void set_gap_log(std::filesystem::path dir, std::string symbol) {
    gap_log_dir_ = std::move(dir);
    symbol_ = std::move(symbol);
  }
  // 收口时的 disconnected 不是行情故障：不能写假缺口，也不能让对拍跳过最后一根。
  void begin_shutdown() noexcept { shutting_down_ = true; }

  [[nodiscard]] std::uint64_t klines() const noexcept { return klines_.load(); }
  [[nodiscard]] std::uint64_t closed_klines() const noexcept { return closed_klines_.load(); }
  [[nodiscard]] std::uint64_t gaps() const noexcept { return gaps_.load(); }

  void on_state(qft::market::FeedState state) noexcept override {
    // 带 epoch 的状态事件用来和 proxy_outage.py 的 OUTAGE START/END 对齐。
    std::cout << "event epoch_s=" << epoch_s() << " state="
              << qft::market::feed_state_name(state) << " klines=" << klines()
              << " closed=" << closed_klines() << " bars_written="
              << (bars_written_ ? bars_written_->load(std::memory_order_relaxed) : 0) << '\n';
    const auto now_ns = wall_now_ns();
    const bool was_healthy = healthy_;
    if (shutting_down_) return;

    // 断线/静默所在分钟与恢复所在分钟的成交覆盖都不全，对拍必须跳过。
    if (validator_ && (state == qft::market::FeedState::Stale ||
                       state == qft::market::FeedState::Failed ||
                       state == qft::market::FeedState::Disconnected)) {
      validator_->mark_gap(now_ns);
    }
    const bool healthy = state == qft::market::FeedState::Connected ||
                         state == qft::market::FeedState::Subscribed;
    if (!healthy) {
      if (ever_healthy_ && gap_start_ns_ == 0 && last_data_ns_ > 0) {
        gap_start_ns_ = last_data_ns_;  // 从最后一条有效行情起算，而非发现时刻
      }
      healthy_ = false;
      return;
    }
    healthy_ = true;
    if (!ever_healthy_) {
      ever_healthy_ = true;  // 首次连上不是缺口
      return;
    }
    if (!was_healthy && gap_start_ns_ > 0 && now_ns > gap_start_ns_) {
      record_gap(gap_start_ns_, now_ns);
    }
    if (!was_healthy && validator_) validator_->mark_gap(now_ns);
    gap_start_ns_ = 0;
  }

  void on_tick(const qft::market::MarketTick&) noexcept override {
    last_data_ns_ = wall_now_ns();
  }
  void on_snapshot(const qft::market::MarketSnapshot& snap) noexcept override {
    // 只在内容变化时打印，30Hz 轮询但不会刷屏。
    if (snap.ts <= last_ts_) return;
    last_ts_ = snap.ts;
    std::cout << "snapshot ts=" << snap.ts << " bid=" << snap.bid_price_raw
              << " ask=" << snap.ask_price_raw << '\n';
  }
  void on_kline(const qft::market::KlineRow& row) noexcept override {
    last_data_ns_ = wall_now_ns();
    klines_.fetch_add(1, std::memory_order_relaxed);
    if (row.closed) closed_klines_.fetch_add(1, std::memory_order_relaxed);
    // IO 线程只入队；写盘线程负责落盘，绝不在这里碰 DuckDB。
    if (kline_queue_) (void)kline_queue_->try_push(row);
    if (validator_) validator_->on_kline(row);
  }
  void on_agg_trade(const qft::market::AggTradeRow& trade) noexcept override {
    last_data_ns_ = wall_now_ns();
    if (validator_) validator_->on_agg_trade(trade);
  }

 private:
  void record_gap(std::int64_t start_ns, std::int64_t end_ns) noexcept {
    gaps_.fetch_add(1, std::memory_order_relaxed);
    if (gap_log_dir_.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(gap_log_dir_, ec);
    if (ec) {
      std::cerr << "缺口目录不可写：" << ec.message() << '\n';
      return;
    }
    const auto path = gap_log_dir_ / (utc_day(end_ns) + ".jsonl");
    std::ofstream out(path, std::ios::app);
    if (!out) {
      std::cerr << "缺口记录写入失败：" << path << '\n';
      return;
    }
    out << "{\"instrument\":\"" << symbol_ << "\",\"start_ts\":" << start_ns
        << ",\"end_ts\":" << end_ns
        << ",\"reason\":\"feed stale/reconnect\",\"estimated\":true}\n";
    std::cout << "gap epoch_s=" << epoch_s() << " start_ts=" << start_ns
              << " end_ts=" << end_ns << " path=" << path << '\n';
  }

  qft::market::BoundedQueue<qft::market::KlineRow>* kline_queue_ = nullptr;
  qft::market::CrossFlowValidator* validator_ = nullptr;
  std::atomic<std::uint64_t>* bars_written_ = nullptr;
  std::atomic<std::uint64_t> klines_{0};
  std::atomic<std::uint64_t> closed_klines_{0};
  std::atomic<std::uint64_t> gaps_{0};
  std::filesystem::path gap_log_dir_;
  std::string symbol_;
  std::int64_t last_ts_ = 0;
  std::int64_t last_data_ns_ = 0;
  std::int64_t gap_start_ns_ = 0;
  bool ever_healthy_ = false;
  bool healthy_ = false;
  bool shutting_down_ = false;
};

std::string option(const QStringList& args, const QString& name, const std::string& fallback) {
  const auto index = args.indexOf(name);
  if (index < 0 || index + 1 >= args.size()) return fallback;
  return args[index + 1].toStdString();
}

void print_usage() {
  std::cout << "用法: qft-live [--feed binance] [--symbol <SYMBOL>] "
               "[--streams <name[,name...]>] [--ws-base <ws(s)://host[:port]/path>]\n"
               "             --feed ctp --front tcp://host:port [--broker-id ID] "
               "[--user-id ID] [--password PWD] [--app-id ID] [--auth-code CODE]\n"
               "                         [--data-root <root>] [--bars-root <root>] "
               "[--exchange SHFE]\n"
               "             [--duration <秒>] [--record <ticks.parquet>] "
               "[--flush-ms <毫秒>]\n"
               "             [--bars-root <data-root>] [--bar-exchange <X>]\n"
               "             [--gap-log-dir <dir>]\n"
               "streams 只写流名（bookTicker），也可写全名（btcusdt@bookTicker，自动剥前缀）。\n"
               "Ctrl+C 优雅收口：排空队列 + 合并分片；定时任务每 --flush-ms 刷一次未满批次"
               "（默认 1000ms）。\n"
               "--bars-root 订阅 kline_<interval> 后，把交易所已聚合的闭合 bar\n"
               "             写到 <root>/live（与官方 bars 隔离）。仅订阅 bookTicker\n"
               "             时禁止写 bars：挂单量之和不是成交量，中点价不是成交价。\n"
               "--streams kline_1m,aggTrade 时自动做交叉流对拍：用成交价/量累加校验\n"
               "             kline 的 OHLCV；退出时打印 crossflow 汇总，不一致返回 3。\n";
}

}  // namespace

bool qft_live_stop_requested() noexcept {
  return g_stop_requested.load(std::memory_order_relaxed);
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.contains(QStringLiteral("--help")) || args.contains(QStringLiteral("-h"))) {
    print_usage();
    return 0;
  }
  const auto feed = option(args, QStringLiteral("--feed"), "binance");
  if (feed == "ctp") return run_ctp(args);
  if (feed != "binance") {
    std::cerr << "未知 --feed=" << feed << "（可选 binance / ctp）\n";
    return 2;
  }
  qft::market::BinanceConfig config;
  config.symbol = option(args, QStringLiteral("--symbol"), config.symbol);
  config.base_url = option(args, QStringLiteral("--ws-base"), config.base_url);
  const auto streams = option(args, QStringLiteral("--streams"), "bookTicker");
  config.streams.clear();
  std::size_t start = 0;
  while (start <= streams.size()) {
    const auto end = streams.find(',', start);
    config.streams.push_back(streams.substr(start, end == std::string::npos ? end : end - start));
    if (end == std::string::npos) break;
    start = end + 1;
  }
  const auto record = option(args, QStringLiteral("--record"), "");
  const auto bars_root = option(args, QStringLiteral("--bars-root"), "");
  const auto bar_exchange = option(args, QStringLiteral("--bar-exchange"), "BINANCE");
  int duration_sec = 0;
  // 只约束录制器 buffer 的驻留时间；端口队列里的积压不在此列。
  // 硬杀进程会丢掉队列积压（实测约 80s），Ctrl+C/超时收口才会排空队列。
  int flush_ms = 1000;
  try {
    duration_sec = std::stoi(option(args, QStringLiteral("--duration"), "0"));
    flush_ms = std::stoi(option(args, QStringLiteral("--flush-ms"), "1000"));
  } catch (...) {
    std::cerr << "--duration / --flush-ms 必须是整数\n";
    return 2;
  }
  if (flush_ms <= 0) flush_ms = 1000;

#ifdef _WIN32
  SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#else
  std::signal(SIGINT, posix_signal_handler);
  std::signal(SIGTERM, posix_signal_handler);
#endif

  // bookTicker 的中点价不是成交价、挂单量之和不是成交量；绝不能写 bars 分区。
  // 只有订阅了交易所 kline 流时才允许 --bars-root。
  const bool has_kline_stream = std::any_of(
      config.streams.begin(), config.streams.end(), [](const std::string& stream) {
        const auto at = stream.find('@');
        const auto name = at == std::string::npos ? stream : stream.substr(at + 1);
        return name.rfind("kline_", 0) == 0;
      });
  const bool has_agg_trade_stream = std::any_of(
      config.streams.begin(), config.streams.end(), [](const std::string& stream) {
        const auto at = stream.find('@');
        const auto name = at == std::string::npos ? stream : stream.substr(at + 1);
        return name == "aggTrade";
      });
  if (!bars_root.empty() && !has_kline_stream) {
    std::cerr << "--bars-root 需要订阅 kline_<interval>；"
                 "bookTicker 的中点价/挂单量不是交易所 bar 口径\n";
    return 2;
  }
  // USD(S)-M 的 /public/ws 只放行 bookTicker 等流；kline 握手成功但无推送。
  // 未在命令行显式指定 --ws-base 时，退到官方 Spot 市场数据端点。
  if (has_kline_stream && !args.contains(QStringLiteral("--ws-base")) &&
      config.base_url == qft::market::BinanceConfig{}.base_url) {
    config.base_url = "wss://data-stream.binance.vision/ws";
    std::cout << "kline 流使用 Spot 公共行情端点 wss://data-stream.binance.vision/ws"
                 "（USD(S)-M /public/ws 不提供 kline）\n";
  }

  std::optional<qft::market::TickRecorder> recorder;
  if (!record.empty()) recorder.emplace(record);
  std::optional<qft::market::BoundedQueue<qft::market::KlineRow>> kline_queue;
  if (!bars_root.empty()) kline_queue.emplace(4096);
  std::optional<qft::market::CrossFlowValidator> validator;
  if (has_kline_stream && has_agg_trade_stream) {
    validator.emplace();
    validator->set_start_ts(wall_now_ns());
  }
  std::atomic<std::uint64_t> bars_written{0};
  qft::market::BinancePort port(config);
  ConsoleSink sink{kline_queue ? &*kline_queue : nullptr, validator ? &*validator : nullptr,
                   &bars_written};
  std::filesystem::path gap_log_dir = option(args, QStringLiteral("--gap-log-dir"), "");
  if (gap_log_dir.empty() && !bars_root.empty()) {
    gap_log_dir = std::filesystem::path(bars_root) / "gaps" / "binance";
  }
  if (!gap_log_dir.empty()) {
    sink.set_gap_log(gap_log_dir, config.symbol);
    std::cout << "gap_log_dir=" << gap_log_dir << '\n';
  }
  port.set_sink(&sink);
  auto started = port.start();
  if (!started) {
    std::cerr << "启动失败：" << started.error().message << '\n';
    return 2;
  }

  std::atomic<bool> recorder_failed{false};
  std::thread recorder_thread;
  if (recorder) {
    recorder_thread = std::thread([&] {
      qft::market::MarketTick tick;
      auto last_flush = std::chrono::steady_clock::now();
      while (true) {
        const auto status =
            port.tick_queue().wait_pop_for(std::chrono::milliseconds(flush_ms), &tick);
        if (status == qft::market::BoundedQueue<qft::market::MarketTick>::PopStatus::Value) {
          auto appended = recorder->append(tick);
          if (!appended) {
            std::cerr << "录制失败：" << appended.error().message << '\n';
            recorder_failed.store(true, std::memory_order_relaxed);
          }
        } else if (status ==
                   qft::market::BoundedQueue<qft::market::MarketTick>::PopStatus::Closed) {
          break;  // 队列已 close 且排空
        }
        // 注意：这里刷的是录制器 buffer，不是端口队列；硬杀时队列积压仍会丢失。
        const auto now = std::chrono::steady_clock::now();
        if (now - last_flush >= std::chrono::milliseconds(flush_ms)) {
          auto flushed = recorder->flush();
          if (!flushed) {
            std::cerr << "定时 flush 失败：" << flushed.error().message << '\n';
            recorder_failed.store(true, std::memory_order_relaxed);
          }
          last_flush = now;
        }
      }
      auto flushed = recorder->flush();
      if (!flushed) {
        std::cerr << "收口 flush 失败：" << flushed.error().message << '\n';
        recorder_failed.store(true, std::memory_order_relaxed);
      }
    });
  }

  // kline 写盘线程：只落交易所 x=true 的闭合根。写到 <root>/live 而不是 <root>，
  // 这样官方 klines 导入 <root>/bars 时不会被 anti-join 当成"重复"跳过。
  std::thread bar_thread;
  if (kline_queue) {
    bar_thread = std::thread([&] {
      std::vector<qft::market::KlineRow> pending;
      const auto write_pending = [&] {
        if (pending.empty()) return;
        std::vector<qft::storage::BarRow> bars;
        bars.reserve(pending.size());
        for (const auto& row : pending) {
          qft::storage::BarRow bar;
          bar.ts = row.ts;
          bar.close_ts = row.close_ts;
          bar.symbol = row.symbol;
          bar.open = row.open;
          bar.high = row.high;
          bar.low = row.low;
          bar.close = row.close;
          bar.volume = row.volume;
          bar.turnover = row.turnover;
          bars.push_back(bar);
        }
        qft::market::LiveBarWriteOptions options;
        options.data_root = std::filesystem::path(bars_root) / "live";
        options.staging_parquet =
            std::filesystem::temp_directory_path() /
            ("qft_live_kline_" +
             std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".parquet");
        options.timeframe = pending.front().interval;
        options.exchange = bar_exchange;
        auto written = qft::market::write_live_bars(bars, options);
        if (!written) {
          std::cerr << "实时 kline 写盘失败：" << written.error().message << '\n';
          recorder_failed.store(true, std::memory_order_relaxed);
        } else {
          bars_written.fetch_add(written->rows, std::memory_order_relaxed);
        }
        pending.clear();
      };

      qft::market::KlineRow row;
      auto last_flush = std::chrono::steady_clock::now();
      while (true) {
        const auto status = kline_queue->wait_pop_for(std::chrono::milliseconds(flush_ms), &row);
        if (status == qft::market::BoundedQueue<qft::market::KlineRow>::PopStatus::Value) {
          if (row.closed) pending.push_back(row);  // 未闭合根不落盘
        } else if (status ==
                   qft::market::BoundedQueue<qft::market::KlineRow>::PopStatus::Closed) {
          break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_flush >= std::chrono::milliseconds(flush_ms)) {
          write_pending();
          last_flush = now;
        }
      }
      write_pending();
    });
  }

  // 主线程轮询 Ctrl+C 标志：QTimer 回调在主线程，可安全调用 quit()。
  QTimer stop_poll;
  QObject::connect(&stop_poll, &QTimer::timeout, &app, [&] {
    if (g_stop_requested.load(std::memory_order_relaxed)) {
      stop_poll.stop();
      app.quit();
    }
  });
  stop_poll.start(50);

  // 每分钟一条心跳：断流期间也能看到 msgs/klines/bars_written 是否继续增长，
  // 用来区分"恢复后没收到闭合根"与"写盘线程已退出"。
  QTimer heartbeat;
  QObject::connect(&heartbeat, &QTimer::timeout, &app, [&] {
    const auto snapshot = port.stats();
    std::cout << "heartbeat epoch_s=" << epoch_s() << " state="
              << qft::market::feed_state_name(port.state())
              << " msgs=" << snapshot.msgs_total << " klines=" << sink.klines()
              << " closed=" << sink.closed_klines()
              << " bars_written=" << bars_written.load(std::memory_order_relaxed)
              << " gaps=" << sink.gaps() << '\n';
  });
  heartbeat.start(60'000);

  QObject::connect(&app, &QCoreApplication::aboutToQuit, [&] {
    sink.begin_shutdown();
    port.stop();
  });
  if (duration_sec > 0) {
    QTimer::singleShot(duration_sec * 1000, &app, &QCoreApplication::quit);
  }
  int rc = app.exec();

  // 先停 IO 线程并 close 队列，消费线程排空后自然退出，再 join（两种模式都适用）。
  heartbeat.stop();
  sink.begin_shutdown();
  port.stop();
  if (kline_queue) kline_queue->close();
  if (bar_thread.joinable()) bar_thread.join();
  if (recorder_thread.joinable()) recorder_thread.join();
  if (recorder) {
    auto finished = recorder->finish();  // 合并成单个 parquet
    if (!finished) {
      std::cerr << "合并录制失败：" << finished.error().message << '\n';
      return 2;
    }
  }
  if (recorder_failed.load(std::memory_order_relaxed)) {
    std::cerr << "警告：录制/聚合期间有写入失败，部分数据可能丢失\n";
  }
  const auto stats = port.stats();
  std::cout << "msgs=" << stats.msgs_total << " decode_errors=" << stats.decode_errors
            << " reconnects=" << stats.reconnect_count << " dropped=" << stats.dropped_ticks
            << " timestamp_regressions=" << stats.timestamp_regressions
            << " snapshots=" << stats.snapshots << " timer_ticks=" << stats.timer_ticks
            << " klines=" << sink.klines() << " closed=" << sink.closed_klines()
            << " bars_written=" << bars_written.load(std::memory_order_relaxed)
            << " gaps=" << sink.gaps()
            << " state=" << qft::market::feed_state_name(port.state()) << '\n';
  if (validator) {
    const auto cross = validator->finish();
    std::cout << "crossflow minutes=" << cross.minutes_with_both
              << " matched=" << cross.matched_minutes
              << " mismatches=" << cross.mismatch_count << " trades=" << cross.trades << '\n';
    for (std::size_t i = 0; i < std::min<std::size_t>(5, cross.mismatches.size()); ++i) {
      const auto& m = cross.mismatches[i];
      std::cerr << "crossflow mismatch: ts=" << m.ts << ' ' << m.symbol << ' ' << m.field
                << " kline=" << m.kline_value << " trades=" << m.from_trades << '\n';
    }
    if (cross.minutes_with_both == 0) {
      std::cerr << "警告：交叉流对拍没有可比分钟（尚未收满一个闭合分钟，建议至少跑 3 分钟）\n";
      rc = 3;
    } else if (cross.mismatch_count > 0) {
      rc = 3;
    }
  }
  return rc;
}
