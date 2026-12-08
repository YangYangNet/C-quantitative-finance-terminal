#include <ThostFtdcTraderApi.h>

#include <qft/ctp_stub/control.hpp>
#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/domain/risk_gate.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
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

// 严格桩自检：直接用桩 API + 假 SPI 走一遍协议链，验证桩会拒绝
// 乱序请求与错误的撤单 ActionFlag——否则常量抄反仍会被桩"绿灯"掩盖。
class StrictSpi final : public CThostFtdcTraderSpi {
 public:
  explicit StrictSpi(CThostFtdcTraderApi& api) : api_(api) {}

  void OnFrontConnected() override { api_.ReqAuthenticate(&auth_, 1); }
  void OnRspAuthenticate(CThostFtdcRspAuthenticateField*, CThostFtdcRspInfoField* info, int,
                         bool) override {
    if (info != nullptr && info->ErrorID != 0) return;
    api_.ReqUserLogin(&login_, 2);
  }
  void OnRspUserLogin(CThostFtdcRspUserLoginField*, CThostFtdcRspInfoField* info, int,
                      bool) override {
    const int error = info == nullptr ? -1 : info->ErrorID;
    {
      std::lock_guard<std::mutex> lock(mu_);
      login_error_ = error;
      login_seen_ = true;
    }
    cv_.notify_all();
    if (error == 0) api_.ReqSettlementInfoConfirm(&settle_, 3);
  }
  void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*,
                                  CThostFtdcRspInfoField* info, int, bool) override {
    if (info != nullptr && info->ErrorID != 0) return;
    {
      std::lock_guard<std::mutex> lock(mu_);
      ready_ = true;
    }
    cv_.notify_all();
  }
  void OnRspOrderAction(CThostFtdcInputOrderActionField*, CThostFtdcRspInfoField* info, int,
                        bool) override {
    {
      std::lock_guard<std::mutex> lock(mu_);
      action_error_ = info == nullptr ? -1 : info->ErrorID;
      action_seen_ = true;
    }
    cv_.notify_all();
  }
  void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField* field, CThostFtdcRspInfoField*,
                                int, bool) override {
    if (field == nullptr) return;  // 末包不带合约，不能覆盖首包记录
    {
      std::lock_guard<std::mutex> lock(mu_);
      position_instrument_ = field->InstrumentID;
      position_seen_ = true;
    }
    cv_.notify_all();
  }

  bool wait_ready(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return ready_; });
  }
  bool wait_login(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return login_seen_; });
  }
  bool wait_action(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return action_seen_; });
  }
  bool wait_positions(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                        [&] { return position_seen_; });
  }
  std::string position_instrument() const {
    std::lock_guard<std::mutex> lock(mu_);
    return position_instrument_;
  }
  int login_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return login_error_;
  }
  int action_error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return action_error_;
  }

 private:
  CThostFtdcTraderApi& api_;
  CThostFtdcReqAuthenticateField auth_{};
  CThostFtdcReqUserLoginField login_{};
  CThostFtdcSettlementInfoConfirmField settle_{};
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool ready_{false};
  bool login_seen_{false};
  bool action_seen_{false};
  bool position_seen_{false};
  std::string position_instrument_;
  int login_error_{0};
  int action_error_{0};
};

std::string input_for(tc::OrderBinding& binding, sdk::TraderSdkAdapter& adapter,
                      const std::string& ref, int qty = 1) {
  Order order = qft::domain::make_order(1, ClientOrderId{"stub-order"}, 1, Side::Buy,
                                        Offset::Open, qft::domain::OrderType::Limit, Qty{qty},
                                        Price{Decimal::from_raw(3490 * kScale)}, {});
  auto input = tc::ReportTranslator::to_input_order(order, ref, "rb2610", "9999", "stub-user");
  EXPECT_TRUE(input.has_value());
  EXPECT_TRUE(binding.bind(ref, 1, ClientOrderId{"stub-order"}));
  EXPECT_GE(adapter.submit(*input), 0);
  return ref;
}

