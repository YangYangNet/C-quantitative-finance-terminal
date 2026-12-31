#include "qft/engine/paper_broker.hpp"

#include <algorithm>
#include <utility>

namespace qft::engine {

namespace {

core::Money apply_slippage(core::Price price, std::int64_t bps, bool is_buy) noexcept {
  const double ratio = 1.0 + (is_buy ? 1.0 : -1.0) * static_cast<double>(bps) / 10000.0;
  return core::Money{price.v.mul_ratio(ratio)};
}

core::Money calc_fee(core::Price price, std::int64_t qty, const FillAssumptions& a) noexcept {
  const core::Decimal turnover(price.v.mul_integer(qty));
  const core::Decimal fee = turnover.mul_ratio(static_cast<double>(a.fee_bps) / 10000.0);
  return fee < a.min_fee.v ? a.min_fee : core::Money{fee};
}

int limit_ratio_bps(const std::string& symbol) {
  const auto starts = [&](const char* prefix) { return symbol.rfind(prefix, 0) == 0; };
  if (starts("bj")) return 3000;                        // 北交所 30%
  if (starts("sh688") || starts("sh689")) return 2000;  // 科创板 20%
  if (starts("sz300") || starts("sz301")) return 2000;  // 创业板 20%
  if (starts("sh") || starts("sz")) return 1000;        // 主板 10%
  return 0;                                             // 未知代码段不猜测
}

std::int64_t round_to_cent(std::int64_t raw) noexcept {
  constexpr std::int64_t kCent = 1'000'000;  // 0.01 元 = 1e6 raw(1e-8)
  const bool negative = raw < 0;
  const std::int64_t magnitude = negative ? -raw : raw;
  const std::int64_t rounded = ((magnitude + kCent / 2) / kCent) * kCent;
  return negative ? -rounded : rounded;
}

}  // namespace

std::int64_t beijing_day_of(core::Timestamp ts) noexcept {
  constexpr std::int64_t kDayNs = 86'400'000'000'000LL;
  const std::int64_t shifted = ts + 8LL * 3600LL * 1'000'000'000LL;
  return shifted >= 0 ? shifted / kDayNs : (shifted - kDayNs + 1) / kDayNs;
}

bool price_band_of(const std::string& symbol, core::Price prev_close, PriceBand& out) noexcept {
  if (prev_close.v.raw() <= 0) return false;
  const int bps = limit_ratio_bps(symbol);
  if (bps <= 0) return false;
  const std::int64_t upper = core::mul_div_round(prev_close.v.raw(), 10000 + bps, 10000);
  const std::int64_t lower = core::mul_div_round(prev_close.v.raw(), 10000 - bps, 10000);
  out.upper = core::Price{core::Decimal::from_raw(round_to_cent(upper))};
  out.lower = core::Price{core::Decimal::from_raw(round_to_cent(lower))};
  return out.upper.v.raw() > 0 && out.lower.v.raw() > 0;
}

VirtualLedger::VirtualLedger(core::Money initial_cash)
    : initial_cash_(initial_cash), cash_(initial_cash) {}

void VirtualLedger::mark(const std::string& symbol, core::Price last) {
  const auto it = positions_.find(symbol);
  if (it != positions_.end()) it->second.last = last;
}

core::Result<core::Money> VirtualLedger::apply(const VirtualFill& fill) {
  if (fill.qty <= 0) {
    return core::Result<core::Money>::fail(core::make_error(
        core::Status::invalid_argument, "成交数量必须为正", __FILE__, __LINE__));
  }
  if (fill.price.v.raw() <= 0) {
    return core::Result<core::Money>::fail(core::make_error(
        core::Status::invalid_argument, "成交价格必须为正", __FILE__, __LINE__));
  }

  if (fill.action == DecisionAction::buy) {
    const core::Money cost = fill.price * core::Qty{fill.qty} + fill.fee;
    if (cash_ < cost) {
      return core::Result<core::Money>::fail(core::make_error(
          core::Status::engine_error, "现金不足", __FILE__, __LINE__));
    }
    cash_ = cash_ - cost;
    Position& pos = positions_[fill.symbol];
    pos.symbol = fill.symbol;
    pos.qty += fill.qty;
    pos.cost_basis = pos.cost_basis + cost;
    if (t_plus_one_) {
      BoughtToday& b = bought_[fill.symbol];
      const std::int64_t day = beijing_day_of(fill.ts);
      if (b.day != day) {
        b.day = day;
        b.qty = 0;
      }
      b.qty += fill.qty;
    }
    return core::Result<core::Money>::ok(core::Money{});
  }

  if (fill.action == DecisionAction::sell || fill.action == DecisionAction::exit) {
    const auto it = positions_.find(fill.symbol);
    if (it == positions_.end() || it->second.qty < fill.qty) {
      return core::Result<core::Money>::fail(core::make_error(
          core::Status::engine_error, "持仓不足", __FILE__, __LINE__));
    }
    if (t_plus_one_) {
      const auto bit = bought_.find(fill.symbol);
      if (bit != bought_.end() && bit->second.day == beijing_day_of(fill.ts)) {
        const std::int64_t locked = std::min(bit->second.qty, it->second.qty);
        if (fill.qty > it->second.qty - locked) {
          return core::Result<core::Money>::fail(core::make_error(
              core::Status::engine_error, "t_plus_one: 当日买入不可卖出", __FILE__, __LINE__));
        }
      }
    }
    Position& pos = it->second;
    const core::Money proceeds = fill.price * core::Qty{fill.qty} - fill.fee;
    const core::Money cost_removed =
        (fill.qty == pos.qty)
            ? pos.cost_basis
            : core::Money{core::Decimal::from_raw(
                  core::mul_div_round(pos.cost_basis.v.raw(), fill.qty, pos.qty))};
    const core::Money pnl = proceeds - cost_removed;

    cash_ = cash_ + proceeds;
    realized_ = realized_ + pnl;
    pos.qty -= fill.qty;
    pos.cost_basis = pos.cost_basis - cost_removed;
    if (pos.qty == 0) positions_.erase(it);
    return core::Result<core::Money>::ok(pnl);
  }

  return core::Result<core::Money>::fail(core::make_error(
      core::Status::invalid_argument, "HOLD 不应进入成交结算", __FILE__, __LINE__));
}

core::Money VirtualLedger::unrealized() const noexcept {
  core::Money total{};
  for (const auto& [symbol, pos] : positions_) {
    (void)symbol;
    total = total + (pos.last * core::Qty{pos.qty} - pos.cost_basis);
  }
  return total;
}

core::Money VirtualLedger::equity() const noexcept {
  core::Money total = cash_;
  for (const auto& [symbol, pos] : positions_) {
    (void)symbol;
    total = total + pos.last * core::Qty{pos.qty};
  }
  return total;
}

std::int64_t VirtualLedger::position_qty(const std::string& symbol) const noexcept {
  const auto it = positions_.find(symbol);
  return it == positions_.end() ? 0 : it->second.qty;
}

std::int64_t VirtualLedger::sellable_qty(const std::string& symbol,
                                         core::Timestamp ts) const noexcept {
  const auto it = positions_.find(symbol);
  if (it == positions_.end()) return 0;
  if (!t_plus_one_) return it->second.qty;
  const auto bit = bought_.find(symbol);
  if (bit == bought_.end() || bit->second.day != beijing_day_of(ts)) return it->second.qty;
  const std::int64_t locked = std::min(bit->second.qty, it->second.qty);
  return it->second.qty - locked;
}

PaperBroker::PaperBroker(VirtualLedger& ledger, FillAssumptions assumptions)
    : ledger_(ledger), assumptions_(assumptions) {
  ledger_.set_t_plus_one(assumptions_.rules.t_plus_one);
}

core::VoidResult PaperBroker::submit(const Decision& decision) {
  if (decision.action == DecisionAction::hold) {
    return core::make_void_ok();
  }
  if (decision.symbol.empty()) {
    return core::VoidResult::fail(core::make_error(
        core::Status::invalid_argument, "决策缺少标的", __FILE__, __LINE__));
  }
  if (decision.action != DecisionAction::exit && decision.qty <= 0) {
    return core::VoidResult::fail(core::make_error(
        core::Status::invalid_argument, "买卖决策数量必须为正", __FILE__, __LINE__));
  }
  pending_.push_back(decision);
  return core::make_void_ok();
}

bool PaperBroker::precheck(const Decision& d, std::int64_t qty, core::Price base_price,
                           core::Timestamp ts, StepResult& out) {
  const bool is_buy = d.action == DecisionAction::buy;
  if (d.action == DecisionAction::exit && ledger_.position_qty(d.symbol) <= 0) {
    out.rejections.push_back(Rejection{d.decision_id, "exit_without_position"});
    return false;
  }
  if (d.action == DecisionAction::sell && ledger_.position_qty(d.symbol) < qty) {
    out.rejections.push_back(Rejection{d.decision_id, "insufficient_position"});
    return false;
  }
  if (!is_buy && assumptions_.rules.t_plus_one &&
      qty > ledger_.sellable_qty(d.symbol, ts)) {
    out.rejections.push_back(Rejection{d.decision_id, "t_plus_one"});
    return false;
  }
  if (is_buy && assumptions_.rules.enforce_lot_size && assumptions_.rules.lot_size > 0 &&
      qty % assumptions_.rules.lot_size != 0) {
    out.rejections.push_back(Rejection{d.decision_id, "lot_size"});
    return false;
  }
  if (assumptions_.rules.price_limit) {
    const auto it = prev_close_.find(d.symbol);
    PriceBand band{};
    if (it != prev_close_.end() && price_band_of(d.symbol, it->second, band)) {
      if (is_buy && base_price.v >= band.upper.v) {
        out.rejections.push_back(Rejection{d.decision_id, "limit_up"});
        return false;
      }
      if (!is_buy && base_price.v <= band.lower.v) {
        out.rejections.push_back(Rejection{d.decision_id, "limit_down"});
        return false;
      }
    }
  }
  return true;
}

bool PaperBroker::settle(const Decision& d, core::Price base_price, core::Timestamp ts,
                         StepResult& out) {
  std::int64_t qty = d.qty;
  if (d.action == DecisionAction::exit) qty = ledger_.position_qty(d.symbol);
  if (!precheck(d, qty, base_price, ts, out)) return false;

  const bool is_buy = d.action == DecisionAction::buy;
  const core::Money px = apply_slippage(base_price, assumptions_.slippage_bps, is_buy);
  const core::Price fill_price{px.v};
  if (fill_price.v.raw() <= 0) {
    out.rejections.push_back(Rejection{d.decision_id, "invalid_fill_price"});
    return false;
  }
  const core::Money fee = calc_fee(fill_price, qty, assumptions_);
  if (is_buy) {
    const core::Money cost = fill_price * core::Qty{qty} + fee;
    if (!ledger_.can_buy(cost)) {
      out.rejections.push_back(Rejection{d.decision_id, "insufficient_cash"});
      return false;
    }
  }

  VirtualFill fill;
  fill.decision_id = d.decision_id;
  fill.decision_ts = d.ts;
  fill.ts = ts;
  fill.symbol = d.symbol;
  fill.action = d.action;
  fill.qty = qty;
  fill.price = fill_price;
  fill.fee = fee;

  auto applied = ledger_.apply(fill);
  if (!applied.has_value()) {
    out.rejections.push_back(Rejection{d.decision_id, applied.error().message});
    return false;
  }
  fill.realized_pnl = *applied;
  // 新开仓位补一次盯市，保证持仓成本与最新真实价一致。
  if (base_price.v.raw() > 0) ledger_.mark(d.symbol, base_price);
  out.fills.push_back(fill);

  if (d.action == DecisionAction::sell || d.action == DecisionAction::exit) {
    TrainingSample sample;
    sample.sample_id = "S-" + std::to_string(++sample_seq_);
    sample.decision_id = d.decision_id;
    sample.ts = ts;
    sample.symbol = d.symbol;
    sample.fill_price = fill_price;
    sample.qty = qty;
    sample.reason = d.reason;
    sample.assumptions = assumptions_;
    sample.realized_pnl = fill.realized_pnl;
    out.samples.push_back(std::move(sample));
  }
  return true;
}

namespace {

// 成交量占比上限：返回允许的最大股数；0 表示不限制。
std::int64_t volume_cap(std::int64_t volume_lots, const FillAssumptions& a) noexcept {
  if (a.max_volume_ratio_bps <= 0) return 0;
  if (volume_lots <= 0) return -1;
  // 1 手 = 100 股；cap = volume_lots * 100 * ratio_bps / 10000。
  const std::int64_t shares = volume_lots * 100;
  return static_cast<std::int64_t>((shares * a.max_volume_ratio_bps) / 10000);
}

}  // namespace

StepResult PaperBroker::on_quote(const market::Quote& quote, bool decision_running) {
  StepResult out;

  // 真实行情与盯市始终生效，与决策是否运行无关。
  if (quote.last.v.raw() > 0) ledger_.mark(quote.symbol, quote.last);
  if (quote.prev_close.v.raw() > 0) prev_close_[quote.symbol] = quote.prev_close;

  if (!decision_running) {
    // 停止决策：不结算、不产生新成交与样本，未成交挂起决策作废（恢复不补算）。
    pending_.clear();
    return out;
  }

  for (auto it = pending_.begin(); it != pending_.end(); ++it) {
    if (it->symbol != quote.symbol) continue;
    // 成交时刻必须严格晚于决策时刻。
    if (quote.ts <= it->ts) continue;
    if (assumptions_.pricing == FillPricing::next_bar_open) continue;

    core::Price base_price = quote.last;
    if (assumptions_.pricing == FillPricing::limit) {
      if (it->limit_price.v.raw() <= 0) continue;
      if (it->action == DecisionAction::buy) {
        if (quote.last.v > it->limit_price.v) continue;
        if (it->limit_price.v < base_price.v) base_price = it->limit_price;
      } else {
        if (quote.last.v < it->limit_price.v) continue;
        if (it->limit_price.v > base_price.v) base_price = it->limit_price;
      }
    }

    const Decision d = *it;
    pending_.erase(it);

    // 成交量占比上限：超限时按上限部分成交；可用量不足则拒绝。
    if (assumptions_.max_volume_ratio_bps > 0) {
      std::int64_t cap = volume_cap(quote.volume_lots, assumptions_);
      if (cap > 0 && assumptions_.rules.enforce_lot_size && assumptions_.rules.lot_size > 0 &&
          d.action == DecisionAction::buy) {
        cap = (cap / assumptions_.rules.lot_size) * assumptions_.rules.lot_size;
      }
      if (cap <= 0) {
        out.rejections.push_back(Rejection{d.decision_id, "volume_cap_exceeded"});
        break;
      }
      const std::int64_t want = d.action == DecisionAction::exit
                                    ? ledger_.position_qty(d.symbol)
                                    : d.qty;
      if (want > cap) {
        Decision capped = d;
        if (capped.action == DecisionAction::exit) {
          capped.action = DecisionAction::sell;
          capped.qty = cap;
        } else {
          capped.qty = cap;
        }
        settle(capped, base_price, quote.ts, out);
        break;
      }
    }

    settle(d, base_price, quote.ts, out);
    break;
  }
  return out;
}

StepResult PaperBroker::on_bar(const market::Bar& bar, bool decision_running) {
  StepResult out;
  if (!decision_running || assumptions_.pricing != FillPricing::next_bar_open) return out;
  if (bar.open.v.raw() <= 0) return out;

  for (auto it = pending_.begin(); it != pending_.end(); ++it) {
    if (it->symbol != bar.symbol) continue;
    if (bar.ts <= it->ts) continue;
    const Decision d = *it;
    pending_.erase(it);
    settle(d, bar.open, bar.ts, out);
    break;
  }
  return out;
}

}  // namespace qft::engine
