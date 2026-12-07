#include "ctp_main.hpp"

#include <qft/market/bar_writer.hpp>
#include <qft/market/market_data_port.hpp>
#include <qft/market_ctp/ctp_feed.hpp>
#include <qft/market_ctp/ctp_session_calendar.hpp>

#ifdef QFT_HAS_CTP_SDK
#include <qft/market_ctp_sdk/ctp_sdk_adapter.hpp>
#endif

#include <QCoreApplication>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using qft::market::FeedState;
using qft::market::MarketDataSink;
using qft::market::MarketSnapshot;
using qft::market::MarketTick;
using qft::market_ctp::CtpFeed;
using qft::market_ctp::CtpTick;
using qft::market_ctp::CtpLoginConfig;

std::string option(const QStringList& args, const QString& name, const std::string& fallback) {
  const auto index = args.indexOf(name);
  if (index < 0 || index + 1 >= args.size()) return fallback;
  return args[index + 1].toStdString();
}

std::int64_t wall_now_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::int64_t epoch_s() noexcept {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// CTP 的权威价是 LastPrice，成交量/持仓量是累计值差分；不用买一卖一中点价。
class CtpOneMinuteBars {
 public:
  explicit CtpOneMinuteBars(std::string symbol) : symbol_(std::move(symbol)) {}

  [[nodiscard]] std::optional<qft::storage::BarRow> feed(const CtpTick& tick) {
    constexpr std::int64_t kNsPerMinute = 60'000'000'000LL;
    const auto bucket = tick.base.ts / kNsPerMinute;
    if (!current_ || bucket != current_bucket_) {
      auto closed = current_;
      current_ = qft::storage::BarRow{};
      current_bucket_ = bucket;
      current_->ts = bucket * kNsPerMinute;
      current_->close_ts = current_->ts + kNsPerMinute;
      current_->symbol = symbol_;
      current_->open = tick.last_price_raw;
      current_->high = tick.last_price_raw;
      current_->low = tick.last_price_raw;
      current_->close = tick.last_price_raw;
      // BarRow::open_interest 是收盘持仓水平，不是分钟持仓变化量。
      current_->open_interest = tick.open_interest;
      return closed;
    }
    current_->high = std::max(current_->high, tick.last_price_raw);
    current_->low = std::min(current_->low, tick.last_price_raw);
    current_->close = tick.last_price_raw;
    current_->open_interest = tick.open_interest;  // 最新水平值，delta 只用于监控
    return std::nullopt;
  }

  void accumulate(const CtpTick& tick) noexcept {
    if (!current_) return;
    current_->volume += tick.volume_delta;
    current_->turnover += tick.turnover_delta;
  }

  [[nodiscard]] std::optional<qft::storage::BarRow> finish() {
    auto out = current_;
    current_.reset();
    return out;
  }

 private:
  std::string symbol_;
  std::optional<qft::storage::BarRow> current_;
  std::int64_t current_bucket_ = -1;
};

class CtpConsoleSink final : public MarketDataSink {
 public:
  explicit CtpConsoleSink(std::atomic<std::uint64_t>* ticks) : ticks_(ticks) {}

  void on_state(FeedState state) noexcept override {
    std::cout << "event epoch_s=" << epoch_s() << " state="
              << qft::market::feed_state_name(state) << " ticks=" << ticks_->load() << '\n';
  }
  void on_tick(const MarketTick&) noexcept override {
    ticks_->fetch_add(1, std::memory_order_relaxed);
    last_data_ns_.store(wall_now_ns(), std::memory_order_relaxed);
  }
  void on_snapshot(const MarketSnapshot&) noexcept override {
    // 30Hz 逐条打印会在 30 分钟内刷 5 万行并拖慢主循环；收口只看心跳和最终统计。
  }

  [[nodiscard]] std::int64_t last_data_ns() const noexcept {
    return last_data_ns_.load(std::memory_order_relaxed);
  }

 private:
  std::atomic<std::uint64_t>* ticks_ = nullptr;
  std::atomic<std::int64_t> last_data_ns_{0};
};

}  // namespace

