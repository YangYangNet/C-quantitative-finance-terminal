#include <qft/domain/risk_gate.hpp>

#include <qft/core/money.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace rg = qft::domain::risk_gate;
using qft::domain::ClientOrderId;
using qft::domain::InstrumentId;
using qft::domain::Offset;
using qft::domain::OrderType;
using qft::domain::Qty;
using qft::domain::Side;
using qft::core::Decimal;
using qft::core::money_from_raw;
using qft::core::price_from_raw;

namespace {

constexpr std::int64_t kScale = Decimal::kScale;

rg::AccountSnapshot healthy_account() {
  rg::AccountSnapshot a;
  a.equity = money_from_raw(10000 * kScale);
  a.available = money_from_raw(10000 * kScale);
  a.margin_used = money_from_raw(1000 * kScale);
  a.last_price = price_from_raw(100 * kScale);
  a.live_trading_enabled = true;
  a.trading_session_open = true;
  return a;
}

rg::RiskRequest normal_request() {
  rg::RiskRequest r;
  r.client_id = ClientOrderId{"ma-20261207-0001"};
  r.instrument = InstrumentId{1};
  r.side = Side::Buy;
  r.offset = Offset::Open;
  r.type = OrderType::Limit;
  r.qty = Qty{1};
  r.price = price_from_raw(100 * kScale);
  return r;
}

void expect_rule(const rg::RiskDecision& decision, rg::RiskRule expected) {
  const rg::Reject* reject = rg::rejected(decision);
  ASSERT_NE(reject, nullptr) << "期望拒单 rule=" << rg::risk_rule_name(expected);
  EXPECT_EQ(reject->rule, expected);
  EXPECT_FALSE(reject->reason.empty()) << "拒单必须带可审计原因";
}

}  // namespace

TEST(RiskGate, HealthyRequestIsAllowed) {
  const auto decision = rg::check(normal_request(), healthy_account());
  EXPECT_TRUE(rg::is_allowed(decision));
  EXPECT_EQ(rg::rejected(decision), nullptr);
}

TEST(RiskGate, LiveTradingDisabled) {
  auto account = healthy_account();
  account.live_trading_enabled = false;
  auto request = normal_request();
  request.live = true;
  expect_rule(rg::check(request, account), rg::RiskRule::LiveTradingDisabled);
}

TEST(RiskGate, SimOrderAllowedWhenLiveDisabled) {
  auto account = healthy_account();
  account.live_trading_enabled = false;
  auto request = normal_request();  // live=false
  EXPECT_TRUE(rg::is_allowed(rg::check(request, account)));
}

TEST(RiskGate, NotionalTooLarge) {
  auto request = normal_request();
  request.qty = Qty{30};  // 3000 元 > 权益 10000 × 20%
  expect_rule(rg::check(request, healthy_account()), rg::RiskRule::NotionalTooLarge);
}

TEST(RiskGate, PriceDeviationTooLarge) {
  auto request = normal_request();
  request.price = price_from_raw(106 * kScale);  // 偏离 6%
  expect_rule(rg::check(request, healthy_account()), rg::RiskRule::PriceDeviationTooLarge);
}

TEST(RiskGate, PriceDeviationAtLimitAllowed) {
  auto request = normal_request();
  request.price = price_from_raw(105 * kScale);  // 恰好 5%，边界内
  EXPECT_TRUE(rg::is_allowed(rg::check(request, healthy_account())));
}

TEST(RiskGate, MaxQtyExceeded) {
  auto request = normal_request();
  request.qty = Qty{501};
  expect_rule(rg::check(request, healthy_account()), rg::RiskRule::MaxQtyExceeded);
}

TEST(RiskGate, ZeroQtyRejected) {
  auto request = normal_request();
  request.qty = Qty{0};
  expect_rule(rg::check(request, healthy_account()), rg::RiskRule::MaxQtyExceeded);
}

TEST(RiskGate, OrderRateExceeded) {
  auto account = healthy_account();
  account.orders_in_window = 10;
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::OrderRateExceeded);
}

TEST(RiskGate, DuplicateClientOrderId) {
  auto account = healthy_account();
  account.active_client_ids.push_back(normal_request().client_id);
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::DuplicateClientOrderId);
}

TEST(RiskGate, OutsideTradingSession) {
  auto account = healthy_account();
  account.trading_session_open = false;
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::OutsideTradingSession);
}

TEST(RiskGate, InsufficientAvailable) {
  auto account = healthy_account();
  account.available = money_from_raw(50 * kScale);  // 名义金额 100 元
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::InsufficientAvailable);
}

TEST(RiskGate, PositionLimitExceeded) {
  auto account = healthy_account();
  account.positions[InstrumentId{1}] = Qty{100};  // 买 1 手后 101 > 100
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::PositionLimitExceeded);
}

