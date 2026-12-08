#include <ThostFtdcTraderApi.h>
#include <qft/ctp_stub/control.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_auto_fill{false};
std::atomic<int> g_disconnect_after_ready_ms{0};
std::atomic<int> g_insert_scenario{0};  // InsertScenario
std::atomic<bool> g_login_fail{false};
std::atomic<int> g_cancel_delay_ms{0};
std::atomic<int> g_cancel_reject{0};
std::atomic<int> g_cancel_attempts{0};
std::atomic<bool> g_account_query_fail{false};
std::atomic<bool> g_position_query_fail{false};
std::atomic<bool> g_query_order_omit{false};
std::atomic<int> g_filled_qty{0};
// 资金查询次数与应答延迟：合并窗口/in-flight 不并发这两条断言要靠它们观察。
std::atomic<int> g_account_query_count{0};
std::atomic<int> g_account_query_delay_ms{0};
// 成交编号：真实 CTP 的 TradeID 全局唯一，桩必须每笔给不同的 ID，
// 否则后一笔成交会被去重吞掉，"连发多笔"根本表达不出来。
std::atomic<int> g_trade_seq{0};
// 成交延迟：把"成交发生在报单之后 N 毫秒"表达出来。
std::atomic<int> g_fill_delay_ms{0};
// 对账差异注入：0=无 1=柜台多一笔 2=柜台少一笔 3=数量不符。
std::atomic<int> g_recon_diff_mode{0};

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

