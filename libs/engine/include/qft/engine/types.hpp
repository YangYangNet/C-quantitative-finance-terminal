#pragma once

#include <cstdint>
#include <string>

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

// 成交价规则：全部显式可配并写入每条决策记录与每轮档案。
enum class FillPricing : std::uint8_t {
  next_quote = 0,     // 下一笔严格更晚的真实行情最新价
  next_bar_open = 1,  // 下一根已封口 Bar 的开盘价
  limit = 2           // 限价：买入 <= 限价、卖出/撤出 >= 限价才成交
};

[[nodiscard]] constexpr std::string_view to_string(FillPricing p) noexcept {
  switch (p) {
    case FillPricing::next_quote: return "next_quote";
    case FillPricing::next_bar_open: return "next_bar_open";
    case FillPricing::limit: return "limit";
  }
  return "next_quote";
}

// A 股现实约束开关：默认全部关闭（保持通用回测语义）；
// 桌面端与 CLI 默认开启，并在每条决策/拒绝记录与实验档案中显式披露。
struct TradingRules {
  bool enforce_lot_size{false};      // 买入数量必须为 lot_size 整数倍；卖出允许零股
  std::int64_t lot_size{100};        // 1 手股数
  bool t_plus_one{false};            // 当日买入的股份当日不可卖出
  bool price_limit{false};           // 涨停不可买、跌停不可卖（按昨收与板块涨跌幅）
};

// 成交假设是沙盒与现实之间唯一的失真源，必须显式配置并随记录披露。
struct FillAssumptions {
  std::int64_t slippage_bps{2};  // 成交价滑点，基点
  std::int64_t fee_bps{3};       // 手续费率，基点
  core::Money min_fee{core::money_from_raw(0)};
  std::int64_t max_volume_ratio_bps{0};  // 成交量占比上限（基点）；0 表示不限制
  FillPricing pricing{FillPricing::next_quote};
  TradingRules rules{};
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
  core::Price limit_price{};  // pricing == limit 时的限价；0 表示不适用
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
