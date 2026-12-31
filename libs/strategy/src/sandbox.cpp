#include "qft/strategy/sandbox.hpp"

#include <algorithm>
#include <utility>

#include "qft/core/sha256.hpp"

namespace qft::strategy {

std::string RunResult::fingerprint() const {
  std::string digest;
  for (const auto& d : decisions) {
    digest += "D|" + d.decision_id + "|" + std::to_string(d.ts) + "|" + d.symbol + "|" +
              std::string(engine::to_string(d.action)) + "|" + std::to_string(d.qty) + "|" +
              d.reason + "|" + d.model_version + "\n";
  }
  for (const auto& f : fills) {
    digest += "F|" + f.decision_id + "|" + std::to_string(f.decision_ts) + "|" +
              std::to_string(f.ts) + "|" + f.symbol + "|" +
              std::string(engine::to_string(f.action)) + "|" + std::to_string(f.qty) + "|" +
              std::to_string(f.price.v.raw()) + "|" + std::to_string(f.fee.v.raw()) + "|" +
              std::to_string(f.realized_pnl.v.raw()) + "\n";
  }
  for (const auto& s : samples) {
    digest += "S|" + s.sample_id + "|" + s.decision_id + "|" + std::to_string(s.ts) + "|" +
              s.symbol + "|" + std::to_string(s.fill_price.v.raw()) + "|" +
              std::to_string(s.qty) + "|" + s.reason + "|" + std::to_string(s.realized_pnl.v.raw()) +
              "|" + std::to_string(s.assumptions.slippage_bps) + "|" +
              std::to_string(s.assumptions.fee_bps) + "\n";
  }
  for (const auto& r : rejections) {
    digest += "R|" + r.decision_id + "|" + r.reason + "\n";
  }
  return core::sha256_hex(digest);
}

SandboxRunner::SandboxRunner(RunConfig config, Strategy& strategy, ParamSet params)
    : config_(config),
      strategy_(strategy),
      params_(std::move(params)),
      gate_(),
      aggregator_(config_.timeframe),
      ledger_(config_.initial_cash),
      broker_(ledger_, config_.assumptions) {}

StrategyContext SandboxRunner::make_context() {
  StrategyContext ctx;
  ctx.now = [this] { return now_ts_; };
  ctx.position_qty = [this](const std::string& symbol) { return ledger_.position_qty(symbol); };
  ctx.cash = [this] { return ledger_.cash(); };
  ctx.equity = [this] { return ledger_.equity(); };
  ctx.history = [this](const std::string& symbol, std::size_t n) {
    std::vector<market::Bar> out;
    if (n == 0) return out;
    for (auto it = closed_bars_.rbegin(); it != closed_bars_.rend(); ++it) {
      if (it->symbol != symbol) continue;
      out.push_back(*it);
      if (out.size() == n) break;
    }
    std::reverse(out.begin(), out.end());
    last_history_ = out;
    return out;
  };
  ctx.publish = [this](engine::DecisionAction action, const std::string& symbol, std::int64_t qty,
                       std::string reason) { publish(action, symbol, qty, std::move(reason)); };
  ctx.param_int = [this](const std::string& key) { return params_.integer(key); };
  ctx.param_decimal = [this](const std::string& key) { return params_.decimal(key); };
  ctx.param_bool = [this](const std::string& key) { return params_.boolean(key); };
  ctx.log = [this](std::string_view msg) { result_.logs.emplace_back(msg); };
  return ctx;
}

void SandboxRunner::publish(engine::DecisionAction action, const std::string& symbol,
                            std::int64_t qty, std::string reason) {
  engine::Decision d;
  d.decision_id = "D-" + std::to_string(++decision_seq_);
  d.ts = now_ts_;
  d.symbol = symbol;
  d.action = action;
  d.qty = qty;
  d.reason = std::move(reason);
  d.model_version = std::string(strategy_.version());
  result_.decisions.push_back(d);

  DecisionInputSnapshot snapshot;
  snapshot.decision_id = d.decision_id;
  snapshot.quote = last_clean_quote_;
  snapshot.bars = last_history_;
  result_.decision_inputs.push_back(std::move(snapshot));

  const auto submitted = broker_.submit(d);
  if (!submitted.has_value()) {
    result_.rejections.push_back(engine::Rejection{d.decision_id, submitted.error().message});
  }
}

core::VoidResult SandboxRunner::start() {
  if (started_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒已启动，不能重复启动", __FILE__, __LINE__));
  }
  started_ = true;
  StrategyContext ctx = make_context();
  strategy_.on_start(ctx);
  return core::make_void_ok();
}

core::VoidResult SandboxRunner::on_quote(const market::Quote& quote) {
  if (!started_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒尚未启动", __FILE__, __LINE__));
  }
  if (finished_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒已停止", __FILE__, __LINE__));
  }
  ++result_.quotes_processed;
  now_ts_ = quote.ts;

  // 质量把关：被标记的行情照单落盘披露，但不参与盯市、成交与聚合，绝不插值补价。
  const market::Quote gated = gate_.inspect(quote, quote.ts);
  if (gated.quality != 0) {
    result_.flagged_quotes.push_back(gated);
    result_.final_cash = ledger_.cash();
    result_.final_equity = ledger_.equity();
    return core::make_void_ok();
  }

  last_clean_quote_ = gated;

  // 行情与盯市常驻；成交只在决策运行时发生。
  engine::StepResult step = broker_.on_quote(gated, running_);
  for (auto& f : step.fills) result_.fills.push_back(std::move(f));
  for (auto& s : step.samples) result_.samples.push_back(std::move(s));
  for (auto& r : step.rejections) result_.rejections.push_back(std::move(r));

  // 只有干净行情才聚合；封口 Bar 是模型唯一可见的历史来源。
  for (auto& bar : aggregator_.on_quote(gated)) {
    closed_bars_.push_back(bar);
    result_.bars.push_back(bar);
    if (running_) {
      StrategyContext ctx = make_context();
      strategy_.on_bar(ctx, bar);
    }
  }

  result_.final_cash = ledger_.cash();
  result_.final_equity = ledger_.equity();
  return core::make_void_ok();
}

void SandboxRunner::set_decision_running(bool running) noexcept {
  running_ = running;
  if (!running_) broker_.discard_pending();
}

core::VoidResult SandboxRunner::stop() {
  if (!started_ || finished_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒未在运行", __FILE__, __LINE__));
  }
  running_ = false;
  broker_.discard_pending();
  StrategyContext ctx = make_context();
  strategy_.on_stop(ctx);
  finished_ = true;
  return core::make_void_ok();
}

}  // namespace qft::strategy
