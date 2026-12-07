#include <ThostFtdcTraderApi.h>
#include <qft/ctp_stub/control.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_auto_fill{false};
std::atomic<int> g_disconnect_after_ready_ms{0};

void copy_text(char* dst, std::size_t capacity, const char* src) {
  if (capacity == 0) return;
  std::memset(dst, 0, capacity);
  if (src == nullptr) return;
  const std::size_t n = std::min(std::strlen(src), capacity - 1);
  std::memcpy(dst, src, n);
}

class StubTraderApi final : public CThostFtdcTraderApi {
 public:
  StubTraderApi() {
    // 命令行端到端测试通过环境变量配置，gtest 直接调 control.hpp。
    if (const char* value = std::getenv("QFT_CTP_STUB_FILL")) {
      g_auto_fill.store(std::strcmp(value, "1") == 0, std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_DISCONNECT_MS")) {
      g_disconnect_after_ready_ms.store(std::atoi(value), std::memory_order_relaxed);
    }
  }

  static CThostFtdcTraderApi* create(const char*) { return new StubTraderApi(); }

  void RegisterSpi(CThostFtdcTraderSpi* spi) override {
    std::lock_guard<std::mutex> lock(mu_);
    spi_ = spi;
  }

  void RegisterFront(char*) override {}

  void SubscribePrivateTopic(int) override {}
  void SubscribePublicTopic(int) override {}

  void Init() override {
    if (started_.exchange(true)) return;
    worker_ = std::thread([this] { run(); });
  }

  void Release() override {
    stop_.store(true, std::memory_order_release);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    delete this;
  }

  int ReqAuthenticate(CThostFtdcReqAuthenticateField* req, int id) override {
    if (req == nullptr) return -1;
    std::lock_guard<std::mutex> lock(mu_);
    auth_id_ = id;
    auth_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqUserLogin(CThostFtdcReqUserLoginField*, int id) override {
    std::lock_guard<std::mutex> lock(mu_);
    login_id_ = id;
    login_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*, int id) override {
    std::lock_guard<std::mutex> lock(mu_);
    settle_id_ = id;
    settle_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqOrderInsert(CThostFtdcInputOrderField* req, int id) override {
    if (req == nullptr) return -1;
    std::lock_guard<std::mutex> lock(mu_);
    insert_ = *req;
    insert_id_ = id;
    insert_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqOrderAction(CThostFtdcInputOrderActionField* req, int id) override {
    if (req == nullptr) return -1;
    std::lock_guard<std::mutex> lock(mu_);
    action_ = *req;
    action_id_ = id;
    action_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryOrder(CThostFtdcQryOrderField*, int id) override {
    std::lock_guard<std::mutex> lock(mu_);
    qry_order_id_ = id;
    qry_order_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryTrade(CThostFtdcQryTradeField*, int id) override {
    std::lock_guard<std::mutex> lock(mu_);
    qry_trade_id_ = id;
    qry_trade_requested_ = true;
    cv_.notify_all();
    return 0;
  }

 private:
  template <typename Fn>
  void deliver(Fn fn) {
    CThostFtdcTraderSpi* target = nullptr;
    {
      std::lock_guard<std::mutex> lock(mu_);
      target = spi_;
    }
    if (target != nullptr) fn(target);
  }

  void wait_for(const std::atomic<bool>& flag) {
    while (!stop_.load(std::memory_order_acquire) &&
           !flag.load(std::memory_order_acquire)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  void run() noexcept {
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    deliver([](CThostFtdcTraderSpi* spi) { spi->OnFrontConnected(); });

    // 外层是会话循环：断线重连后完整重走认证链。
    for (;;) {
      for (;;) {
        if (stop_.load(std::memory_order_acquire)) return;
        if (!auth_answered_) {
        wait_for(auth_requested_);
        if (stop_.load(std::memory_order_acquire)) return;
        const int id = auth_id_;
        CThostFtdcRspAuthenticateField rsp{};
        CThostFtdcRspInfoField info{};
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspAuthenticate(&rsp, &info, id, true);
        });
        auth_answered_ = true;
        continue;
      }
      if (!login_answered_) {
        wait_for(login_requested_);
        if (stop_.load(std::memory_order_acquire)) return;
        const int id = login_id_;
        CThostFtdcRspUserLoginField rsp{};
        copy_text(rsp.TradingDay, sizeof(rsp.TradingDay), "20261207");
        copy_text(rsp.UserID, sizeof(rsp.UserID), "stub-user");
        copy_text(rsp.MaxOrderRef, sizeof(rsp.MaxOrderRef), "1000001");
        rsp.FrontID = 1;
        rsp.SessionID = 42;
        CThostFtdcRspInfoField info{};
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspUserLogin(&rsp, &info, id, true); });
        login_answered_ = true;
        continue;
      }
      if (!settle_answered_) {
        wait_for(settle_requested_);
        if (stop_.load(std::memory_order_acquire)) return;
        const int id = settle_id_;
        CThostFtdcSettlementInfoConfirmField rsp{};
        CThostFtdcRspInfoField info{};
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspSettlementInfoConfirm(&rsp, &info, id, true);
        });
        settle_answered_ = true;
        continue;
      }
        break;
      }

      const int disconnect_ms = g_disconnect_after_ready_ms.load(std::memory_order_relaxed);
    if (disconnect_ms > 0 && !drop_done_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(disconnect_ms));
      if (stop_.load(std::memory_order_acquire)) return;
      deliver([](CThostFtdcTraderSpi* spi) { spi->OnFrontDisconnected(4097); });
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      deliver([](CThostFtdcTraderSpi* spi) { spi->OnFrontConnected(); });
      auth_answered_ = false;
      login_answered_ = false;
      settle_answered_ = false;
      auth_requested_.store(false, std::memory_order_release);
      login_requested_.store(false, std::memory_order_release);
      settle_requested_.store(false, std::memory_order_release);
      drop_done_ = true;
      continue;  // 重新走认证链，验证 ready 必须等结算确认
    }
    break;
    }

    // 会话就绪后持续处理报单/撤单/查询请求。
    for (;;) {
      if (stop_.load(std::memory_order_acquire)) return;
      if (insert_requested_.exchange(false)) {
      CThostFtdcInputOrderField order;
      {
        std::lock_guard<std::mutex> lock(mu_);
        order = insert_;
      }
      CThostFtdcOrderField rsp{};
      copy_text(rsp.OrderRef, sizeof(rsp.OrderRef), order.OrderRef);
      copy_text(rsp.OrderSysID, sizeof(rsp.OrderSysID), "        101");
      copy_text(rsp.InstrumentID, sizeof(rsp.InstrumentID), order.InstrumentID);
      copy_text(rsp.ExchangeID, sizeof(rsp.ExchangeID), order.ExchangeID);
      rsp.Direction = order.Direction;
      copy_text(rsp.CombOffsetFlag, sizeof(rsp.CombOffsetFlag), order.CombOffsetFlag);
      copy_text(rsp.CombHedgeFlag, sizeof(rsp.CombHedgeFlag), order.CombHedgeFlag);
      rsp.OrderStatus = '3';         // NoTradeQueueing
      rsp.OrderSubmitStatus = '1';
      copy_text(rsp.TradingDay, sizeof(rsp.TradingDay), "20261207");
      rsp.LimitPrice = order.LimitPrice;
      rsp.VolumeTotalOriginal = order.VolumeTotalOriginal;
      rsp.VolumeTotal = order.VolumeTotalOriginal;
      rsp.FrontID = 1;
      rsp.SessionID = 42;
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&rsp); });
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = rsp;
      have_order_ = true;
    }

