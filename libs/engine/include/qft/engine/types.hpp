#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "qft/core/types.hpp"

namespace qft::engine {

enum class DecisionAction : std::uint8_t { buy, sell, exit, hold };

[[nodiscard]] constexpr std::string_view to_string(DecisionAction action) noexcept {
  switch (action) {
    case DecisionAction::buy: return "BUY";
    case DecisionAction::sell: return "SELL";
    case DecisionAction::exit: return "EXIT";
    case DecisionAction::hold: return "HOLD";
  }
  return "HOLD";
}

// 成交假设是沙盒与现实之间唯一的失真源，必须显式配置并随记录披露。
struct FillAssumptions {
  std::int64_t slippage_bps{2};  // 成交价滑点，基点
  std::int64_t fee_bps{3};       // 手续费率，基点
  core::Money min_fee{core::money_from_raw(0)};
};

// 模型唯一输出：只表达意图，不直接改账本。
struct Decision {
  std::string decision_id;
  core::Timestamp ts{0};
  std::string symbol;
  DecisionAction action{DecisionAction::hold};
  std::int64_t qty{0};
  std::string reason;
  std::string model_version;
};

struct VirtualFill {
  std::string decision_id;
  core::Timestamp decision_ts{0};
  core::Timestamp ts{0};  // 成交时刻，必须严格晚于 decision_ts
  std::string symbol;
  DecisionAction action{DecisionAction::buy};
  std::int64_t qty{0};
  core::Price price{};  // 含滑点的虚拟成交价
  core::Money fee{};
  core::Money realized_pnl{};
};

struct Rejection {
  std::string decision_id;
  std::string reason;
};

// 每次抛出虚拟持仓沉淀的带真实结果样本。
struct TrainingSample {
  std::string sample_id;
  std::string decision_id;
  core::Timestamp ts{0};
  std::string symbol;
  core::Price fill_price{};
  std::int64_t qty{0};
  std::string reason;
  FillAssumptions assumptions{};
  core::Money realized_pnl{};
};

}  // namespace qft::engine