int run_ctp(const QStringList& args) {
  const auto symbol = option(args, QStringLiteral("--symbol"), "rb2601");
  const auto front = option(args, QStringLiteral("--front"), "");
  CtpLoginConfig config;
  config.front_address = front;
  config.broker_id = option(args, QStringLiteral("--broker-id"), "");
  config.user_id = option(args, QStringLiteral("--user-id"), "");
  config.password = option(args, QStringLiteral("--password"), "");
  config.app_id = option(args, QStringLiteral("--app-id"), "");
  config.auth_code = option(args, QStringLiteral("--auth-code"), "");
  if (front.empty()) {
    std::cerr << "--feed ctp 需要 --front tcp://host:port\n";
    return 2;
  }
  const auto data_root = option(args, QStringLiteral("--data-root"), "");
  const auto bars_root =
      option(args, QStringLiteral("--bars-root"), data_root.empty() ? "ctp-data" : data_root);
  const auto exchange = option(args, QStringLiteral("--exchange"), "SHFE");
  int duration_sec = 0;
  try {
    duration_sec = std::stoi(option(args, QStringLiteral("--duration"), "0"));
  } catch (...) {
    std::cerr << "--duration 必须是整数\n";
    return 2;
  }

  std::unique_ptr<qft::market_ctp::CtpMdApiAdapter> adapter;
#ifdef QFT_HAS_CTP_SDK
  adapter = qft::market_ctp_sdk::make_ctp_sdk_adapter();
#else
  adapter = qft::market_ctp::make_unavailable_ctp_md_api_adapter();
  std::cerr << "当前 qft-live 未编译 CTP SDK 适配器：配置 "
               "-DQFT_BUILD_CTP_SDK=ON -DQFT_CTP_SDK_ROOT=<SDK 目录> 后重新构建\n";
#endif

  qft::market_ctp::CtpSessionCalendar calendar;
  if (!data_root.empty()) {
    auto loaded = qft::market_ctp::CtpSessionCalendar::from_storage(data_root, exchange);
    if (loaded) {
      calendar = std::move(*loaded);
    } else {
      std::cerr << "交易日历加载失败，使用默认中国期货时段：" << loaded.error().message << '\n';
    }
  }

  CtpFeed feed(std::move(adapter), config, {symbol}, 30, 1000ms, 4096, calendar);
  std::atomic<std::uint64_t> ticks_seen{0};
  std::atomic<std::uint64_t> bars_written{0};
  CtpConsoleSink sink{&ticks_seen};
  feed.set_sink(&sink);
  auto started = feed.start();
  if (!started) {
    std::cerr << "CTP 启动失败：" << started.error().message << '\n';
    return 2;
  }

  std::atomic<bool> writer_stop{false};
  std::thread bar_thread([&] {
    CtpOneMinuteBars aggregator(symbol);
    std::vector<qft::storage::BarRow> pending;
    const auto write_pending = [&] {
      if (pending.empty()) return;
      qft::market::LiveBarWriteOptions options;
      // 与 Binance 的 <root>/live 物理隔离，避免官方数据 anti-join 误判。
      options.data_root = std::filesystem::path(bars_root) / "ctp" / "live";
      options.staging_parquet =
          std::filesystem::temp_directory_path() /
          ("qft_live_ctp_" +
           std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".parquet");
      options.timeframe = "1m";
      options.exchange = exchange;
      auto written = qft::market::write_live_bars(pending, options);
      if (!written) {
        std::cerr << "CTP 1m 写盘失败：" << written.error().message << '\n';
      } else {
        bars_written.fetch_add(written->rows, std::memory_order_relaxed);
      }
      pending.clear();
    };

    CtpTick tick;
    auto last_flush = std::chrono::steady_clock::now();
    while (true) {
      const auto status = feed.ctp_tick_queue().wait_pop_for(200ms, &tick);
      if (status == qft::market::BoundedQueue<CtpTick>::PopStatus::Value) {
        if (auto closed = aggregator.feed(tick)) pending.push_back(*closed);
        aggregator.accumulate(tick);
      }
      const auto now = std::chrono::steady_clock::now();
      if (now - last_flush >= 1000ms) {
        write_pending();
        last_flush = now;
      }
      if (writer_stop.load(std::memory_order_acquire) &&
          feed.ctp_tick_queue().size() == 0) {
        break;
      }
    }
    if (auto closed = aggregator.finish()) pending.push_back(*closed);
    write_pending();
  });

  QCoreApplication* app = QCoreApplication::instance();
  QTimer stop_poll;
  QObject::connect(&stop_poll, &QTimer::timeout, app, [&] {
    if (qft_live_stop_requested()) {
      stop_poll.stop();
      app->quit();
    }
  });
  stop_poll.start(50);

  QTimer heartbeat;
  QObject::connect(&heartbeat, &QTimer::timeout, app, [&] {
    const auto stats = feed.stats();
    std::cout << "heartbeat epoch_s=" << epoch_s() << " state="
              << qft::market::feed_state_name(feed.state()) << " idle=" << feed.idle()
              << " msgs=" << stats.msgs_total << " ticks=" << ticks_seen.load()
              << " bars_written=" << bars_written.load() << " drops=" << stats.dropped_ticks
              << " request_errors=" << feed.request_errors()
              << " sub_ok=" << feed.subscribe_confirmed()
              << " sub_fail=" << feed.subscribe_failures()
              << " volume_resets=" << feed.volume_resets() << '\n';
  });
  heartbeat.start(60'000);

  if (duration_sec > 0) QTimer::singleShot(duration_sec * 1000, app, &QCoreApplication::quit);
  const int rc = app->exec();

  heartbeat.stop();
  writer_stop.store(true, std::memory_order_release);
  feed.stop();
  if (bar_thread.joinable()) bar_thread.join();

  const auto stats = feed.stats();
  std::cout << "msgs=" << stats.msgs_total << " decode_errors=" << stats.decode_errors
            << " reconnects=" << stats.reconnect_count << " dropped=" << stats.dropped_ticks
            << " timestamp_regressions=" << stats.timestamp_regressions
            << " snapshots=" << stats.snapshots << " ticks=" << ticks_seen.load()
            << " bars_written=" << bars_written.load()
            << " request_errors=" << feed.request_errors()
            << " sub_ok=" << feed.subscribe_confirmed()
            << " sub_fail=" << feed.subscribe_failures()
            << " volume_resets=" << feed.volume_resets()
            << " idle=" << feed.idle()
            << " bars_root=" << (std::filesystem::path(bars_root) / "ctp" / "live").string()
            << " state=" << qft::market::feed_state_name(feed.state()) << '\n';
  return rc;
}
