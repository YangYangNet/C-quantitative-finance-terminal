#include <qft/ctp_stub/control.hpp>
#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <variant>
#include <vector>

namespace tc = qft::trade_ctp;
namespace sdk = qft::trade_ctp_sdk;
using qft::domain::ClientOrderId;
using qft::domain::Decimal;
using qft::domain::FillEvent;
using qft::domain::Offset;
using qft::domain::Order;
using qft::domain::OrderEventData;
using qft::domain::Price;
using qft::domain::Qty;
using qft::domain::Side;

namespace {

constexpr std::int64_t kScale = Decimal::kScale;

sdk::TraderConfig config() {
  sdk::TraderConfig cfg;
  cfg.front_address = "tcp://stub:1";
  cfg.flow_path = "data/stub-flow";
  cfg.broker_id = "9999";
  cfg.investor_id = "stub-user";
  cfg.password = "stub-pass";
  cfg.app_id = "stub_app";
  cfg.auth_code = "stub_auth_code";
  cfg.reconnect_base_ms = 20;
  cfg.reconnect_max_ms = 100;
  return cfg;
}

struct Recorder {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<OrderEventData> reports;
  std::vector<sdk::SessionStatus> statuses;

  void report(const sdk::Report& item) {
    std::lock_guard<std::mutex> lock(mu);
    reports.push_back(item.second);
    cv.notify_all();
  }

  void status(const sdk::SessionStatus& item) {
    std::lock_guard<std::mutex> lock(mu);
    statuses.push_back(item);
    cv.notify_all();
  }

  template <typename Pred>
  bool wait(Pred pred, int timeout_ms = 3000) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return pred(); });
  }

  bool has_report(OrderEventData needle) {
    std::lock_guard<std::mutex> lock(mu);
    for (const auto& item : reports) {
      if (item.index() == needle.index()) return true;
    }
    return false;
  }
};

std::string input_for(tc::OrderBinding& binding, sdk::TraderSdkAdapter& adapter,
                      const std::string& ref) {
  Order order = qft::domain::make_order(1, ClientOrderId{"stub-order"}, 1, Side::Buy,
                                        Offset::Open, qft::domain::OrderType::Limit, Qty{1},
                                        Price{Decimal::from_raw(3490 * kScale)}, {});
  auto input = tc::ReportTranslator::to_input_order(order, ref, "rb2610", "9999", "stub-user");
  EXPECT_TRUE(input.has_value());
  EXPECT_TRUE(binding.bind(ref, 1, ClientOrderId{"stub-order"}));
  EXPECT_GE(adapter.submit(*input), 0);
  return ref;
}

}  // namespace

TEST(TradeCtpSdkSession, AuthenticateLoginThenSettleBeforeReady) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); },
                                [&](const sdk::SessionStatus& s) { rec.status(s); }};
  EXPECT_TRUE(adapter.start(3000));
  EXPECT_EQ(adapter.state(), sdk::SessionState::Ready);
  EXPECT_TRUE(adapter.logged_in());
  EXPECT_EQ(adapter.trading_day(), "20261207");
  EXPECT_EQ(adapter.max_order_ref(), 1000001U);

  std::lock_guard<std::mutex> lock(rec.mu);
  std::vector<std::string> states;
  for (const auto& s : rec.statuses) states.emplace_back(sdk::session_state_name(s.state));
  const auto find = [&](std::string_view name) {
    return std::find(states.begin(), states.end(), name) - states.begin();
  };
  ASSERT_NE(find("Authenticating"), static_cast<std::ptrdiff_t>(states.size()));
  EXPECT_LT(find("Authenticating"), find("LoggingIn"));
  EXPECT_LT(find("LoggingIn"), find("Confirming"));
  EXPECT_LT(find("Confirming"), find("Ready"));
}

TEST(TradeCtpSdkSession, FillUsesTradePriceNotLimitPrice) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_auto_fill(true);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref);

  ASSERT_TRUE(rec.wait([&] {
    return std::any_of(rec.reports.begin(), rec.reports.end(), [](const OrderEventData& e) {
      return std::holds_alternative<FillEvent>(e);
    });
  }));
  std::lock_guard<std::mutex> lock(rec.mu);
  for (const auto& event : rec.reports) {
    if (const auto* fill = std::get_if<FillEvent>(&event)) {
      EXPECT_EQ(fill->cumulative_qty.v, 1);
      EXPECT_EQ(fill->price.v.raw(), 3500 * kScale) << "真实成交价 3500，限价是 3490";
      return;
    }
  }
  FAIL() << "未收到 FillEvent";
}

TEST(TradeCtpSdkSession, CancelAndQueryReconciliation) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref);
  ASSERT_TRUE(rec.wait([&] { return !rec.reports.empty(); }));

  const auto* entry = binding.find_by_ref(ref);
  ASSERT_NE(entry, nullptr);
  sdk::CancelRequest cancel;
  cancel.order_ref = ref;
  cancel.order_sys_id = entry->order_sys_id;
  cancel.exchange_id = "SHFE";
  cancel.instrument = "rb2610";
  cancel.front_id = entry->front_id;
  cancel.session_id = entry->session_id;
  EXPECT_GE(adapter.cancel(cancel), 0);
  ASSERT_TRUE(rec.wait([&] {
    return std::any_of(rec.reports.begin(), rec.reports.end(), [](const OrderEventData& e) {
      return std::holds_alternative<qft::domain::CanceledEvent>(e);
    });
  }));

  EXPECT_GE(adapter.query_orders(), 0);
  EXPECT_GE(adapter.query_trades(), 0);
  EXPECT_TRUE(adapter.wait_queries_done(3000));
  std::lock_guard<std::mutex> lock(rec.mu);
  EXPECT_TRUE(std::any_of(rec.reports.begin(), rec.reports.end(), [](const OrderEventData& e) {
    return std::holds_alternative<qft::domain::QueryEvent>(e);
  })) << "启动查单必须回吐 QueryEvent 供 OMS 对账";
}

TEST(TradeCtpSdkSession, DisconnectClearsReadyAndRelogin) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_disconnect_after_ready_ms(60);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding,
                                [&](const sdk::Report&) {},
                                [&](const sdk::SessionStatus& s) { rec.status(s); }};
  ASSERT_TRUE(adapter.start(3000));
  ASSERT_TRUE(rec.wait([&] {
    return std::any_of(rec.statuses.begin(), rec.statuses.end(), [](const sdk::SessionStatus& s) {
      return s.state == sdk::SessionState::Disconnected;
    });
  }));
  EXPECT_FALSE(adapter.logged_in()) << "断线后不能仍报 ready";
  EXPECT_TRUE(adapter.wait_until_ready(3000));
  EXPECT_GE(adapter.reconnect_attempts(), 1U);
  qft::ctp_stub::reset();
}