std::int64_t now_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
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
    if (const char* value = std::getenv("QFT_CTP_STUB_CANCEL_DELAY_MS")) {
      g_cancel_delay_ms.store(std::atoi(value), std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_CANCEL_REJECT")) {
      g_cancel_reject.store(std::atoi(value), std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_FILL_DELAY_MS")) {
      g_fill_delay_ms.store(std::atoi(value), std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_RECON_DIFF")) {
      const std::string mode{value};
      if (mode == "extra") {
        g_recon_diff_mode.store(1, std::memory_order_relaxed);
      } else if (mode == "missing") {
        g_recon_diff_mode.store(2, std::memory_order_relaxed);
      } else if (mode == "mismatch") {
        g_recon_diff_mode.store(3, std::memory_order_relaxed);
      }
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_ACCOUNT_FAIL")) {
      g_account_query_fail.store(std::strcmp(value, "1") == 0, std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_POSITION_FAIL")) {
      g_position_query_fail.store(std::strcmp(value, "1") == 0, std::memory_order_relaxed);
    }
    if (const char* value = std::getenv("QFT_CTP_STUB_QUERY_ORDER_OMIT")) {
      g_query_order_omit.store(std::strcmp(value, "1") == 0, std::memory_order_relaxed);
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
    // 队列而不是单个槽位：并发报单会互相覆盖，事件风暴（连发多笔）根本
    // 表达不出来，合并窗口也就无从验证。
    insert_queue_.push_back(*req);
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
    g_cancel_attempts.fetch_add(1, std::memory_order_relaxed);
    const int reject_id = g_cancel_reject.load(std::memory_order_relaxed);
    if (reject_id != 0) {
      auto info = error_info(reject_id, "stub cancel rejected");
      CThostFtdcOrderActionField rejected{};
      copy_text(rejected.OrderRef, sizeof(rejected.OrderRef), req->OrderRef);
      deliver([&](CThostFtdcTraderSpi* spi) {
        spi->OnRspOrderAction(req, &info, id, true);
        spi->OnErrRtnOrderAction(&rejected, &info);
      });
      return 0;
    }
    std::lock_guard<std::mutex> lock(mu_);
    action_ = *req;
    action_id_ = id;
    action_not_before_ms_ = now_ms() + g_cancel_delay_ms.load(std::memory_order_relaxed);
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
    g_account_query_count.fetch_add(1, std::memory_order_relaxed);
    qry_account_id_ = id;
    qry_account_requested_ = true;
    const int delay = g_account_query_delay_ms.load(std::memory_order_relaxed);
    account_query_not_before_ms_ = delay > 0 ? now_ms() + delay : 0;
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
    // 成交延迟：让"撤单时单还活着、之后才成交"这种时序能被表达。否则
    // --strict 的"撤单未确认"路径永远造不出来，只能靠断言想象它对。
    if (const int delay = g_fill_delay_ms.load(std::memory_order_relaxed); delay > 0) {
      pending_fill_ = accepted;
      pending_fill_total_ = total;
      pending_fill_partial_ = partial;
      pending_fill_not_before_ms_ = now_ms() + delay;
      return;
    }
    deliver_fill(accepted, total, partial);
  }

  void deliver_fill(const CThostFtdcOrderField& accepted, int total, bool partial) {
    const int first_volume = partial ? std::max(1, total / 2) : total;
    const double first_price = accepted.LimitPrice + 10.0;  // 与限价不同，验证均价取成交价
    const std::string trade_id =
        "stub-trade-" + std::to_string(g_trade_seq.fetch_add(1, std::memory_order_relaxed) + 1);
    g_filled_qty.fetch_add(first_volume, std::memory_order_relaxed);
    auto first_trade = make_trade(accepted, trade_id.c_str(), first_price, first_volume);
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
      g_filled_qty.fetch_add(rest, std::memory_order_relaxed);
      auto rest_trade = make_trade(accepted, (trade_id + "-b").c_str(), first_price, rest);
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
      bool has_insert = false;
      CThostFtdcInputOrderField insert_order;
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (!insert_queue_.empty()) {
          insert_order = insert_queue_.front();
          insert_queue_.pop_front();
          has_insert = true;
        }
      }
      if (has_insert) {
        handle_insert(insert_order);
      }

      // 延迟成交：到期才推成交回报，让"撤单时还没成交"的时序能被构造。
      if (pending_fill_not_before_ms_ > 0 && now_ms() >= pending_fill_not_before_ms_) {
        const CThostFtdcOrderField accepted = pending_fill_;
        const int total = pending_fill_total_;
        const bool partial = pending_fill_partial_;
        pending_fill_not_before_ms_ = 0;
        deliver_fill(accepted, total, partial);
      }

      if (action_requested_.load(std::memory_order_acquire) &&
          now_ms() >= action_not_before_ms_ &&
          action_requested_.exchange(false)) {
        CThostFtdcInputOrderActionField action;
        int action_id = 0;
        {
          std::lock_guard<std::mutex> lock(mu_);
          action = action_;
          action_id = action_id_;
        }
        CThostFtdcRspInfoField ack{};  // ErrorID=0：柜台已接受撤单请求
        deliver([&](CThostFtdcTraderSpi* spi) {
          spi->OnRspOrderAction(&action, &ack, action_id, true);
        });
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
        if (have_local && !g_query_order_omit.load(std::memory_order_relaxed)) {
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
        if (!have_local) {
          // 没有本进程的成交时，按被查询的合约造一笔确定性的成交。
          // 桩是假柜台、没有历史，但结算对账必须能在"上一轮交易、本轮对账"
          // 这种跨进程场景下比得上——TradeID 固定，取第一笔成交的名字。
          copy_text(trade.InstrumentID, sizeof(trade.InstrumentID),
                    qry_position_instrument_.c_str());
          copy_text(trade.TradeID, sizeof(trade.TradeID), "stub-trade-1");
          trade.Volume = 1;
          trade.Price = 3500.0;
          have_local = true;
        }
        if (have_local && g_recon_diff_mode.load(std::memory_order_relaxed) != 2) {
          // 结算对账差异注入（成交级）：柜台多一笔 / 少一笔 / 数量不符。
          // 少一笔（mode 2）走这里不回报，等于柜台不认本地那笔成交。
          const int diff_mode = g_recon_diff_mode.load(std::memory_order_relaxed);
          if (diff_mode == 3) {
            trade.Volume += 1;  // 数量不符：柜台比本地多一手
          }
          deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryTrade(&trade, &info, id, false); });
          if (diff_mode == 1) {
            // 多一笔：柜台多出一笔本地没有的成交。
            CThostFtdcTradeField extra = trade;
            copy_text(extra.TradeID, sizeof(extra.TradeID), "stub-extra-trade");
            extra.Volume = 1;
            deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryTrade(&extra, &info, id, false); });
          }
        }
        deliver([&](CThostFtdcTraderSpi* spi) { spi->OnRspQryTrade(nullptr, &info, id, true); });
      }

      if (qry_account_requested_.load(std::memory_order_acquire) &&
          now_ms() >= account_query_not_before_ms_ &&
          qry_account_requested_.exchange(false)) {
        const int id = qry_account_id_;
        CThostFtdcRspInfoField info{};
        CThostFtdcTradingAccountField account{};
        if (g_account_query_fail.load(std::memory_order_relaxed)) {
          info = error_info(1503, "stub account query failed");
        } else {
          // 桩给一份固定但非零的账户快照：成交后可用/保证金随成交量变化。
          // 风控读真快照路径必须能在桩上跑通，不能再靠手填参数蒙混。
          const int filled = g_filled_qty.load(std::memory_order_relaxed);
          account.Balance = 1000000.0;
          account.Available = 800000.0 - 1000.0 * filled;
          account.CurrMargin = 100000.0 + 1000.0 * filled;
          copy_text(account.TradingDay, sizeof(account.TradingDay), "20261207");
        }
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
        if (g_position_query_fail.load(std::memory_order_relaxed)) {
          info = error_info(1504, "stub position query failed");
        } else {
          // 桩回一笔所请求合约的多头持仓：基准 2 手 + 本进程成交量。
          // 成交后快照必须变，才能证明事件驱动刷新不是"重回旧数据"。
          copy_text(pos.InstrumentID, sizeof(pos.InstrumentID), qry_position_instrument_.c_str());
          pos.PosiDirection = '2';
          pos.Position = 2 + g_filled_qty.load(std::memory_order_relaxed);
        }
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
  std::atomic<bool> action_requested_{false};
  std::atomic<bool> qry_order_requested_{false};
  std::atomic<bool> qry_trade_requested_{false};
  std::atomic<bool> qry_account_requested_{false};
  std::atomic<bool> qry_position_requested_{false};
  int auth_id_{0};
  int login_id_{0};
  int settle_id_{0};
  int action_id_{0};
  std::int64_t action_not_before_ms_{0};
  std::int64_t account_query_not_before_ms_{0};
  std::int64_t pending_fill_not_before_ms_{0};
  int pending_fill_total_{0};
  bool pending_fill_partial_{false};
  CThostFtdcOrderField pending_fill_{};
  int qry_order_id_{0};
  int qry_trade_id_{0};
  int qry_account_id_{0};
  int qry_position_id_{0};
  std::string qry_position_instrument_{"rb2610"};
  // 报单队列：并发报单不再互相覆盖，事件风暴能被真实表达。
  std::deque<CThostFtdcInputOrderField> insert_queue_;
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

void set_cancel_delay_ms(int delay_ms) noexcept {
  g_cancel_delay_ms.store(std::max(0, delay_ms), std::memory_order_relaxed);
}

void set_cancel_reject(int error_id) noexcept {
  g_cancel_reject.store(error_id, std::memory_order_relaxed);
}

int cancel_attempt_count() noexcept {
  return g_cancel_attempts.load(std::memory_order_relaxed);
}

void set_account_query_fail(bool fail) noexcept {
  g_account_query_fail.store(fail, std::memory_order_relaxed);
}

void set_position_query_fail(bool fail) noexcept {
  g_position_query_fail.store(fail, std::memory_order_relaxed);
}
void set_account_query_delay_ms(int delay_ms) noexcept {
  g_account_query_delay_ms.store(delay_ms, std::memory_order_relaxed);
}
int account_query_count() noexcept {
  return g_account_query_count.load(std::memory_order_relaxed);
}
void set_fill_delay_ms(int delay_ms) noexcept {
  g_fill_delay_ms.store(delay_ms, std::memory_order_relaxed);
}
void set_recon_diff_mode(int mode) noexcept {
  g_recon_diff_mode.store(mode, std::memory_order_relaxed);
}

void set_query_order_omit(bool omit) noexcept {
  g_query_order_omit.store(omit, std::memory_order_relaxed);
}

void reset() noexcept {
  g_auto_fill.store(false, std::memory_order_relaxed);
  g_disconnect_after_ready_ms.store(0, std::memory_order_relaxed);
  g_insert_scenario.store(static_cast<int>(InsertScenario::Normal), std::memory_order_relaxed);
  g_login_fail.store(false, std::memory_order_relaxed);
  g_cancel_delay_ms.store(0, std::memory_order_relaxed);
  g_cancel_reject.store(0, std::memory_order_relaxed);
  g_cancel_attempts.store(0, std::memory_order_relaxed);
  g_account_query_fail.store(false, std::memory_order_relaxed);
  g_position_query_fail.store(false, std::memory_order_relaxed);
  g_query_order_omit.store(false, std::memory_order_relaxed);
  g_filled_qty.store(0, std::memory_order_relaxed);
  g_account_query_count.store(0, std::memory_order_relaxed);
  g_account_query_delay_ms.store(0, std::memory_order_relaxed);
  g_trade_seq.store(0, std::memory_order_relaxed);
  g_fill_delay_ms.store(0, std::memory_order_relaxed);
  g_recon_diff_mode.store(0, std::memory_order_relaxed);
}

}  // namespace qft::ctp_stub
