#pragma once

#include <qft/core/time.hpp>
#include <qft/market/market_data_port.hpp>
#include <qft/storage/bar_store.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

// tick -> 固定周期 bar 聚合器。输出 qft::storage::BarRow，与回测/数据湖同 schema，
// 不另造结构。按 UTC 时间整除分桶（1m/5m/15m/1h...），跨交易日归属由 TradingDay
// 决定（夜盘 cutover），因此 bar 的 year 分区也跟随交易日而非自然年。
namespace qft::market {

class BarAggregator {
 public:
  explicit BarAggregator(std::chrono::milliseconds interval = std::chrono::minutes{1},
                         qft::core::TradingCalendar calendar = {});

  // 喂一笔 tick；返回被这笔 tick "挤闭合"的上一根 bar（换桶时），否则 nullopt。
  // 价格用 1e-8 定点 raw；volume 累加 bid_qty + ask_qty（bookTicker 的可见挂单量）。
  [[nodiscard]] std::optional<qft::storage::BarRow> feed(const MarketTick& tick);

  // 停止时吐出末根（不足一个周期也落盘），之后内部状态清空。
  [[nodiscard]] std::optional<qft::storage::BarRow> finish();

  // 当前桶尚未闭合的 bar（只读副本）。实时 UI 用它渲染"正在走"的末根，
  // 不消费内部状态；feed()/finish() 的语义不变。
  [[nodiscard]] std::optional<qft::storage::BarRow> current() const noexcept { return current_; }

  // bar 归属的交易日（夜盘 cutover 后归入下一日）；写盘层据此决定分区 year。
  [[nodiscard]] qft::core::TradingDay trading_day(std::int64_t ts_ns) const noexcept;

  [[nodiscard]] std::size_t bars_emitted() const noexcept { return emitted_; }

 private:
  [[nodiscard]] qft::storage::BarRow make_bar(const MarketTick& tick) const;

  std::chrono::milliseconds interval_;
  qft::core::TradingCalendar calendar_;
  std::optional<qft::storage::BarRow> current_;
  std::int64_t current_bucket_ = -1;
  std::size_t emitted_ = 0;
};

}  // namespace qft::market
