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
  int volume_multiple = 0;  // CThostFtdcInstrumentField::VolumeMultiple
};

struct CtpDepthMarketData {
  std::string symbol;
  std::string action_day;   // CTP ActionDay（YYYYMMDD，自然日），用来拼 ts
  std::string trading_day;  // CTP TradingDay（YYYYMMDD），仅作夜盘归属/结算元数据
  std::string update_time;  // CTP UpdateTime（HH:MM:SS）
  std::int32_t update_millisec = 0;
  double last_price = 0.0;
  std::int64_t volume = 0;          // CTP 当日累计成交量（手）
  double turnover = 0.0;            // CTP 当日累计成交额（元）；真实行情 API 自带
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
  std::int64_t last_price_raw = 0;   // CTP LastPrice，1e-8 定点；权威成交价
  std::int64_t volume_delta = 0;     // 差分成交量（手）
  int volume_multiple = 1;           // 合约乘数，来自 CTP 合约表
  std::int64_t turnover_delta = 0;   // 价格 × 手数 × 乘数，1e-8 定点成交额
  std::int64_t open_interest = 0;    // 当日持仓水平（绝对值），bar 用这个字段
  std::int64_t open_interest_delta = 0;  // 仅用于减仓监控，不能当水平值累加进 bar
};

// 用 CTP ActionDay（实际自然日）+ UpdateTime + UpdateMillisec 生成 epoch ns。
// TradingDay 是结算归属元数据（周五夜盘属于下周一），不能拿来拼时间轴：
// 那样 12-04 21:00 会落到 12-07 21:00，次日 09:00 反而向前回退。
[[nodiscard]] std::optional<std::int64_t> ctp_session_time_ns(
    std::string_view action_day, std::string_view update_time,
    std::int32_t update_millisec) noexcept;

// double 价格 -> 1e-8 定点；非有限值或溢出返回 nullopt。
[[nodiscard]] std::optional<std::int64_t> ctp_price_to_raw(double price) noexcept;

// CTP InstrumentName 是 GBK 字节；UI 必须用 UTF-8。非法序列返回 nullopt。
[[nodiscard]] std::optional<std::string> gbk_to_utf8(std::string_view bytes);

}  // namespace qft::market_ctp