// 连发多笔用于事件风暴测试：每笔用不同的本地单号与 OrderRef。
// 注意 adapter.max_order_ref() 只是登录应答里的柜台起点（不会自增），连发时
// 必须自己递增分配，否则第二笔会拿到同一个 OrderRef、绑定直接失败。
std::string submit_burst_order(tc::OrderBinding& binding, sdk::TraderSdkAdapter& adapter,
                                qft::domain::OrderId local_id, const std::string& ref) {
  const ClientOrderId client{"burst-" + std::to_string(local_id)};
  Order order = qft::domain::make_order(local_id, client, 1, Side::Buy, Offset::Open,
                                        qft::domain::OrderType::Limit, Qty{1},
                                        Price{Decimal::from_raw(3490 * kScale)}, {});
  auto input = tc::ReportTranslator::to_input_order(order, ref, "rb2610", "9999", "stub-user");
  EXPECT_TRUE(input.has_value());
  EXPECT_TRUE(binding.bind(ref, local_id, client));
  EXPECT_GE(adapter.submit(*input), 0);
  return ref;
}

sdk::CancelRequest cancel_request_for(tc::OrderBinding& binding, const std::string& ref,
                                      const std::string& instrument) {
  sdk::CancelRequest cancel;
  cancel.order_ref = ref;
  cancel.exchange_id = "SHFE";
  cancel.instrument = instrument;
  const auto entry = binding.find_by_ref(ref);
  if (entry) {
    cancel.order_sys_id = entry->order_sys_id;
    cancel.front_id = entry->front_id;
    cancel.session_id = entry->session_id;
  }
  return cancel;
}

// 轮询等待：账户快照的更新不经过回报回调，不会唤醒 Recorder 的条件变量，
// 用 cv.wait_for 只能等满超时再判一次（既慢又像"靠超时兜底的通过"）。
template <typename Pred>
bool wait_until(Pred pred, int timeout_ms = 3000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return pred();
}

// 确定性调度点的上下文：钩子被触发时在这里记录观察到的状态。
//
// 关键：钩子里直接读 adapter.state()。钩子触发点正好落在"状态已发布、
// ready 尚未置位"的窗口里——如果实现把 set_ready 写在 publish 之前，
// 这里的 ready_ 已经是 true，等待方已经被唤醒，此时读到的状态可能还是旧的。
// 于是"唤醒后读到的必须是最新值"这条约束从偶发变成必现的断言。
struct ScheduleProbe {
  sdk::TraderSdkAdapter* adapter{nullptr};
  std::mutex mu;
  std::condition_variable cv;
  bool fired{false};
  sdk::SessionState observed{sdk::SessionState::Disconnected};
  bool logged_in{false};
  std::string point;
};

// 钩子在适配器自己的工作线程上被调用；它不能阻塞等待自己，
// 所以这里只做"读一次状态并记录"，读动作由等待方在钩子返回后断言。
void schedule_hook(const char* point, void* context) {
  auto* probe = static_cast<ScheduleProbe*>(context);
  if (probe == nullptr) return;
  std::lock_guard<std::mutex> lock(probe->mu);
  probe->fired = true;
  probe->point = point != nullptr ? point : "";
  if (probe->adapter != nullptr) {
    probe->observed = probe->adapter->state();
    probe->logged_in = probe->adapter->logged_in();
  }
  probe->cv.notify_all();
}

}  // namespace

