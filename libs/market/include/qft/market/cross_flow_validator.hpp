#pragma once

#include <qft/market/market_data_port.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// 真正的交叉流对拍：同一分钟的 aggTrade 逐笔成交累加出的 OHLCV，与交易所
// kline_1m 的 o/h/l/c/v/q 比较。它覆盖解析器字段错、时间桶错、单位错三类问题，
// 与"官方 BarRow → JSON → parse → 比回原值"的往返测试不是一回事。
namespace qft::market {

struct CrossFlowMismatch {
  std::int64_t ts = 0;
  std::string symbol;
  std::string field;
  std::int64_t kline_value = 0;
  std::int64_t from_trades = 0;
};

struct CrossFlowStats {
  std::size_t minutes_with_both = 0;
  std::size_t matched_minutes = 0;
  std::size_t trades = 0;
  std::size_t mismatch_count = 0;
  std::vector<CrossFlowMismatch> mismatches;  // 最多保留 200 条，避免刷屏
};

class CrossFlowValidator {
 public:
  explicit CrossFlowValidator(std::int64_t interval_ns = 60LL * 1'000'000'000LL);

  void on_agg_trade(const AggTradeRow& trade);
  void on_kline(const KlineRow& row);

  // 订阅开始时所在分钟的成交只收到后半段，不能算对拍失败。设置为本地
  // 墙上时钟（ns）后，开盘时间早于它的 kline 会被跳过。
  void set_start_ts(std::int64_t ts_ns) { start_ts_ = ts_ns; }
  // 断线/Stale 期间所在分钟的成交不完整，同样跳过。
  void mark_gap(std::int64_t ts_ns);

  // 比较所有同时有闭合 kline 与成交的分钟；不在收到 kline 的瞬间比较，
  // 以免分钟边界的成交晚到造成误报。
  [[nodiscard]] CrossFlowStats finish() const;
  void clear();

 private:
  struct Trade {
    std::int64_t id = 0;
    std::int64_t price = 0;
    std::int64_t qty = 0;
  };
  using Key = std::pair<std::string, std::int64_t>;  // (symbol, 分钟开盘 ns)

  std::int64_t interval_ns_ = 0;
  std::int64_t start_ts_ = 0;
  std::set<std::int64_t> gap_minutes_;
  std::map<Key, std::vector<Trade>> trades_;
  std::map<Key, KlineRow> klines_;
};

}  // namespace qft::market
