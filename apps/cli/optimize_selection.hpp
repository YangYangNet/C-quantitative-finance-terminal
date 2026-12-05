#pragma once

#include <qft/engine/engine.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

// optimize 的候选排序口径。放在头文件里是为了让排序规则可以被单元测试
// 直接覆盖，而不必启动完整的 CLI / 数据加载流程。
namespace qft::cli {

struct OptimizeCandidate {
  std::int64_t fast = 0;
  std::int64_t slow = 0;
  double ret = 0.0;
  double drawdown = 0.0;
  double score = 0.0;
  qft::engine::EndReason ended_reason = qft::engine::EndReason::EndOfFeed;
  std::size_t bars_processed = 0;
  std::size_t termination_bar = 0;
};

inline std::string end_reason_name(qft::engine::EndReason reason) {
  switch (reason) {
    case qft::engine::EndReason::ArithmeticSaturated: return "arithmetic_saturated";
    case qft::engine::EndReason::LookaheadViolation: return "lookahead_violation";
    case qft::engine::EndReason::InsufficientCash: return "insufficient_cash";
    case qft::engine::EndReason::EndOfFeed: return "end_of_feed";
  }
  return "unknown";
}

// 数值溢出/未来函数意味着结果不可信，必须淘汰；资金不足是"策略在真实成本下
// 破产"的有效观测，不能被丢弃，只能排在正常结束的候选之后。
inline bool is_hard_error(qft::engine::EndReason reason) {
  return reason == qft::engine::EndReason::ArithmeticSaturated ||
         reason == qft::engine::EndReason::LookaheadViolation;
}

inline bool is_bankrupt(const OptimizeCandidate& c) {
  return c.ended_reason == qft::engine::EndReason::InsufficientCash;
}

// a 是否应排在 b 前面：正常结束 > 破产；同为破产时活得久的优先；最后比目标值。
inline bool prefer_candidate(const OptimizeCandidate& a, const OptimizeCandidate& b) {
  if (is_bankrupt(a) != is_bankrupt(b)) return !is_bankrupt(a);
  if (is_bankrupt(a) && a.bars_processed != b.bars_processed) {
    return a.bars_processed > b.bars_processed;
  }
  return a.score > b.score;
}

}  // namespace qft::cli