// 顺序约束的确定性回归：状态必须先于 ready 发布。
//
// 以前这条只能靠"连跑 5 轮全绿"来间接验证——而"5 轮不挂"在概率上
// 区分不了"真修好了"和"窗口变窄了"。现在用调度钩子在 publish 与
// ready 之间插手，读一次 state()：顺序写反时这一步必然读到旧状态，
// 问题从偶发变成 100% 复现。
TEST(TradeCtpSdkSession, StateIsPublishedBeforeReadyBecomesVisible) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};

  ScheduleProbe probe;
  probe.adapter = &adapter;
  sdk::TraderSdkAdapter::set_schedule_hook(&schedule_hook, &probe);
  ASSERT_TRUE(adapter.start(3000));
  sdk::TraderSdkAdapter::set_schedule_hook(nullptr, nullptr);

  // 钩子确实被触发了——否则这条用例就是"什么都没验证"。
  std::unique_lock<std::mutex> lock(probe.mu);
  ASSERT_TRUE(probe.cv.wait_for(lock, std::chrono::milliseconds(3000),
                                [&] { return probe.fired; }))
      << "调度钩子未被触发：publish_before_ready 埋点丢失";
  EXPECT_EQ(probe.point, "publish_before_ready");

  // 窗口内读到的状态必须已经是 Ready：状态发布必须早于 ready 置位。
  EXPECT_EQ(probe.observed, sdk::SessionState::Ready)
      << "状态发布晚于 ready 置位：唤醒方会读到旧状态；"
      << "observed=" << static_cast<int>(probe.observed)
      << " logged_in=" << probe.logged_in
      << " point=" << probe.point;

  // 会话就绪后读到的状态必须是 Ready：ready 可见时状态已经发布。
  EXPECT_EQ(adapter.state(), sdk::SessionState::Ready);
  EXPECT_TRUE(adapter.logged_in());
  lock.unlock();
}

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

  const auto entry = binding.find_by_ref(ref);
  ASSERT_TRUE(entry.has_value());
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

TEST(TradeCtpSdkSession, AccountSnapshotComesFromCounterNotHandInput) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  EXPECT_FALSE(adapter.account_snapshot().valid()) << "未查询前不能报快照有效";
  EXPECT_GE(adapter.query_account(), 0);
  EXPECT_GE(adapter.query_positions(), 0);
  ASSERT_TRUE(adapter.wait_queries_done(3000));

  const sdk::AccountSnapshotData snap = adapter.account_snapshot();
  ASSERT_TRUE(snap.valid()) << "柜台应答后快照必须有效";
  EXPECT_EQ(snap.equity_raw, 1000000 * kScale) << "Balance 来自柜台，不是手填参数";
  EXPECT_EQ(snap.available_raw, 800000 * kScale);
  EXPECT_EQ(snap.margin_used_raw, 100000 * kScale);
  const auto pos = snap.positions.find("rb2610");
  ASSERT_NE(pos, snap.positions.end()) << "持仓必须带交易所合约代码";
  EXPECT_EQ(pos->second, 2) << "多头 2 手应解析为正数";
}

TEST(TradeCtpSdkSession, AccountSnapshotRefreshDoesNotDoubleCount) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  // 每轮都重新查资金/持仓（等价于 --account-refresh-ms 的周期刷新）。
  // 柜台只回同一份 rb2610 持仓 2 手，快照必须整表重建而不是累加。
  for (int round = 1; round <= 3; ++round) {
    EXPECT_GE(adapter.query_account(), 0);
    EXPECT_GE(adapter.query_positions(), 0);
    ASSERT_TRUE(adapter.wait_queries_done(3000)) << "第 " << round << " 轮查询未应答";
    const sdk::AccountSnapshotData snap = adapter.account_snapshot();
    ASSERT_TRUE(snap.valid()) << "第 " << round << " 轮快照不完整";
    const auto pos = snap.positions.find("rb2610");
    ASSERT_NE(pos, snap.positions.end());
    EXPECT_EQ(pos->second, 2) << "第 " << round << " 轮刷新把同一份持仓累加了";
    EXPECT_EQ(snap.positions.size(), 1U) << "刷新不得残留已不存在的合约";
  }
  EXPECT_EQ(adapter.request_errors(), 0U) << "重复 finish 不得制造查询错误";
  qft::ctp_stub::reset();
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

