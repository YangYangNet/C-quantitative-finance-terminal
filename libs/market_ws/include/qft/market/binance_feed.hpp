#pragma once

#include <qft/market/binance.hpp>
#include <qft/market/bounded_queue.hpp>
#include <qft/market/market_data_port.hpp>
#include <qft/market/snapshot_throttle.hpp>

#include <memory>

// Binance 公共行情端口：独立 IO 线程内完成 WS 握手、收包与 30Hz 快照推送。
// Qt 类型全部藏在 Impl 里，公共头不引入 Qt 依赖。
namespace qft::market {

class BinancePort final : public MarketDataPort {
 public:
  explicit BinancePort(BinanceConfig config);
  ~BinancePort() override;

  [[nodiscard]] qft::core::Result<void> start() override;
  void stop() noexcept override;
  [[nodiscard]] qft::core::Result<void> subscribe(const std::string& stream) override;
  void unsubscribe(const std::string& stream) override;
  void set_sink(MarketDataSink* sink) override;
  [[nodiscard]] FeedState state() const noexcept override;
  [[nodiscard]] FeedStats stats() const noexcept override;
  [[nodiscard]] MarketSnapshot snapshot() const noexcept override;

  [[nodiscard]] BoundedQueue<MarketTick>& tick_queue() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace qft::market
