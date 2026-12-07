#include <qft/simtrade/scenario.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <random>

namespace qft::simtrade {

std::string_view scenario_kind_name(ScenarioKind kind) noexcept {
  switch (kind) {
    case ScenarioKind::FullFill: return "FullFill";
    case ScenarioKind::Reject: return "Reject";
    case ScenarioKind::RejectWithLateFill: return "RejectWithLateFill";
    case ScenarioKind::CancelOnly: return "CancelOnly";
    case ScenarioKind::PartialThenCancel: return "PartialThenCancel";
    case ScenarioKind::PartialThenFull: return "PartialThenFull";
    case ScenarioKind::Expire: return "Expire";
  }
  return "Unknown";
}

namespace {

constexpr std::int64_t kTickRaw = 1'000'000;  // 0.01 元
constexpr std::int64_t kBasePriceRaw = 350'000'000'000LL;  // 3500.00

// 前 8 笔是固定的边界样本，保证每次跑都覆盖 A 要求的全部剧本分支。
constexpr std::array<ScenarioKind, 8> kHeadKinds{
    ScenarioKind::FullFill, ScenarioKind::Reject, ScenarioKind::CancelOnly,
    ScenarioKind::PartialThenCancel, ScenarioKind::PartialThenFull, ScenarioKind::Expire,
    ScenarioKind::FullFill, ScenarioKind::RejectWithLateFill};

constexpr std::array<ScenarioKind, 12> kRandomKinds{
    ScenarioKind::FullFill,          ScenarioKind::FullFill,
    ScenarioKind::FullFill,          ScenarioKind::FullFill,
    ScenarioKind::FullFill,          ScenarioKind::FullFill,
    ScenarioKind::Reject,            ScenarioKind::CancelOnly,
    ScenarioKind::PartialThenCancel, ScenarioKind::PartialThenFull,
    ScenarioKind::Expire,            ScenarioKind::RejectWithLateFill};

bool needs_partial(ScenarioKind kind) noexcept {
  return kind == ScenarioKind::PartialThenCancel || kind == ScenarioKind::PartialThenFull;
}

bool is_reject(ScenarioKind kind) noexcept {
  return kind == ScenarioKind::Reject || kind == ScenarioKind::RejectWithLateFill;
}

}  // namespace

Scenario make_scenario(const ScenarioConfig& cfg) {
  Scenario scenario;
  scenario.seed = cfg.seed;
  std::mt19937 rng(cfg.seed);
  const std::size_t tick_count = std::max<std::size_t>(1, cfg.tick_count);

  scenario.ticks.reserve(tick_count);
  std::int64_t price_raw = kBasePriceRaw;
  std::uniform_int_distribution<int> walk(-6, 6);
  for (std::size_t i = 0; i < tick_count; ++i) {
    price_raw += static_cast<std::int64_t>(walk(rng)) * kTickRaw;
    if (price_raw < 100 * kTickRaw) price_raw = 100 * kTickRaw;
    scenario.ticks.push_back(
        Tick{Timestamp{} + std::chrono::seconds{1'700'000'000LL +
                                                static_cast<std::int64_t>(i) * 60},
             Price{Decimal::from_raw(price_raw)}});
  }

  scenario.requests.reserve(cfg.order_count);
  std::uniform_int_distribution<int> side_pick(0, 1);
  std::uniform_int_distribution<int> qty_pick(1, 12);
  std::uniform_int_distribution<int> partial_qty_pick(8, 19);
  std::uniform_int_distribution<std::size_t> kind_pick(0, kRandomKinds.size() - 1);

  for (std::size_t i = 0; i < cfg.order_count; ++i) {
    const ScenarioKind kind = i < kHeadKinds.size()
                                  ? kHeadKinds[i]
                                  : kRandomKinds[kind_pick(rng)];
    // 前 8 笔边界样本放在 tick 0..7；后面按区间铺开。
    // 必须保证 requests 的 submit_tick 非降序：提交循环按该顺序推进，
    // 一旦前面出现更大的值，后面所有订单都会被卡到那一 tick 才下单。
    const std::size_t submit_tick =
        i < kHeadKinds.size()
            ? std::min(i, tick_count - 1)
            : std::min(kHeadKinds.size() +
                           (i - kHeadKinds.size()) *
                               (tick_count > 24 ? tick_count - 24 - kHeadKinds.size() : 1) /
                               (cfg.order_count - kHeadKinds.size()),
                       tick_count > 1 ? tick_count - 2 : 0);
    const Tick& at = scenario.ticks[std::min(submit_tick, scenario.ticks.size() - 1)];
    const bool buy = side_pick(rng) == 0;
    const bool use_market = !needs_partial(kind) && !is_reject(kind) &&
                            kind != ScenarioKind::CancelOnly && kind != ScenarioKind::Expire &&
                            i % 5 == 0;
    const bool crosses = kind != ScenarioKind::CancelOnly && kind != ScenarioKind::Expire;
    // 随机游走 160 步 × 最多 6 tick 的理论漂移上限是 960 tick；
    // 用 2000 tick（20 元）保证"穿越/不穿越"分类不受 seed 漂移影响。
    const std::int64_t offset = crosses ? 2000 : -2000;  // 以 tick 为单位

    OrderRequest req;
    req.kind = kind;
    req.side = buy ? Side::Buy : Side::Sell;
    req.offset = Offset::Open;
    req.type = use_market ? OrderType::Market : OrderType::Limit;
    req.qty = Qty{needs_partial(kind) ? partial_qty_pick(rng) : qty_pick(rng)};
    const std::int64_t signed_offset = buy ? offset : -offset;
    req.limit = Price{Decimal::from_raw(at.last.v.raw() +
                                        signed_offset * kTickRaw)};
    req.submit_tick = submit_tick;
    req.client_tag = "sc-" + std::to_string(i);
    req.reject_reason = is_reject(kind) ? "模拟风控拒绝" : std::string{};
    scenario.requests.push_back(std::move(req));
  }
  return scenario;
}

std::uint64_t scenario_fingerprint(const Scenario& scenario) {
  std::string text = std::to_string(scenario.seed);
  for (const auto& tick : scenario.ticks) {
    text += "|t" + std::to_string(tick.ts.time_since_epoch().count()) + ":" +
            std::to_string(tick.last.v.raw());
  }
  for (const auto& req : scenario.requests) {
    text += "|r" + std::to_string(static_cast<int>(req.kind)) +
            std::to_string(static_cast<int>(req.side)) +
            std::to_string(static_cast<int>(req.offset)) +
            std::to_string(static_cast<int>(req.type)) + ":" + std::to_string(req.qty.v) + ":" +
            std::to_string(req.limit.v.raw()) + ":" + std::to_string(req.submit_tick) + ":" +
            req.client_tag + ":" + req.reject_reason;
  }
  std::uint64_t hash = 1469598103934665603ULL;
  for (const char c : text) {
    hash ^= static_cast<std::uint8_t>(c);
    hash *= 1099511628211ULL;
  }
  return hash;
}

}  // namespace qft::simtrade