TEST(TradeCtpSdkSession, LoginCredentialFailureDoesNotRetry) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_login_fail(true);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); },
                                [&](const sdk::SessionStatus& s) { rec.status(s); }};

  EXPECT_FALSE(adapter.start(1500));
  // 桩回调与工作线程是异步的：等 Failed 状态真正到达再断言，避免固定超时抖动。
  ASSERT_TRUE(rec.wait([&] {
    return std::any_of(rec.statuses.begin(), rec.statuses.end(), [](const sdk::SessionStatus& s) {
      return s.state == sdk::SessionState::Failed;
    });
  }, 3000));
  EXPECT_EQ(adapter.reconnect_attempts(), 0U)
      << "密码/权限错误是永久失败，自动重走认证链会耗光柜台锁定次数";
  qft::ctp_stub::reset();
}

TEST(TradeCtpStubStrict, RejectsLoginBeforeAuthenticate) {
  qft::ctp_stub::reset();
  CThostFtdcTraderApi* api = CThostFtdcTraderApi::CreateFtdcTraderApi("");
  StrictSpi spi{*api};
  api->RegisterSpi(&spi);
  CThostFtdcReqUserLoginField login{};
  EXPECT_EQ(api->ReqUserLogin(&login, 7), 0);
  ASSERT_TRUE(spi.wait_login(1000));
  EXPECT_NE(spi.login_error(), 0) << "未认证先登录必须回错误码";
  api->RegisterSpi(nullptr);
  api->Release();
}

TEST(TradeCtpStubStrict, RejectsModifyActionFlagForCancel) {
  qft::ctp_stub::reset();
  CThostFtdcTraderApi* api = CThostFtdcTraderApi::CreateFtdcTraderApi("");
  StrictSpi spi{*api};
  api->RegisterSpi(&spi);
  api->Init();
  ASSERT_TRUE(spi.wait_ready(3000)) << "桩应完整走认证→登录→结算确认";
  CThostFtdcInputOrderActionField action{};
  action.ActionFlag = '3';  // AF_Modify，不是 AF_Delete('0')
  EXPECT_EQ(api->ReqOrderAction(&action, 9), 0);
  ASSERT_TRUE(spi.wait_action(1000));
  EXPECT_NE(spi.action_error(), 0) << "撤单 ActionFlag 写错必须被桩拒绝";
  api->RegisterSpi(nullptr);
  api->Release();
}

TEST(TradeCtpStubStrict, PositionQueryHonorsRequestedInstrument) {
  qft::ctp_stub::reset();
  CThostFtdcTraderApi* api = CThostFtdcTraderApi::CreateFtdcTraderApi("");
  StrictSpi spi{*api};
  api->RegisterSpi(&spi);
  api->Init();
  ASSERT_TRUE(spi.wait_ready(3000));

  CThostFtdcQryInvestorPositionField req{};
  std::strncpy(req.InstrumentID, "rb2601", sizeof(req.InstrumentID) - 1);
  EXPECT_EQ(api->ReqQryInvestorPosition(&req, 11), 0);
  ASSERT_TRUE(spi.wait_positions(1000)) << "桩未回持仓";
  EXPECT_EQ(spi.position_instrument(), "rb2601")
      << "桩必须按请求合约回填，否则其它合约持仓静默为 0、风控被绕过";

  api->RegisterSpi(nullptr);
  api->Release();
}

TEST(TradeCtpSdkSession, OfficialInsertRejectProducesRejectEvent) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_insert_scenario(qft::ctp_stub::InsertScenario::Reject);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref);
  ASSERT_TRUE(rec.wait([&] {
    return std::any_of(rec.reports.begin(), rec.reports.end(), [](const OrderEventData& e) {
      return std::holds_alternative<qft::domain::RejectEvent>(e);
    });
  }));
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(rec.mu);
    for (const auto& event : rec.reports) {
      if (const auto* reject = std::get_if<qft::domain::RejectEvent>(&event)) {
        EXPECT_EQ(reject->reason, "stub insufficient margin");
        found = true;
      }
    }
  }
  EXPECT_TRUE(found) << "官方 OrderSubmitStatus='4' 没有产生 RejectEvent";
  qft::ctp_stub::reset();
}

