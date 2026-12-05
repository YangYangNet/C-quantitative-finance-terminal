#pragma once

#include <qft/market/market_data_port.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qft::market {

struct BinanceConfig {
  // 2026-03 起公共行情在 /public/ws 下；域名可配（testnet / 代理）。
  std::string base_url = "wss://fstream.binance.com/public/ws";
  std::string symbol = "BTCUSDT";
  std::vector<std::string> streams = {"bookTicker"};
  std::size_t queue_capacity = 65536;
  int snapshot_hz = 30;
};

[[nodiscard]] std::string websocket_url(const BinanceConfig& config);

// 从 JSON 取顶层字符串/数字字段。Binance 行情字段都是无转义的 ASCII 数字串，
// 这里只处理这种形态；含转义的复杂字符串返回 nullopt（解码错误计数）。
[[nodiscard]] std::optional<std::string_view> json_field(std::string_view json,
                                                         std::string_view key);

// 解析 <symbol>@bookTicker 事件。E 为交易所事件时间（ms），b/B/a/A 为
// 最优买价/买量/卖价/卖量，全部转 1e-8 定点。买价 >= 卖价视为异常快照。
// 注意：期货 bookTicker 带 E；Spot 的 <symbol>@bookTicker 没有 E/e/T（只有
// u/s/b/B/a/A）。本解析器要求 E，Spot bookTicker 会进 decode_errors——这是
// 已知的跨端点限制，见 docs/subsystems/market-data.md。
[[nodiscard]] std::optional<MarketTick> parse_book_ticker(std::string_view json,
                                                          std::string* error = nullptr);

// 解析 <symbol>@kline_<interval> 事件。字段来自交易所 k 对象：t/T/o/h/l/c/v/q/x。
// close_ts 按 t + interval 计算（右开区间），不采用交易所 T（闭区间末毫秒）。
[[nodiscard]] std::optional<KlineRow> parse_kline(std::string_view json,
                                                  std::string* error = nullptr);

// 组合流里的 "e" 字段：按事件类型分派，不能把 kline/aggTrade 当 bookTicker。
[[nodiscard]] bool is_kline_event(std::string_view json);
[[nodiscard]] bool is_agg_trade_event(std::string_view json);

// 解析 <symbol>@aggTrade 事件：E/T/s/a/p/q/m。T 为成交时间，p/q 为 1e-8 定点。
// 用于与 kline_1m 交叉对拍（成交价校 OHLC、成交量/额校 v/q）。
[[nodiscard]] std::optional<AggTradeRow> parse_agg_trade(std::string_view json,
                                                          std::string* error = nullptr);

}  // namespace qft::market
