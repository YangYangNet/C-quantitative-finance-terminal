#pragma once

#include <qft/market/market_data_port.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// CTP 采集层的纯数据类型。不依赖厂商头文件，也不污染 qft::market 的 ABI：
// 累计量差分、会话时间、GBK 名称都先落在这里，再映射成 MarketTick。
namespace qft::market_ctp {

struct CtpLoginConfig {
  std::string front_address;
  std::string broker_id;
  std::string user_id;
  std::string password;
  std::string app_id;
  std::string auth_code;
};

struct CtpInstrument {
  std::string symbol;
  std::string exchange;
  std::string name_gbk;  // CTP 原始 GBK 字节，义项由 gbk_to_utf8 转换
};

struct CtpDepthMarketData {
  std::string symbol;
  std::string trading_day;  // CTP TradingDay（YYYYMMDD），夜盘归属权威字段
  std::string update_time;  // CTP UpdateTime（HH:MM:SS）
  std::int32_t update_millisec = 0;
  double last_price = 0.0;
  std::int64_t volume = 0;          // CTP 当日累计成交量
  std::int64_t open_interest = 0;   // CTP 当日累计持仓量
  double bid_price1 = 0.0;
  double ask_price1 = 0.0;
  std::int32_t bid_volume1 = 0;
  std::int32_t ask_volume1 = 0;
};

// 采集层对外 richer tick：MarketTick 保持原 ABI 不变，CTP 专有字段单独放这里。
struct CtpTick {
  qft::market::MarketTick base;
  std::string trading_day;
  std::string instrument_name_utf8;
  std::int64_t volume_delta = 0;
  std::int64_t open_interest_delta = 0;
};

// 用 TradingDay + UpdateTime + UpdateMillisec 生成会话时间键（epoch ns）。
// 注意：这里把 CTP 给的 TradingDay 当日期直接编码，夜盘不自行推算自然日；
// 它保证同一交易日内严格递增，但不是实时延迟测量用的墙上时钟。
[[nodiscard]] std::optional<std::int64_t> ctp_session_time_ns(
    std::string_view trading_day, std::string_view update_time,
    std::int32_t update_millisec) noexcept;

// double 价格 -> 1e-8 定点；非有限值或溢出返回 nullopt。
[[nodiscard]] std::optional<std::int64_t> ctp_price_to_raw(double price) noexcept;

// CTP InstrumentName 是 GBK 字节；UI 必须用 UTF-8。非法序列返回 nullopt。
[[nodiscard]] std::optional<std::string> gbk_to_utf8(std::string_view bytes);

}  // namespace qft::market_ctp