TEST(TradeCtpSdkSession, PartialFillThenTradePricesAverage) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_insert_scenario(qft::ctp_stub::InsertScenario::PartialFill);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref, 2);
  ASSERT_TRUE(rec.wait([&] {
    int fills = 0;
    for (const auto& e : rec.reports) {
      if (std::holds_alternative<FillEvent>(e)) ++fills;
    }
    return fills >= 2;
  }));

  Order order = qft::domain::make_order(1, ClientOrderId{"stub-order"}, 1, Side::Buy, Offset::Open,
                                        qft::domain::OrderType::Limit, Qty{2},
                                        Price{Decimal::from_raw(3490 * kScale)}, {});
  ASSERT_TRUE(qft::domain::apply_event(
                  order, qft::domain::OrderEvent{1, 1, {}, qft::domain::SubmitEvent{}})
                  .has_value());
  ASSERT_TRUE(qft::domain::apply_event(
                  order, qft::domain::OrderEvent{2, 1, {}, qft::domain::SentEvent{}})
                  .has_value());
  // 不手工补 AckEvent：桩的 NoTradeQueueing 回报会由翻译层产生 Ack，
  // 这条路径就是 CLI 真实走的路径。
  qft::domain::EventSeq seq = 3;
  std::lock_guard<std::mutex> lock(rec.mu);
  for (const auto& event : rec.reports) {
    ASSERT_TRUE(qft::domain::apply_event(
                    order, qft::domain::OrderEvent{seq++, 1, {}, event})
                    .has_value());
  }
  EXPECT_EQ(order.filled.v, 2);
  EXPECT_EQ(order.priced_qty.v, 2);
  EXPECT_EQ(order.avg_fill_price.raw(), 3500 * kScale)
      << "先零价 AckFill、再 OnRtnTrade 时均价不能是 0";
  qft::ctp_stub::reset();
}

TEST(TradeCtpSdkSession, AccountRefreshAfterFill) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_auto_fill(true);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderConfig cfg = config();
  cfg.account_refresh_ms = 0;  // 只靠事件触发，不许周期刷新替它兜底
  cfg.account_refresh_throttle_ms = 20;
  sdk::TraderSdkAdapter adapter{cfg, binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  ASSERT_GE(adapter.query_account(), 0);
  ASSERT_GE(adapter.query_positions(), 0);
  ASSERT_TRUE(adapter.wait_queries_done(3000));
  const auto before = adapter.account_snapshot();
  ASSERT_TRUE(before.valid());
  EXPECT_EQ(before.available_raw, 800000 * kScale);

  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref, 2);
  ASSERT_TRUE(rec.wait([&] {
    const auto snap = adapter.account_snapshot();
    return snap.valid() && snap.available_raw == 798000 * kScale;
  })) << "成交后事件刷新没有回柜台读新的可用资金";

  const auto after = adapter.account_snapshot();
  const auto pos = after.positions.find("rb2610");
  ASSERT_NE(pos, after.positions.end());
  EXPECT_EQ(pos->second, 4) << "成交 2 手后持仓应从基准 2 手变成 4 手";

  qft::domain::risk_gate::RiskRequest risk;
  risk.live = true;
  risk.client_id = ClientOrderId{"next-order"};
  risk.instrument = qft::domain::InstrumentId{1};
  risk.side = Side::Buy;
  risk.offset = Offset::Open;
  risk.type = qft::domain::OrderType::Limit;
  risk.qty = Qty{1};
  risk.qty_multiplier = 10;
  risk.price = Price{Decimal::from_raw(3500 * kScale)};

  qft::domain::risk_gate::AccountSnapshot account;
  account.equity = qft::domain::Money{Decimal::from_raw(after.equity_raw)};
  account.available = qft::domain::Money{Decimal::from_raw(after.available_raw)};
  account.margin_used = qft::domain::Money{Decimal::from_raw(after.margin_used_raw)};
  account.last_price = Price{Decimal::from_raw(3500 * kScale)};
  account.live_trading_enabled = true;
  for (const auto& [ins, qty] : after.positions) {
    if (ins == "rb2610") account.positions[risk.instrument] = Qty{qty};
  }
  qft::domain::risk_gate::RiskLimits limits;
  limits.max_position_qty = Qty{3};
  const auto decision = qft::domain::risk_gate::check(risk, account, limits);
  const auto* reject = qft::domain::risk_gate::rejected(decision);
  ASSERT_NE(reject, nullptr) << "刷新后持仓 4 手，超限单必须被拒";
  EXPECT_EQ(reject->rule, qft::domain::risk_gate::RiskRule::PositionLimitExceeded);
  qft::ctp_stub::reset();
}

