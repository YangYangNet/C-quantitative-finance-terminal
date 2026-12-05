#pragma once

#include <qft/core/result.hpp>
#include <qft/market/bar_aggregator.hpp>
#include <qft/market/bounded_queue.hpp>
#include <qft/market/market_data_port.hpp>

#include <QObject>
#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>

class QTimer;

// 实时行情桥：MarketDataPort 的 sink 回调发生在 IO 线程，Qt 控件只能在 UI 线程碰。
// 因此 on_tick 只做一次非阻塞入队；聚合、末根更新、缺口判定全部由 UI 线程的
// 33ms 定时器批量完成。这样 UI 刷新率与 tick 速率解耦，也不会出现跨线程数据竞争。
class LiveFeedBridge final : public QObject, private qft::market::MarketDataSink {
  Q_OBJECT

 public:
  explicit LiveFeedBridge(std::unique_ptr<qft::market::MarketDataPort> port,
                          QObject* parent = nullptr);
  ~LiveFeedBridge() override;

  [[nodiscard]] qft::core::Result<void> start();
  void stop() noexcept;
  [[nodiscard]] bool running() const noexcept { return running_; }

  [[nodiscard]] qft::market::FeedState state() const noexcept { return port_->state(); }
  [[nodiscard]] qft::market::FeedStats stats() const noexcept { return port_->stats(); }
  // 校准后的延迟：(arrival - event_time) - 稳态最小值。
  // 稳态最小值近似为本机时钟偏差，减掉后显示的是相对抖动，
  // 不是含绝对时钟差的端到端延迟（后者见 raw_latency_ms）。
  [[nodiscard]] double latency_ms() const noexcept {
    return static_cast<double>(latency_ns_.load(std::memory_order_relaxed)) / 1'000'000.0;
  }
  [[nodiscard]] double raw_latency_ms() const noexcept {
    return static_cast<double>(latency_raw_ns_.load(std::memory_order_relaxed)) / 1'000'000.0;
  }
  [[nodiscard]] std::size_t gap_count() const noexcept { return gap_count_; }
  // 端口侧丢弃 + 桥接队列侧丢弃都要显示；只报一边会低估丢包。
  [[nodiscard]] std::uint64_t dropped_ticks() const noexcept {
    return port_->stats().dropped_ticks + ticks_.dropped();
  }
  [[nodiscard]] const QString& last_error() const noexcept { return last_error_; }

  void set_symbol(QString symbol) noexcept { symbol_ = std::move(symbol); }
  void set_gap_log_dir(std::filesystem::path dir) { gap_log_dir_ = std::move(dir); }
  [[nodiscard]] const std::filesystem::path& gap_log_dir() const noexcept { return gap_log_dir_; }

  // 供离线测试在不启动定时器的情况下驱动一次排空；UI 线程调用。
  void drain_once();

 signals:
  void stateChanged(int state);
  void barUpdated(const qft::storage::BarRow& bar);
  void gapAdded(qint64 start_ns, qint64 end_ns);
  void errorOccurred(const QString& message);

 private:
  void on_state(qft::market::FeedState state) noexcept override;
  void on_tick(const qft::market::MarketTick& tick) noexcept override;
  void on_snapshot(const qft::market::MarketSnapshot& snap) noexcept override;

  void handle_state(int state);
  void record_gap(qint64 start_ns, qint64 end_ns);
  [[nodiscard]] static qint64 wall_now_ns() noexcept;
  [[nodiscard]] qint64 last_data_ns() const noexcept;

  std::unique_ptr<qft::market::MarketDataPort> port_;
  // IO 线程 -> UI 线程。满时丢弃，不阻塞收包；丢弃数由端口侧统计并显示在状态栏。
  qft::market::BoundedQueue<qft::market::MarketTick> ticks_;
  qft::market::BarAggregator aggregator_;
  QTimer* drain_timer_ = nullptr;

  bool running_ = false;
  bool healthy_ = false;      // 上次观测到的状态是否可用（只在 UI 线程改）
  bool ever_healthy_ = false;
  qint64 gap_start_ns_ = 0;   // 0 表示当前没有未闭合的缺口
  std::size_t gap_count_ = 0;
  std::atomic<qint64> latency_ns_{0};
  std::atomic<qint64> latency_raw_ns_{0};
  std::atomic<qint64> clock_offset_ns_{0};  // 观测到的最小 arrival-event，近似本机时钟偏差
  QString symbol_;
  QString last_error_;
  std::filesystem::path gap_log_dir_;
};
