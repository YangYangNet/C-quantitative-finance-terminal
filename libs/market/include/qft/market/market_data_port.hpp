#pragma once

#include <qft/core/result.hpp>

#include <cstdint>
#include <string>

// 行情端口：与 BrokerPort 对称的 start/stop/state/set_sink 生命周期。
// 适配器在 IO 线程产出 tick 与快照；UI 只读快照，不直接持有交易所连接。
namespace qft::market {

enum class FeedState : std::uint8_t {
  Disconnected,
  Connecting,
  Connected,
  Subscribed,
  Stale,
  Failed
};

struct FeedStats {
  std::uint64_t msgs_total = 0;
  std::uint64_t msgs_per_sec = 0;
  std::uint64_t decode_errors = 0;
  std::uint64_t reconnect_count = 0;
  std::uint64_t dropped_ticks = 0;        // 有界队列满时丢弃
  std::uint64_t timestamp_regressions = 0;  // 时间戳回退次数（必须能被 UI 观测）
  std::uint64_t snapshots = 0;               // 已推送给 UI 的快照数
  std::uint64_t timer_ticks = 0;             // 快照定时器实际触发次数
  std::int64_t last_msg_ts = 0;
};

struct MarketTick {
  std::int64_t ts = 0;  // UTC ns（交易所事件时间）
  std::string symbol;
  std::int64_t bid_price_raw = 0;  // 1e-8 定点
  std::int64_t bid_qty_raw = 0;
  std::int64_t ask_price_raw = 0;
  std::int64_t ask_qty_raw = 0;
};

struct MarketSnapshot {
  std::int64_t ts = 0;
  std::string symbol;
  std::int64_t bid_price_raw = 0;
  std::int64_t ask_price_raw = 0;
};

// 交易所已聚合好的 K 线。与 bookTicker 自算 bar 严格区分：
// - ts 为开盘时间（交易所 t），close_ts 一律写成 ts + interval（右开区间）；
// - volume/turnover 是交易所给的成交量/成交额，不是买一卖一挂单量；
// - event_ts 为交易所 E，仅用于延迟测量，不能当 bar 时间。
struct KlineRow {
  std::int64_t ts = 0;
  std::int64_t close_ts = 0;
  std::int64_t event_ts = 0;
  std::string symbol;
  std::string interval;
  std::int64_t open = 0;
  std::int64_t high = 0;
  std::int64_t low = 0;
  std::int64_t close = 0;
  std::int64_t volume = 0;
  std::int64_t turnover = 0;
  bool closed = false;
};

// 交易所逐笔归并为成交事件（<symbol>@aggTrade）。用于与 kline 交叉对拍：
// ts 取成交时间 T，price/qty 均为 1e-8 定点；trade_id 用于恢复乱序到达。
struct AggTradeRow {
  std::int64_t ts = 0;
  std::int64_t event_ts = 0;
  std::string symbol;
  std::int64_t trade_id = 0;
  std::int64_t price = 0;
  std::int64_t qty = 0;
  bool buyer_maker = false;
};

class MarketDataSink {
 public:
  virtual ~MarketDataSink() = default;
  virtual void on_state(FeedState state) noexcept = 0;
  virtual void on_tick(const MarketTick& tick) noexcept = 0;       // IO 线程，必须非阻塞
  virtual void on_snapshot(const MarketSnapshot& snap) noexcept = 0;  // ≤30Hz
  // 默认空实现：只订阅 bookTicker 的端口/UI 不需要处理 K 线与成交。
  virtual void on_kline(const KlineRow&) noexcept {}
  virtual void on_agg_trade(const AggTradeRow&) noexcept {}
};

class MarketDataPort {
 public:
  virtual ~MarketDataPort() = default;
  virtual qft::core::Result<void> start() = 0;
  virtual void stop() noexcept = 0;
  virtual qft::core::Result<void> subscribe(const std::string& stream) = 0;
  virtual void unsubscribe(const std::string& stream) = 0;
  virtual void set_sink(MarketDataSink* sink) = 0;
  [[nodiscard]] virtual FeedState state() const noexcept = 0;
  [[nodiscard]] virtual FeedStats stats() const noexcept = 0;
  [[nodiscard]] virtual MarketSnapshot snapshot() const noexcept = 0;
};

inline const char* feed_state_name(FeedState state) noexcept {
  switch (state) {
    case FeedState::Disconnected: return "disconnected";
    case FeedState::Connecting: return "connecting";
    case FeedState::Connected: return "connected";
    case FeedState::Subscribed: return "subscribed";
    case FeedState::Stale: return "stale";
    case FeedState::Failed: return "failed";
  }
  return "unknown";
}

}  // namespace qft::market