// 复审 P1：合并窗口在默认配置下形同虚设——刷新后只隔 1ms 就允许下一次查询，
// 一笔成交会连发资金+持仓三组查询，撞上 CTP 约 1 次/秒的查询流控后快照被判无效，
// 风控从此拒单，而日志上只看得到"快照无效"。这里断言"事件风暴被压成 <= 2 次
// 资金查询"，而不是像原来那样只断言"刷新发生过"（那种断言挡不住这个洞）。
TEST(TradeCtpSdkSession, AccountRefreshMergesEventBurstIntoSingleQuery) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_auto_fill(true);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderConfig cfg = config();
  cfg.account_refresh_ms = 0;       // 只靠事件触发，不许周期刷新替它兜底
  cfg.account_refresh_throttle_ms = 200;
  sdk::TraderSdkAdapter adapter{cfg, binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  const std::uint64_t base = adapter.max_order_ref();
  for (int i = 0; i < 5; ++i) {
    submit_burst_order(binding, adapter, static_cast<qft::domain::OrderId>(i + 1),
                       std::to_string(base + 1 + static_cast<std::uint64_t>(i)));
  }
  // 5 笔成交全部落库后，可用资金必须是一次查询读到的新值（800000 → 795000）。
  std::int64_t seen = -1;
  bool saw_expected = false;
  ASSERT_TRUE(wait_until([&] {
    const auto snap = adapter.account_snapshot();
    seen = snap.valid() ? snap.available_raw : -1;
    saw_expected = snap.valid() && snap.available_raw == 795000 * kScale;
    return saw_expected;
  })) << "available_raw=" << seen / kScale << " queries=" << qft::ctp_stub::account_query_count();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const int queries = qft::ctp_stub::account_query_count();
  EXPECT_GE(queries, 1) << "成交后必须真的查过柜台";
  // 必须是恰好一次，不是"不超过两次"：上界 2 太松，合并窗口彻底失效时
  // （第一次事件被立刻消费）查询次数恰好是 2，仍然落在上界内——
  // 这种弱断言正是"改回去看用例有没有牙"抓不住的那一类。
  EXPECT_EQ(queries, 1) << "5 笔成交的事件风暴必须被合并窗口压成 1 次资金查询";
  qft::ctp_stub::reset();
}

