#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "qft/core/result.hpp"
#include "qft/engine/paper_broker.hpp"
#include "qft/engine/types.hpp"
#include "qft/market/tencent_quote.hpp"
#include "qft/market/types.hpp"
#include "qft/strategy/strategy.hpp"

namespace qft::strategy {

struct RunConfig {
  core::Money initial_cash{core::money_from_raw(0)};
  engine::FillAssumptions assumptions{};
  market::Timeframe timeframe{market::Timeframe::m1};
  // 定时回调间隔（纳秒）；0 表示关闭。
  std::int64_t timer_interval_ns{0};
  // 重启时恢复模型内部状态的序列化字符串（空表示全新状态）。
  std::string initial_state;
  // 允许模型做决策的标的白名单；为空表示全部标的。非白名单标的（如指数）
  // 仍会聚合 Bar 供图表/档案使用，但不会触发 on_bar 决策与虚拟成交。
  std::set<std::string> strategy_symbols;
};

// 决策时刻的真实价格证据与模型输入窗口（供实验档案回溯）。
struct DecisionInputSnapshot {
  std::string decision_id;
  market::Quote quote{};
  std::vector<market::Bar> bars;
};

// 一次运行的全部可回放产物；fingerprint 用于确定性校验。
struct RunResult {
  std::vector<engine::Decision> decisions;
  std::vector<engine::VirtualFill> fills;
  std::vector<engine::TrainingSample> samples;
  std::vector<engine::Rejection> rejections;
  std::vector<market::Bar> bars;
  std::vector<market::Quote> flagged_quotes;
  std::vector<std::string> logs;
  std::vector<DecisionInputSnapshot> decision_inputs;
  std::size_t quotes_processed{0};
  core::Money final_cash{};
  core::Money final_equity{};
  std::string final_state;       // 停止时模型内部状态
  bool model_disabled{false};    // 回调抛出异常后被隔离禁用
  std::string disabled_reason;   // 隔离原因

  [[nodiscard]] std::string fingerprint() const;
};

// 实时沙盒编排器：行情始终流入并盯市；决策引擎开关只控制「模型是否对新价格决策」。
class SandboxRunner {
 public:
  SandboxRunner(RunConfig config, Strategy& strategy, ParamSet params);

  [[nodiscard]] core::VoidResult start();
  [[nodiscard]] core::VoidResult on_quote(const market::Quote& quote);
  [[nodiscard]] core::VoidResult stop();

  void set_decision_running(bool running) noexcept;
  [[nodiscard]] bool decision_running() const noexcept { return running_; }

  // 用真实历史已封口 Bar 预热模型输入窗口（只进历史窗口，不产生决策、不进指纹与档案）。
  void warmup_history(std::vector<market::Bar> bars);

  [[nodiscard]] const RunResult& result() const noexcept { return result_; }
  [[nodiscard]] const engine::VirtualLedger& ledger() const noexcept { return ledger_; }
  [[nodiscard]] const ParamSet& params() const noexcept { return params_; }
  [[nodiscard]] std::size_t pending_orders() const noexcept { return broker_.pending_count(); }

 private:
  StrategyContext make_context();
  void publish(engine::DecisionAction action, const std::string& symbol, std::int64_t qty,
               std::string reason);
  void publish_target(const std::string& symbol, std::int64_t target, std::string reason);
  void disable_model(const std::string& reason);
  void absorb(engine::StepResult&& step);
  void notify_fills(std::size_t from_index, std::size_t to_index);
  void maybe_timer();

  RunConfig config_;
  Strategy& strategy_;
  ParamSet params_;
  market::QualityGate gate_;
  market::BarAggregator aggregator_;
  engine::VirtualLedger ledger_;
  engine::PaperBroker broker_;
  std::vector<market::Bar> closed_bars_;
  RunResult result_;
  core::Timestamp now_ts_{0};
  core::Timestamp next_timer_ts_{0};
  market::Quote last_clean_quote_{};
  std::vector<market::Bar> last_history_;
  std::uint64_t decision_seq_{0};
  bool started_{false};
  bool finished_{false};
  bool running_{true};
};
}  // namespace qft::strategy
