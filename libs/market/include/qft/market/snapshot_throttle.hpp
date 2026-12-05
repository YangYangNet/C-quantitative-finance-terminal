#pragma once

#include <qft/market/market_data_port.hpp>

#include <cstdint>
#include <mutex>
#include <optional>

// 快照节流 + 时间戳单调性闸门。IO 线程每次 tick 调 observe()，UI 定时器
// （默认 30Hz）调 take()。回退的时间戳直接拒绝，UI 永远不会看到"闪回"。
namespace qft::market {

class SnapshotThrottle {
 public:
  // 间隔向下取整到毫秒，和 UI 的 QTimer(1000/hz ms) 对齐；否则 33ms 定时器
  // 会周期性地早于 33.333ms 的节流窗口，导致约 1/3 的快照被误判为"太快"。
  explicit SnapshotThrottle(int hz = 30)
      : interval_ns_((1'000'000'000LL / (hz > 0 ? hz : 30) / 1'000'000LL) * 1'000'000LL) {}

  bool observe(const MarketSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (snapshot.ts < last_ts_) {
      ++regressions_;
      return false;
    }
    last_ts_ = snapshot.ts;
    latest_ = snapshot;
    ++observed_;
    return true;
  }

  std::optional<MarketSnapshot> take(std::int64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (now_ns < next_due_ns_) return std::nullopt;
    next_due_ns_ = now_ns + interval_ns_;
    return latest_;
  }

  [[nodiscard]] MarketSnapshot latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
  }

  // 断连时调用：旧快照不能留在 latest_ 里被 30Hz 定时器反复当成"新快照"推送，
  // 否则 snapshots 会远超 msgs_total，且 UI 会在断流期间一直显示旧价格。
  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    latest_ = MarketSnapshot{};
    last_ts_ = 0;
    next_due_ns_ = 0;
  }

  [[nodiscard]] std::uint64_t regressions() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return regressions_;
  }

  [[nodiscard]] std::uint64_t observed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return observed_;
  }

 private:
  std::int64_t interval_ns_ = 0;
  std::int64_t next_due_ns_ = 0;
  std::int64_t last_ts_ = 0;
  std::uint64_t regressions_ = 0;
  std::uint64_t observed_ = 0;
  MarketSnapshot latest_{};
  mutable std::mutex mutex_;
};

}  // namespace qft::market