// 刷新间隔的第二道防线：两次资金查询的间隔不得小于合并窗口。
// 合并窗口（throttle）保证"事件风暴只查一次"，而查询后的下次排期
// （gap）保证周期刷新也不会把查询打密——两者取大者。
//
// 这条与 AccountRefreshMergesEventBurstIntoSingleQuery 守的是不同的东西：
// 那条守"事件触发的刷新被合并"，这条守"刷新之间的间隔"。
// 缺了这条，第二道防线坏掉时没有任何用例会发现。
TEST(TradeCtpSdkSession, AccountRefreshGapIsNotShorterThanThrottle) {
  qft::ctp_stub::reset();
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderConfig cfg = config();
  cfg.account_refresh_ms = 0;       // 不开周期刷新，只看事件触发的那一次
  cfg.account_refresh_throttle_ms = 400;
  sdk::TraderSdkAdapter adapter{cfg, binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  // 触发一次刷新，让适配器安排下一次查询的时间。
  adapter.request_account_refresh();
  ASSERT_TRUE(wait_until([&] { return qft::ctp_stub::account_query_count() >= 1; }, 3000))
      << "首次资金查询未发出";
  const int after_first = qft::ctp_stub::account_query_count();

  // 合并窗口是 400ms：窗口内再触发一次刷新，也不该有第二次查询。
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  adapter.request_account_refresh();
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  EXPECT_EQ(qft::ctp_stub::account_query_count(), after_first)
      << "合并窗口内不得再发资金查询";

  // 窗口过后再触发一次刷新，必须允许发出第二次查询——
  // 间隔不得退化到 1ms，否则等于没有窗口。
  ASSERT_TRUE(wait_until([&] { return qft::ctp_stub::account_query_count() > after_first; }, 3000))
      << "合并窗口过后应允许下一次查询";
  qft::ctp_stub::reset();
}

// 复审 P1 续：查询在途时不得并发发下一次。并发查询会让柜台看到同一时刻多组
// 请求并返回负值，快照被判无效；适配器必须等上一轮回来再发。
TEST(TradeCtpSdkSession, AccountRefreshDoesNotOverlapWhileQueryInFlight) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_auto_fill(true);
  qft::ctp_stub::set_account_query_delay_ms(400);  // 资金查询应答延迟 400ms
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderConfig cfg = config();
  cfg.account_refresh_ms = 0;
  cfg.account_refresh_throttle_ms = 200;
  sdk::TraderSdkAdapter adapter{cfg, binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  // 第一次资金查询：桩 400ms 后才应答，in-flight 持续中。
  ASSERT_GE(adapter.query_account(), 0);
  const int issued = qft::ctp_stub::account_query_count();
  ASSERT_EQ(issued, 1);

  const std::uint64_t base = adapter.max_order_ref();
  for (int i = 0; i < 3; ++i) {
    submit_burst_order(binding, adapter, static_cast<qft::domain::OrderId>(i + 1),
                       std::to_string(base + 1 + static_cast<std::uint64_t>(i)));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  EXPECT_EQ(qft::ctp_stub::account_query_count(), issued)
      << "上一轮资金查询还在途，不得并发发第二次";
  // 应答回来后，事件触发的刷新才允许发出：最多再补一轮，不能堆积。
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  EXPECT_LE(qft::ctp_stub::account_query_count() - issued, 1)
      << "在途查询结束后最多补一次刷新，不能堆积成查询风暴";
  qft::ctp_stub::reset();
}

TEST(TradeCtpSdkSession, AccountRefreshFailureMarksSnapshotInvalid) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_auto_fill(true);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderConfig cfg = config();
  cfg.account_refresh_throttle_ms = 20;
  sdk::TraderSdkAdapter adapter{cfg, binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));

  ASSERT_GE(adapter.query_account(), 0);
  ASSERT_GE(adapter.query_positions(), 0);
  ASSERT_TRUE(adapter.wait_queries_done(3000));
  ASSERT_TRUE(adapter.account_snapshot().valid());

  qft::ctp_stub::set_account_query_fail(true);
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref, 2);
  ASSERT_TRUE(rec.wait([&] { return !adapter.account_snapshot().valid(); }))
      << "成交触发的刷新失败必须把快照标为无效，风控才能拒单";
  EXPECT_NE(adapter.account_snapshot().account_error, 0);
  EXPECT_EQ(adapter.account_snapshot().positions_valid, true)
      << "资金查询失败不应误伤持仓查询结果";
  qft::ctp_stub::reset();
}

