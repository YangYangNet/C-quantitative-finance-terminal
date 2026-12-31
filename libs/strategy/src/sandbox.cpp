#include "qft/strategy/sandbox.hpp"

#include <algorithm>
#include <exception>
#include <unordered_map>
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
  ctx.target_position_publish = [this](const std::string& symbol, std::int64_t target,
                                       std::string reason) {
    publish_target(symbol, target, std::move(reason));
  };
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

void SandboxRunner::publish_target(const std::string& symbol, std::int64_t target,
                                   std::string reason) {
  if (target < 0) target = 0;
  const std::int64_t held = ledger_.position_qty(symbol);
  if (target == held) return;
  if (target > held) {
    publish(engine::DecisionAction::buy, symbol, target - held, std::move(reason));
  } else if (target == 0) {
    publish(engine::DecisionAction::exit, symbol, 0, std::move(reason));
  } else {
    publish(engine::DecisionAction::sell, symbol, held - target, std::move(reason));
  }
}

void SandboxRunner::disable_model(const std::string& reason) {
  if (result_.model_disabled) return;
  result_.model_disabled = true;
  result_.disabled_reason = reason;
  result_.logs.push_back("模型回调异常，已禁用: " + reason);
}

void SandboxRunner::absorb(engine::StepResult&& step) {
  const std::size_t fill_from = result_.fills.size();
  for (auto& f : step.fills) result_.fills.push_back(std::move(f));
  for (auto& s : step.samples) result_.samples.push_back(std::move(s));
  for (auto& r : step.rejections) result_.rejections.push_back(std::move(r));
  notify_fills(fill_from, result_.fills.size());
}

void SandboxRunner::notify_fills(std::size_t from_index, std::size_t to_index) {
  if (result_.model_disabled || !running_) return;
  for (std::size_t i = from_index; i < to_index; ++i) {
    if (result_.model_disabled || !running_) return;
    try {
      StrategyContext ctx = make_context();
      strategy_.on_fill(ctx, result_.fills[i]);
    } catch (const std::exception& e) {
      disable_model(e.what());
    } catch (...) {
      disable_model("on_fill 未知异常");
    }
  }
}

void SandboxRunner::maybe_timer() {
  if (config_.timer_interval_ns <= 0 || result_.model_disabled || !running_) return;
  if (next_timer_ts_ == 0) {
    next_timer_ts_ = now_ts_ + config_.timer_interval_ns;
    return;
  }
  while (now_ts_ >= next_timer_ts_ && !result_.model_disabled) {
    try {
      StrategyContext ctx = make_context();
      strategy_.on_timer(ctx);
    } catch (const std::exception& e) {
      disable_model(e.what());
      return;
    } catch (...) {
      disable_model("on_timer 未知异常");
      return;
    }
    next_timer_ts_ += config_.timer_interval_ns;
  }
}

core::VoidResult SandboxRunner::start() {
  if (started_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒已启动，不能重复启动", __FILE__, __LINE__));
  }
  started_ = true;
  if (!config_.initial_state.empty()) {
    try {
      strategy_.load_state(config_.initial_state);
    } catch (const std::exception& e) {
      disable_model(std::string("load_state: ") + e.what());
    } catch (...) {
      disable_model("load_state 未知异常");
    }
  }
  if (!result_.model_disabled) {
    try {
      StrategyContext ctx = make_context();
      strategy_.on_start(ctx);
    } catch (const std::exception& e) {
      disable_model(e.what());
    } catch (...) {
      disable_model("on_start 未知异常");
    }
  }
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

  // 质量把关：被阻断标记的行情照单落盘披露，但不参与盯市、成交与聚合，绝不插值补价。
  // turnover_saturated 仅披露成交额饱和，不阻断价格与聚合。
  const market::Quote gated = gate_.inspect(quote, quote.ts);
  if ((gated.quality & market::kBlockingFlags) != 0) {
    result_.flagged_quotes.push_back(gated);
    result_.final_cash = ledger_.cash();
    result_.final_equity = ledger_.equity();
    return core::make_void_ok();
  }

  last_clean_quote_ = gated;

  // 行情与盯市常驻；成交只在决策运行时发生。
  absorb(broker_.on_quote(gated, running_));

  // 只有干净行情才聚合；封口 Bar 是模型唯一可见的历史来源。
  for (auto& bar : aggregator_.on_quote(gated)) {
    closed_bars_.push_back(bar);
    result_.bars.push_back(bar);
    absorb(broker_.on_bar(bar, running_));
    const bool strategy_enabled = config_.strategy_symbols.empty() ||
                                  config_.strategy_symbols.count(bar.symbol) > 0;
    if (running_ && strategy_enabled && !result_.model_disabled) {
      try {
        StrategyContext ctx = make_context();
        strategy_.on_bar(ctx, bar);
      } catch (const std::exception& e) {
        disable_model(e.what());
      } catch (...) {
        disable_model("on_bar 未知异常");
      }
    }
    maybe_timer();
  }

  result_.final_cash = ledger_.cash();
  result_.final_equity = ledger_.equity();
  return core::make_void_ok();
}

void SandboxRunner::set_decision_running(bool running) noexcept {
  running_ = running;
  if (!running_) broker_.discard_pending();
}

void SandboxRunner::warmup_history(std::vector<market::Bar> bars) {
  if (bars.empty()) return;
  std::stable_sort(bars.begin(), bars.end(),
                   [](const market::Bar& a, const market::Bar& b) { return a.ts < b.ts; });
  std::unordered_map<std::string, core::Timestamp> latest;
  for (const auto& b : closed_bars_) {
    auto it = latest.find(b.symbol);
    if (it == latest.end() || it->second < b.ts) latest[b.symbol] = b.ts;
  }
  for (auto& b : bars) {
    auto it = latest.find(b.symbol);
    if (it != latest.end() && b.ts <= it->second) continue;  // 已有更新或同周期 Bar，不重复灌入
    latest[b.symbol] = b.ts;
    closed_bars_.push_back(std::move(b));
  }
  std::stable_sort(closed_bars_.begin(), closed_bars_.end(),
                   [](const market::Bar& a, const market::Bar& b) { return a.ts < b.ts; });
  constexpr std::size_t kMaxClosedBars = 4000;
  if (closed_bars_.size() > kMaxClosedBars) {
    closed_bars_.erase(closed_bars_.begin(),
                       closed_bars_.begin() +
                           static_cast<std::ptrdiff_t>(closed_bars_.size() - kMaxClosedBars));
  }
}

core::VoidResult SandboxRunner::stop() {
  if (!started_ || finished_) {
    return core::VoidResult::fail(core::make_error(
        core::Status::engine_error, "沙盒未在运行", __FILE__, __LINE__));
  }
  running_ = false;
  broker_.discard_pending();
  if (!result_.model_disabled) {
    try {
      StrategyContext ctx = make_context();
      strategy_.on_stop(ctx);
    } catch (const std::exception& e) {
      disable_model(e.what());
    } catch (...) {
      disable_model("on_stop 未知异常");
    }
  }
  try {
    result_.final_state = strategy_.save_state();
  } catch (const std::exception& e) {
    result_.logs.push_back(std::string("save_state 失败: ") + e.what());
  }
  finished_ = true;
  return core::make_void_ok();
}

}  // namespace qft::strategy