    if (g_auto_fill.load(std::memory_order_relaxed) && have_order_ &&
        last_order_.OrderStatus != '0' && last_order_.OrderStatus != '5') {
      CThostFtdcTradeField trade{};
      copy_text(trade.OrderRef, sizeof(trade.OrderRef), last_order_.OrderRef);
      copy_text(trade.OrderSysID, sizeof(trade.OrderSysID), last_order_.OrderSysID);
      copy_text(trade.TradeID, sizeof(trade.TradeID), "stub-trade-1");
      copy_text(trade.InstrumentID, sizeof(trade.InstrumentID), last_order_.InstrumentID);
      copy_text(trade.ExchangeID, sizeof(trade.ExchangeID), last_order_.ExchangeID);
      trade.Direction = last_order_.Direction;
      trade.OffsetFlag = '0';
      trade.HedgeFlag = '1';
      // 故意与限价不同，验证均价取成交价而非限价。
      trade.Price = last_order_.LimitPrice + 10.0;
      trade.Volume = last_order_.VolumeTotalOriginal;
      copy_text(trade.TradingDay, sizeof(trade.TradingDay), "20261207");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnTrade(&trade); });
      CThostFtdcOrderField filled = last_order_;
      filled.OrderStatus = '0';
      filled.VolumeTraded = trade.Volume;
      filled.VolumeTotal = 0;
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&filled); });
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = filled;
      last_trade_ = trade;
      have_trade_ = true;
    }

    if (action_requested_.exchange(false)) {
      CThostFtdcInputOrderActionField action;
      {
        std::lock_guard<std::mutex> lock(mu_);
        action = action_;
      }
      (void)action;
      CThostFtdcOrderField canceled{};
      bool send_canceled = false;
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (have_order_) {
          last_order_.OrderStatus = '5';
          last_order_.OrderSubmitStatus = '4';
          canceled = last_order_;
          send_canceled = true;
        }
      }
      if (send_canceled) {
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&canceled); });
      }
    }

    if (qry_order_requested_.exchange(false)) {
      const int id = qry_order_id_;
      CThostFtdcRspInfoField info{};
      CThostFtdcOrderField order{};
      bool have_local = false;
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (have_order_) {
          order = last_order_;
          have_local = true;
        }
      }
      if (have_local) {
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryOrder(&order, &info, id, false); });
      }
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryOrder(nullptr, &info, id, true); });
    }

    if (qry_trade_requested_.exchange(false)) {
      const int id = qry_trade_id_;
      CThostFtdcRspInfoField info{};
      CThostFtdcTradeField trade{};
      bool have_local = false;
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (have_trade_) {
          trade = last_trade_;
          have_local = true;
        }
      }
      if (have_local) {
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryTrade(&trade, &info, id, false); });
      }
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryTrade(nullptr, &info, id, true); });
    }

      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  std::mutex mu_;
  std::condition_variable cv_;
  CThostFtdcTraderSpi* spi_{nullptr};
  std::atomic<bool> started_{false};
  std::atomic<bool> stop_{false};
  std::atomic<bool> auth_requested_{false};
  std::atomic<bool> login_requested_{false};
  std::atomic<bool> settle_requested_{false};
  std::atomic<bool> insert_requested_{false};
  std::atomic<bool> action_requested_{false};
  std::atomic<bool> qry_order_requested_{false};
  std::atomic<bool> qry_trade_requested_{false};
  int auth_id_{0};
  int login_id_{0};
  int settle_id_{0};
  int insert_id_{0};
  int action_id_{0};
  int qry_order_id_{0};
  int qry_trade_id_{0};
  CThostFtdcInputOrderField insert_{};
  CThostFtdcInputOrderActionField action_{};
  CThostFtdcOrderField last_order_{};
  CThostFtdcTradeField last_trade_{};
  bool have_order_{false};
  bool have_trade_{false};
  bool auth_answered_{false};
  bool login_answered_{false};
  bool settle_answered_{false};
  bool drop_done_{false};
  std::thread worker_;
};

}  // namespace

CThostFtdcTraderApi* CThostFtdcTraderApi::CreateFtdcTraderApi(const char* flow_path) {
  (void)flow_path;
  return StubTraderApi::create(flow_path);
}

namespace qft::ctp_stub {

void set_auto_fill(bool enabled) noexcept {
  g_auto_fill.store(enabled, std::memory_order_relaxed);
}

void set_disconnect_after_ready_ms(int delay_ms) noexcept {
  g_disconnect_after_ready_ms.store(delay_ms, std::memory_order_relaxed);
}

void reset() noexcept {
  g_auto_fill.store(false, std::memory_order_relaxed);
  g_disconnect_after_ready_ms.store(0, std::memory_order_relaxed);
}

}  // namespace qft::ctp_stub