TEST(TradeCtpSdkSession, CancelRetrySucceedsAfterTimeout) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_cancel_delay_ms(60);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref);
  ASSERT_TRUE(rec.wait([&] { return !rec.reports.empty(); }));
  const auto cancel = cancel_request_for(binding, ref, "rb2610");

  ASSERT_GE(adapter.cancel(cancel), 0);
  EXPECT_EQ(adapter.wait_cancel_ack(20), sdk::CancelAckResult::Timeout)
      << "柜台延迟应答时不能把超时误判为成功";
  ASSERT_GE(adapter.cancel(cancel), 0);
  EXPECT_EQ(adapter.wait_cancel_ack(500), sdk::CancelAckResult::Accepted);
  EXPECT_EQ(qft::ctp_stub::cancel_attempt_count(), 2);
  qft::ctp_stub::reset();
}

TEST(TradeCtpSdkSession, CancelRejectIsReportedAndCanBeRetried) {
  qft::ctp_stub::reset();
  qft::ctp_stub::set_cancel_reject(1505);
  Recorder rec;
  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{config(), binding, [&](const sdk::Report& r) { rec.report(r); }};
  ASSERT_TRUE(adapter.start(3000));
  const std::string ref = std::to_string(adapter.max_order_ref() + 1);
  input_for(binding, adapter, ref);
  ASSERT_TRUE(rec.wait([&] { return !rec.reports.empty(); }));
  const auto cancel = cancel_request_for(binding, ref, "rb2610");

  ASSERT_GE(adapter.cancel(cancel), 0);
  EXPECT_EQ(adapter.wait_cancel_ack(500), sdk::CancelAckResult::Rejected);
  ASSERT_GE(adapter.cancel(cancel), 0);
  EXPECT_EQ(adapter.wait_cancel_ack(500), sdk::CancelAckResult::Rejected);
  EXPECT_EQ(adapter.cancel_rejects(), 2U);
  EXPECT_EQ(qft::ctp_stub::cancel_attempt_count(), 2);
  qft::ctp_stub::reset();
}

TEST(TradeCtpTranslator, SeenOrderReportsAreBounded) {
  qft::ctp_stub::reset();
  tc::OrderBinding binding;
  tc::ReportTranslator translator{binding};
  const std::string first_ref = "900000";
  ASSERT_TRUE(binding.bind(first_ref, 1, ClientOrderId{"bounded"}));
  tc::CtpOrderField first{};
  first.order_ref = first_ref;
  first.order_status = tc::ctp_const::kNoTradeQueueing;
  first.order_submit_status = tc::ctp_const::kAccepted;
  ASSERT_TRUE(translator.translate_order(first).has_value());
  EXPECT_FALSE(translator.translate_order(first).has_value())
      << "窗口内的重复状态回显必须被去重";

  for (int i = 0; i < 4098; ++i) {
    const std::string ref = std::to_string(910000 + i);
    ASSERT_TRUE(binding.bind(ref, static_cast<qft::domain::OrderId>(i + 2),
                             ClientOrderId{"bounded-filler"}));
    tc::CtpOrderField field{};
    field.order_ref = ref;
    field.order_status = tc::ctp_const::kNoTradeQueueing;
    field.order_submit_status = tc::ctp_const::kAccepted;
    ASSERT_TRUE(translator.translate_order(field).has_value());
  }
  EXPECT_TRUE(translator.translate_order(first).has_value())
      << "超出 4096 条后最老键应被淘汰，不能让去重集合无界增长";
}

TEST(TradeCtpTranslator, ExpiredCannotCoexistWithOpenCounterStatus) {
  EXPECT_TRUE(tc::is_open_order_status(tc::ctp_const::kNoTradeQueueing));
  EXPECT_TRUE(tc::is_open_order_status(tc::ctp_const::kPartTradedQueueing));
  EXPECT_FALSE(tc::is_open_order_status(tc::ctp_const::kAllTraded));
  EXPECT_FALSE(tc::is_open_order_status(tc::ctp_const::kCanceled));
}
