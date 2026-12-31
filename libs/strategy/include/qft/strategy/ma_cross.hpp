#pragma once

#include "qft/strategy/strategy.hpp"
#include "qft/strategy/version_generated.hpp"

namespace qft::strategy {

// 双均线基线：只用于对照，不作为有效策略承诺。
// 参数：fast（快线窗口）、slow（慢线窗口）、lots（每次买入股数）。
class MaCrossStrategy final : public Strategy {
 public:
  [[nodiscard]] std::string_view name() const noexcept override { return "ma_cross"; }
  [[nodiscard]] std::string_view version() const noexcept override { return kMaCrossVersion; }
  [[nodiscard]] ParamSchema schema() const override;

  void on_start(StrategyContext& ctx) override;
  void on_bar(StrategyContext& ctx, const market::Bar& bar) override;

 private:
  std::int64_t fast_{5};
  std::int64_t slow_{20};
  std::int64_t lots_{100};
};

}  // namespace qft::strategy
