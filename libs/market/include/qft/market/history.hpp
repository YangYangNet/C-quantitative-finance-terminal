#pragma once

#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/market/types.hpp"

namespace qft::market {

// 拉取腾讯公开历史 K 线（未复权）并解析为已封口 Bar：
// - 分钟周期走 mkline（m1/m5/m15/m60），日线走 fqkline（day，不带复权）；
// - 只保留周期已结束的 Bar（正在形成的最后一根丢弃，留给实时聚合封口）；
// - Bar.ts 统一为周期起始时间（UTC 纳秒），与 BarAggregator 口径一致。
[[nodiscard]] core::Result<std::vector<Bar>> fetch_tencent_history(const std::string& symbol,
                                                                   Timeframe tf,
                                                                   int limit = 320);

// 纯解析入口：不访问网络，便于用真实返回样本做确定性测试。
[[nodiscard]] core::Result<std::vector<Bar>> parse_tencent_kline(const std::string& payload,
                                                                 const std::string& symbol,
                                                                 Timeframe tf,
                                                                 core::Timestamp now_ts);

}  // namespace qft::market
