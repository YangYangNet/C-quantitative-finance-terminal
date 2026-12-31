#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/engine/types.hpp"
#include "qft/market/types.hpp"

namespace qft::engine {

struct Position {
  std::string symbol;
  std::int64_t qty{0};
  core::Money cost_basis{};  // 含买入费用的持仓总成本
  core::Price last{};        // 最新真实价（用于盯市）
};

// 虚拟账本：资金完全虚拟、不接任何真实交易通道；任何时刻可盯市。
class VirtualLedger {
 public:
  explicit VirtualLedger(core::Money initial_cash);

  // 按真实最新价盯市；与决策是否运行无关，不产生任何决策或成交。
  void mark(const std::string& symbol, core::Price last);

  [[nodiscard]] bool can_buy(core::Money cost) const noexcept { return cash_ >= cost; }

  // 成交结算：只接受已校验的 VirtualFill。
  core::Result<core::Money> apply(const VirtualFill& fill);

  [[nodiscard]] core::Money initial_cash() const noexcept { return initial_cash_; }
  [[nodiscard]] core::Money cash() const noexcept { return cash_; }
  [[nodiscard]] core::Money realized() const noexcept { return realized_; }
  [[nodiscard]] core::Money unrealized() const noexcept;
  [[nodiscard]] core::Money equity() const noexcept;
  [[nodiscard]] std::int64_t position_qty(const std::string& symbol) const noexcept;
  // 可卖数量：开启 T+1 时扣除当日买入的股份，否则等于持仓数量。
  [[nodiscard]] std::int64_t sellable_qty(const std::string& symbol,
                                          core::Timestamp ts) const noexcept;
  void set_t_plus_one(bool on) noexcept { t_plus_one_ = on; }
  [[nodiscard]] bool t_plus_one() const noexcept { return t_plus_one_; }
  [[nodiscard]] const std::map<std::string, Position>& positions() const noexcept {
    return positions_;
  }

 private:
  struct BoughtToday {
    std::int64_t day{0};
    std::int64_t qty{0};
  };

  core::Money initial_cash_;
  core::Money cash_;
  core::Money realized_;
  std::map<std::string, Position> positions_;
  std::map<std::string, BoughtToday> bought_;
  bool t_plus_one_{false};
};

// 涨跌停价带：按昨收与板块规则（主板 10%、创业板/科创板 20%、北交所 30%）计算；
// 无法判定（昨收非正、代码不识别）返回 false，调用方不得借此猜测默认值。
struct PriceBand {
  core::Price lower{};
  core::Price upper{};
};
[[nodiscard]] bool price_band_of(const std::string& symbol, core::Price prev_close,
                                 PriceBand& out) noexcept;
// 北京时间的自然日序号（用于 T+1 判定）。
[[nodiscard]] std::int64_t beijing_day_of(core::Timestamp ts) noexcept;

struct StepResult {
  std::vector<VirtualFill> fills;
  std::vector<TrainingSample> samples;
  std::vector<Rejection> rejections;
};

// 虚拟成交模型：决策挂起，由下一笔严格更晚的真实行情按显式假设结算。
// 决策停止期间：不结算、不产生新成交与样本，并丢弃未成交挂起决策（恢复不补算）。
class PaperBroker {
 public:
  PaperBroker(VirtualLedger& ledger, FillAssumptions assumptions);

  [[nodiscard]] core::VoidResult submit(const Decision& decision);
  [[nodiscard]] StepResult on_quote(const market::Quote& quote, bool decision_running);
  // 下一根开盘成交规则：Bar 封口时按开盘价结算满足条件的挂起决策。
  [[nodiscard]] StepResult on_bar(const market::Bar& bar, bool decision_running);
  // 停止决策：作废所有未成交挂起决策（恢复后不补算）。
  void discard_pending() noexcept { pending_.clear(); }
  [[nodiscard]] std::size_t pending_count() const noexcept { return pending_.size(); }
  [[nodiscard]] const FillAssumptions& assumptions() const noexcept { return assumptions_; }

 private:
  bool settle(const Decision& decision, core::Price base_price, core::Timestamp ts,
              StepResult& out);
  // 规则拒单：整手、T+1、涨跌停、持仓/资金；通过返回 true。
  [[nodiscard]] bool precheck(const Decision& decision, std::int64_t qty, core::Price base_price,
                              core::Timestamp ts, StepResult& out);

  VirtualLedger& ledger_;
  FillAssumptions assumptions_;
  std::vector<Decision> pending_;
  std::map<std::string, core::Price> prev_close_;
  std::uint64_t sample_seq_{0};
};

}  // namespace qft::engine