TEST(RiskGate, SellReducesPosition) {
  auto account = healthy_account();
  account.positions[InstrumentId{1}] = Qty{100};
  auto request = normal_request();
  request.side = Side::Sell;
  EXPECT_TRUE(rg::is_allowed(rg::check(request, account)));
}

TEST(RiskGate, LeverageTooHigh) {
  auto account = healthy_account();
  account.margin_used = money_from_raw(9000 * kScale);  // 90% > 80%
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::LeverageTooHigh);
}

TEST(RiskGate, NoValidPriceForMarketOrder) {
  auto account = healthy_account();
  account.last_price = price_from_raw(0);
  auto request = normal_request();
  request.type = OrderType::Market;
  expect_rule(rg::check(request, account), rg::RiskRule::NoValidPrice);
}

TEST(RiskGate, MarketOrderUsesLastPrice) {
  auto account = healthy_account();
  auto request = normal_request();
  request.type = OrderType::Market;
  request.price = price_from_raw(0);
  EXPECT_TRUE(rg::is_allowed(rg::check(request, account)));
}

TEST(RiskGate, SelfTradeRisk) {
  auto account = healthy_account();
  account.opposite_best_ask = price_from_raw(100 * kScale);  // 买价 >= 卖一
  expect_rule(rg::check(normal_request(), account), rg::RiskRule::SelfTradeRisk);
}

TEST(RiskGate, DecisionIsDeterministicAndSnapshotUnchanged) {
  const auto request = normal_request();
  const auto account = healthy_account();
  const auto limits = rg::RiskLimits{};
  const auto first = rg::check(request, account, limits);
  const auto second = rg::check(request, account, limits);
  EXPECT_EQ(rg::is_allowed(first), rg::is_allowed(second));
  EXPECT_EQ(account.available.v.raw(), money_from_raw(10000 * kScale).v.raw());
  EXPECT_EQ(request.qty.v, 1);
}

TEST(RiskGate, FixedShortCircuitOrder) {
  auto account = healthy_account();
  account.trading_session_open = false;
  auto request = normal_request();
  request.qty = Qty{999};  // 也违反单量，但交易时段先命中
  expect_rule(rg::check(request, account), rg::RiskRule::OutsideTradingSession);
}

TEST(RiskGate, EveryRuleHasStableName) {
  constexpr rg::RiskRule rules[] = {
      rg::RiskRule::None,                 rg::RiskRule::LiveTradingDisabled,
      rg::RiskRule::NotionalTooLarge,     rg::RiskRule::PositionLimitExceeded,
      rg::RiskRule::LeverageTooHigh,      rg::RiskRule::PriceDeviationTooLarge,
      rg::RiskRule::MaxQtyExceeded,       rg::RiskRule::OrderRateExceeded,
      rg::RiskRule::DuplicateClientOrderId, rg::RiskRule::OutsideTradingSession,
      rg::RiskRule::InsufficientAvailable, rg::RiskRule::NoValidPrice,
      rg::RiskRule::SelfTradeRisk,        rg::RiskRule::InvalidQtyMultiplier,
  };
  for (rg::RiskRule rule : rules) {
    EXPECT_FALSE(rg::risk_rule_name(rule).empty());
  }
  EXPECT_EQ(rg::risk_rule_name(rg::RiskRule::None), std::string_view{"none"});
}

TEST(RiskGate, NotionalIncludesContractMultiplier) {
  // rb 合约乘数 10：价 3500 × 10 手 × 10 = 350000。权益 200000 时
  // 20% 阈值是 40000：漏乘（35000）会放行，带乘数（350000）必须拒。
  auto account = healthy_account();
  account.equity = money_from_raw(200000 * kScale);
  account.available = money_from_raw(200000 * kScale);
  account.last_price = price_from_raw(3500 * kScale);

  auto request = normal_request();
  request.price = price_from_raw(3500 * kScale);
  request.qty = Qty{10};
  EXPECT_TRUE(rg::is_allowed(rg::check(request, account)))
      << "乘数为 1 时 35000 < 40000，应放行";

  request.qty_multiplier = 10;
  const auto decision = rg::check(request, account);
  expect_rule(decision, rg::RiskRule::NotionalTooLarge);
  EXPECT_NE(rg::rejected(decision)->reason.find("350000"), std::string::npos)
      << "拒单原因必须写出带乘数后的名义金额，便于事后审计";
}

TEST(RiskGate, InvalidContractMultiplierIsRejected) {
  auto request = normal_request();
  request.qty_multiplier = 0;
  expect_rule(rg::check(request, healthy_account()), rg::RiskRule::InvalidQtyMultiplier);
}
