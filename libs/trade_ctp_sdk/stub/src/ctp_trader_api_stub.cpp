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
std::atomic<int> g_insert_scenario{0};  // InsertScenario
std::atomic<bool> g_login_fail{false};

// 桩按官方 6.7.11 的回调顺序与字段语义校验请求：常量抄反（例如撤单
// ActionFlag 写成 '3'）或跳过认证直接登录，都会收到非零错误应答。
constexpr int kProtocolOrderError = 1501;
constexpr int kActionFlagError = 1502;

void copy_text(char* dst, std::size_t capacity, const char* src) {
  if (capacity == 0) return;
  std::memset(dst, 0, capacity);
  if (src == nullptr) return;
  const std::size_t n = std::min(std::strlen(src), capacity - 1);
  std::memcpy(dst, src, n);
}

CThostFtdcRspInfoField error_info(int id, const char* message) {
  CThostFtdcRspInfoField info{};
  info.ErrorID = id;
  copy_text(info.ErrorMsg, sizeof(info.ErrorMsg), message);
  return info;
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
    if (const char* value = std::getenv("QFT_CTP_STUB_INSERT_REJECT")) {
      if (std::strcmp(value, "1") == 0) {
        g_insert_scenario.store(static_cast<int>(qft::ctp_stub::InsertScenario::Reject),
                                std::memory_order_relaxed);
      }
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_PARTIAL_FILL")) {
      if (std::strcmp(value, "1") == 0) {
        g_insert_scenario.store(static_cast<int>(qft::ctp_stub::InsertScenario::PartialFill),
                                std::memory_order_relaxed);
      }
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
    if (!front_up_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "未连接前置不能认证");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspAuthenticate(nullptr, &info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    auth_id_ = id;
    auth_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqUserLogin(CThostFtdcReqUserLoginField*, int id) override {
    // 6.7.11：认证成功回调之后才允许登录。
    if (!authenticated_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "未认证不能登录");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspUserLogin(nullptr, &info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    login_id_ = id;
    login_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*, int id) override {
    if (!logged_in_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "未登录不能确认结算单");
      deliver([&](CThostFtdcTraderSpi* spi) {
        spi->OnRspSettlementInfoConfirm(nullptr, &info, id, true);
      });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    settle_id_ = id;
    settle_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqOrderInsert(CThostFtdcInputOrderField* req, int id) override {
    if (req == nullptr) return -1;
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能报单");
      deliver([&](CThostFtdcTraderSpi* spi) {
        spi->OnRspOrderInsert(req, &info, id, true);
        spi->OnErrRtnOrderInsert(req, &info);
      });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    insert_ = *req;
    insert_id_ = id;
    insert_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqOrderAction(CThostFtdcInputOrderActionField* req, int id) override {
    if (req == nullptr) return -1;
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能撤单");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspOrderAction(req, &info, id, true); });
      return 0;
    }
    // 官方 THOST_FTDC_AF_Delete='0'，'3' 是改单且必须带改价字段。
    // 上一版常量抄反，桩不校验所以三个撤销测试全绿；这里直接回错误。
    if (req->ActionFlag != '0') {
      auto info = error_info(kActionFlagError, "ActionFlag 必须是删除('0')");
      deliver([&](CThostFtdcTraderSpi* spi) {
        spi->OnRspOrderAction(req, &info, id, true);
        CThostFtdcOrderActionField rejected{};
        copy_text(rejected.OrderRef, sizeof(rejected.OrderRef), req->OrderRef);
        rejected.ActionFlag = req->ActionFlag;
        copy_text(rejected.StatusMsg, sizeof(rejected.StatusMsg), info.ErrorMsg);
        spi->OnErrRtnOrderAction(&rejected, &info);
      });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    action_ = *req;
    action_id_ = id;
    action_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryOrder(CThostFtdcQryOrderField*, int id) override {
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能查单");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspError(&info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    qry_order_id_ = id;
    qry_order_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryTrade(CThostFtdcQryTradeField*, int id) override {
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能查成交");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspError(&info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    qry_trade_id_ = id;
    qry_trade_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryTradingAccount(CThostFtdcQryTradingAccountField*, int id) override {
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能查资金");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspError(&info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    qry_account_id_ = id;
    qry_account_requested_ = true;
    cv_.notify_all();
    return 0;
  }

  int ReqQryInvestorPosition(CThostFtdcQryInvestorPositionField* req, int id) override {
    if (!settled_.load(std::memory_order_acquire)) {
      auto info = error_info(kProtocolOrderError, "会话未就绪不能查持仓");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspError(&info, id, true); });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    // 按请求合约回填：桩不能固定回 rb2610，否则查别的合约会静默得到 0 持仓，
    // 风控的持仓上限检查就被绕过了。空 InstrumentID 保持默认合约。
    qry_position_instrument_ =
        (req != nullptr && req->InstrumentID[0] != '\0') ? std::string(req->InstrumentID)
                                                         : std::string{"rb2610"};
    qry_position_id_ = id;
    qry_position_requested_ = true;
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
    while (!stop_.load(std::memory_order_acquire) && !flag.load(std::memory_order_acquire)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  CThostFtdcOrderField make_report(const CThostFtdcInputOrderField& order, char status,
                                   char submit_status, int traded) const {
    CThostFtdcOrderField rsp{};
    copy_text(rsp.OrderRef, sizeof(rsp.OrderRef), order.OrderRef);
    copy_text(rsp.OrderSysID, sizeof(rsp.OrderSysID), "        101");
    copy_text(rsp.InstrumentID, sizeof(rsp.InstrumentID), order.InstrumentID);
    copy_text(rsp.ExchangeID, sizeof(rsp.ExchangeID), order.ExchangeID);
    rsp.Direction = order.Direction;
    copy_text(rsp.CombOffsetFlag, sizeof(rsp.CombOffsetFlag), order.CombOffsetFlag);
    copy_text(rsp.CombHedgeFlag, sizeof(rsp.CombHedgeFlag), order.CombHedgeFlag);
    rsp.OrderStatus = status;
    rsp.OrderSubmitStatus = submit_status;
    copy_text(rsp.TradingDay, sizeof(rsp.TradingDay), "20261207");
    rsp.LimitPrice = order.LimitPrice;
    rsp.VolumeTotalOriginal = order.VolumeTotalOriginal;
    rsp.VolumeTraded = traded;
    rsp.VolumeTotal = order.VolumeTotalOriginal - traded;
    rsp.FrontID = 1;
    rsp.SessionID = 42;
    return rsp;
  }

  CThostFtdcTradeField make_trade(const CThostFtdcOrderField& order, const char* trade_id,
                                  double price, int volume) const {
    CThostFtdcTradeField trade{};
    copy_text(trade.OrderRef, sizeof(trade.OrderRef), order.OrderRef);
    copy_text(trade.OrderSysID, sizeof(trade.OrderSysID), order.OrderSysID);
    copy_text(trade.TradeID, sizeof(trade.TradeID), trade_id);
    copy_text(trade.InstrumentID, sizeof(trade.InstrumentID), order.InstrumentID);
    copy_text(trade.ExchangeID, sizeof(trade.ExchangeID), order.ExchangeID);
    trade.Direction = order.Direction;
    trade.OffsetFlag = '0';
    trade.HedgeFlag = '1';
    trade.Price = price;
    trade.Volume = volume;
    copy_text(trade.TradingDay, sizeof(trade.TradingDay), "20261207");
    return trade;
  }

  void handle_insert(const CThostFtdcInputOrderField& order) {
    const int scenario = g_insert_scenario.load(std::memory_order_relaxed);
    if (scenario == static_cast<int>(qft::ctp_stub::InsertScenario::Reject)) {
      // 官方 OrderSubmitStatus InsertRejected='4'；OrderStatus 用 Unknown='a'。
      CThostFtdcOrderField rejected =
          make_report(order, 'a', '4', 0);
      // 桩字段按 GBK 上报；用 ASCII 避免 UTF-8 源码串经 GBK→UTF-8 二次转换乱码。
      copy_text(rejected.StatusMsg, sizeof(rejected.StatusMsg), "stub insufficient margin");
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&rejected); });
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = rejected;
      have_order_ = true;
      return;
    }

    const bool partial = scenario == static_cast<int>(qft::ctp_stub::InsertScenario::PartialFill);
    const bool fill_all = partial || g_auto_fill.load(std::memory_order_relaxed);
    CThostFtdcOrderField accepted =
        make_report(order, partial ? '1' : '3', '3', 0);  // NoTradeQueueing / Accepted
    // '3' 是 OrderSubmitStatus::Accepted；旧桩写 '1'（CancelSubmitted）是错的。
    deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&accepted); });
    {
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = accepted;
      have_order_ = true;
    }
    if (!fill_all) return;

    const int total = order.VolumeTotalOriginal;
    const int first_volume = partial ? std::max(1, total / 2) : total;
    const double first_price = order.LimitPrice + 10.0;  // 与限价不同，验证均价取成交价
    auto first_trade = make_trade(accepted, "stub-trade-1", first_price, first_volume);
    deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnTrade(&first_trade); });

    CThostFtdcOrderField filled = accepted;
    if (!partial) {
      filled.OrderStatus = '0';  // AllTraded
      filled.VolumeTraded = first_volume;
      filled.VolumeTotal = 0;
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&filled); });
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = filled;
      last_trade_ = first_trade;
      have_trade_ = true;
      return;
    }

    // 部分成交路径：先推累计量（无成交价）的 OnRtnOrder，再由 OnRtnTrade 补价，
    // 最后补齐剩余量。覆盖"均价恒为 0"的乱序场景。
    filled.OrderStatus = '1';  // PartTradedQueueing
    filled.VolumeTraded = first_volume;
    filled.VolumeTotal = total - first_volume;
    deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&filled); });
    {
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = filled;
      last_trade_ = first_trade;
      have_trade_ = true;
    }

    const int rest = total - first_volume;
    if (rest > 0) {
      auto rest_trade = make_trade(accepted, "stub-trade-2", first_price, rest);
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnTrade(&rest_trade); });
      CThostFtdcOrderField all = filled;
      all.OrderStatus = '0';
      all.VolumeTraded = total;
      all.VolumeTotal = 0;
      deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRtnOrder(&all); });
      std::lock_guard<std::mutex> lock(mu_);
      last_order_ = all;
      last_trade_ = rest_trade;
    }
  }

  void run() noexcept {
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    front_up_.store(true, std::memory_order_release);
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
          // 先置阶段标志再回调：SPI 可以在回调里立刻发下一步请求。
          authenticated_.store(true, std::memory_order_release);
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
          if (g_login_fail.load(std::memory_order_relaxed)) {
            info = error_info(kProtocolOrderError, "CTP:不合法的登录");
            deliver([&](CThostFtdcTraderSpi* spi) {
              spi->OnRspUserLogin(nullptr, &info, id, true);
            });
          } else {
            logged_in_.store(true, std::memory_order_release);
            deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspUserLogin(&rsp, &info, id, true); });
          }
          login_answered_ = true;
          continue;
        }
        if (!settle_answered_) {
          wait_for(settle_requested_);
          if (stop_.load(std::memory_order_acquire)) return;
          const int id = settle_id_;
          CThostFtdcSettlementInfoConfirmField rsp{};
          CThostFtdcRspInfoField info{};
          settled_.store(true, std::memory_order_release);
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
        front_up_.store(false, std::memory_order_release);
        authenticated_.store(false, std::memory_order_release);
        logged_in_.store(false, std::memory_order_release);
        settled_.store(false, std::memory_order_release);
        deliver([](CThostFtdcTraderSpi* spi) { spi->OnFrontDisconnected(4097); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        front_up_.store(true, std::memory_order_release);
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
        handle_insert(order);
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
          if (have_order_ && last_order_.OrderStatus != '0' && last_order_.OrderStatus != '5' &&
              last_order_.OrderSubmitStatus != '4') {
            last_order_.OrderStatus = '5';     // Canceled
            last_order_.OrderSubmitStatus = '3';  // Accepted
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

      if (qry_account_requested_.exchange(false)) {
        const int id = qry_account_id_;
        CThostFtdcRspInfoField info{};
        CThostFtdcTradingAccountField account{};
        // 桩给一份固定但非零的账户快照：权益 1,000,000 / 可用 800,000 / 保证金 100,000。
        // 风控读真快照路径必须能在桩上跑通，不能再靠手填参数蒙混。
        account.Balance = 1000000.0;
        account.Available = 800000.0;
        account.CurrMargin = 100000.0;
        copy_text(account.TradingDay, sizeof(account.TradingDay), "20261207");
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspQryTradingAccount(&account, &info, id, false);
        });
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspQryTradingAccount(nullptr, &info, id, true);
        });
      }

      if (qry_position_requested_.exchange(false)) {
        const int id = qry_position_id_;
        CThostFtdcRspInfoField info{};
        CThostFtdcInvestorPositionField pos{};
        // 桩回一笔所请求合约的多头 2 手，验证 SDK 净持仓解析（不是从手填参数读）。
        copy_text(pos.InstrumentID, sizeof(pos.InstrumentID), qry_position_instrument_.c_str());
        pos.PosiDirection = '2';
        pos.Position = 2;
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryInvestorPosition(&pos, &info, id, false); });
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspQryInvestorPosition(nullptr, &info, id, true);
        });
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  std::mutex mu_;
  std::condition_variable cv_;
  CThostFtdcTraderSpi* spi_{nullptr};
  std::atomic<bool> started_{false};
  std::atomic<bool> stop_{false};
  std::atomic<bool> front_up_{false};
  std::atomic<bool> authenticated_{false};
  std::atomic<bool> logged_in_{false};
  std::atomic<bool> settled_{false};
  std::atomic<bool> auth_requested_{false};
  std::atomic<bool> login_requested_{false};
  std::atomic<bool> settle_requested_{false};
  std::atomic<bool> insert_requested_{false};
  std::atomic<bool> action_requested_{false};
  std::atomic<bool> qry_order_requested_{false};
  std::atomic<bool> qry_trade_requested_{false};
  std::atomic<bool> qry_account_requested_{false};
  std::atomic<bool> qry_position_requested_{false};
  int auth_id_{0};
  int login_id_{0};
  int settle_id_{0};
  int insert_id_{0};
  int action_id_{0};
  int qry_order_id_{0};
  int qry_trade_id_{0};
  int qry_account_id_{0};
  int qry_position_id_{0};
  std::string qry_position_instrument_{"rb2610"};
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

void set_insert_scenario(InsertScenario scenario) noexcept {
  g_insert_scenario.store(static_cast<int>(scenario), std::memory_order_relaxed);
}

void set_login_fail(bool fail) noexcept {
  g_login_fail.store(fail, std::memory_order_relaxed);
}

void reset() noexcept {
  g_auto_fill.store(false, std::memory_order_relaxed);
  g_disconnect_after_ready_ms.store(0, std::memory_order_relaxed);
  g_insert_scenario.store(static_cast<int>(InsertScenario::Normal), std::memory_order_relaxed);
  g_login_fail.store(false, std::memory_order_relaxed);
}

}  // namespace qft::ctp_stub
