#pragma once

#include <string_view>
#include <unordered_map>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/market/types.hpp"

namespace qft::market {

// 解析腾讯 A 股公开行情原文（`v_sh600519="...";` 可含多只）。
// 字段口径由真实返回与新浪行情交叉核对确定，不使用浮点累加。
[[nodiscard]] core::Result<std::vector<Quote>> parse_tencent_quotes(std::string_view payload);

// 北京时间 YYYYMMDDHHMMSS → UTC 纳秒；非法日期时间返回错误。
[[nodiscard]] core::Result<core::Timestamp> parse_cst_timestamp(std::string_view text);

// 质量把关：只标记不改价，绝不插值补价。
class QualityGate {
 public:
  QualityGate(core::Timestamp max_stale_ns = 10'000'000'000LL,
              core::Timestamp max_gap_ns = 300'000'000'000LL,
              double max_jump_ratio = 0.10);

  // observed_ts 由调用方注入（真实行情到达时间），不读取系统时钟。
  [[nodiscard]] Quote inspect(const Quote& q, core::Timestamp observed_ts);

 private:
  struct State {
    core::Timestamp last_ts{0};
    core::Price last_price{};
    bool seen{false};
  };
  std::unordered_map<std::string, State> states_;
  core::Timestamp max_stale_ns_;
  core::Timestamp max_gap_ns_;
  double max_jump_ratio_;
};

// 按北京时间边界聚合；只在进入下一周期时封口输出上一根 Bar。
class BarAggregator {
 public:
  explicit BarAggregator(Timeframe tf);

  [[nodiscard]] std::vector<Bar> on_quote(const Quote& q);

 private:
  struct Working {
    Bar bar;
    std::int64_t first_volume{0};
  };
  Timeframe tf_;
  std::unordered_map<std::string, Working> working_;
};

}  // namespace qft::market
