#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/core/types.hpp"

namespace qft::market {

// 交易时段：北京时间当日分钟数 [start_min, end_min)；end_min <= start_min 表示跨午夜夜盘。
struct TradingSession {
  int start_min{0};
  int end_min{0};
  [[nodiscard]] bool crosses_midnight() const noexcept { return end_min <= start_min; }
};

// 合约元数据：缺失即明确失败，绝不猜默认值。
struct Instrument {
  std::string code;       // 规范代码，如 sh600519
  std::string exchange;   // SH / SZ / BJ
  std::string name;
  std::string product;    // stock / index / etf ...
  std::string industry;   // 行业（可选列；未登记为空）
  double market_cap_yi{0.0};  // 总市值（亿元，登记时点；0 表示未登记）
  std::int64_t multiplier{1};
  core::Price tick_size{};
  std::int64_t lot_size{100};
  std::int64_t list_date{0};    // YYYYMMDD，0 表示未登记
  std::int64_t delist_date{0};  // YYYYMMDD，0 表示未退市
  std::vector<TradingSession> sessions;
};

class InstrumentRegistry {
 public:
  static core::Result<InstrumentRegistry> load_csv(const std::string& path);
  [[nodiscard]] const Instrument* find(const std::string& code) const;
  // 元数据缺失时返回错误（错误信息含合约代码），不返回默认值。
  [[nodiscard]] core::Result<Instrument> require(const std::string& code) const;
  [[nodiscard]] const std::map<std::string, Instrument>& all() const noexcept { return items_; }
  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }

 private:
  std::map<std::string, Instrument> items_;
};

// 交易日历：周末 + 节假日表；支持夜盘归属下一交易日。
class TradingCalendar {
 public:
  TradingCalendar() = default;
  // 读取节假日 CSV（每行 YYYYMMDD 或 YYYY-MM-DD，可含表头/注释）；文件不存在返回错误。
  static core::Result<TradingCalendar> load_csv(const std::string& path);

  void add_holiday(std::int64_t yyyymmdd);
  [[nodiscard]] bool is_trading_day(std::int64_t yyyymmdd) const;
  // 时间戳所属交易日（YYYYMMDD）；非交易时段或非交易日返回空串。
  [[nodiscard]] std::string trading_day_of(core::Timestamp ts, const Instrument& inst) const;
  // 该时刻是否处于可交易时段（按合约时段 + 交易日历，夜盘正确跨日）。
  [[nodiscard]] bool is_open(core::Timestamp ts, const Instrument& inst) const;

 private:
  std::vector<std::int64_t> holidays_;
};

// 规范代码：600519 / 600519.SH / sh600519 → sh600519；无法识别返回空串。
[[nodiscard]] std::string normalize_symbol(const std::string& raw);
// 北京时间 YYYYMMDD 的交易日偏移（delta 为自然日偏移），用于节假日/周末跳过。
[[nodiscard]] std::int64_t shift_yyyymmdd(std::int64_t yyyymmdd, int delta_days);
[[nodiscard]] int weekday_of(std::int64_t yyyymmdd);

}  // namespace qft::market
