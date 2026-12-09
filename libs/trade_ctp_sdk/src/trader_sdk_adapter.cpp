#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#include <qft/core/guard.hpp>

// 厂商头是 GBK 编码，工程按 /utf-8 编译时中文注释会报 C4819/C4828；/WX 下需局部关闭。
#pragma warning(push)
#pragma warning(disable : 4100 4819 4828)
#include <ThostFtdcTraderApi.h>
#include <ThostFtdcUserApiStruct.h>
#pragma warning(pop)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace qft::trade_ctp_sdk {
namespace {

using qft::trade_ctp::CtpInputOrder;
using qft::trade_ctp::CtpOrderField;
using qft::trade_ctp::CtpTradeField;
using qft::domain::OrderEventData;

constexpr int kSessionRequestTimeoutMs = 5000;
constexpr std::size_t kMaxRejectKeys = 4096;
// 与 core::Decimal::kScale 一致：CTP 金额是 double，转成 1e-8 定点 raw 再做风控。
constexpr double kMoneyScale = 100000000.0;

// 会改变资金/持仓的终态回报。SDK 自己在这里置刷新标志，CLI 的 CtpOms hook
// 只是显式补充；两者走同一个合并窗口，不会重复查询。
// 不认 AckFillEvent：OnRtnOrder 的受理/部分成交回显只是累计量回显，真正动钱的是
// OnRtnTrade 对应的 FillEvent。认了它会让每张单多刷一次查询。
bool changes_account(const OrderEventData& data) noexcept {
  return std::holds_alternative<qft::domain::FillEvent>(data) ||
         std::holds_alternative<qft::domain::CanceledEvent>(data) ||
         std::holds_alternative<qft::domain::RejectEvent>(data);
}

// CTP double 金额 -> 1e-8 定点 raw。非有限值/越界一律判为无效（0 且由调用侧拒单），
// 不能靠 static_cast 的 UB 把脏快照变成"看起来合法"的 0 权益。
std::int64_t money_to_raw(double value) noexcept {
  if (!std::isfinite(value)) return 0;
  const double scaled = value * kMoneyScale;
  constexpr double kMax = static_cast<double>(std::numeric_limits<std::int64_t>::max());
  constexpr double kMin = static_cast<double>(std::numeric_limits<std::int64_t>::min());
  if (scaled >= kMax) return std::numeric_limits<std::int64_t>::max();
  if (scaled <= kMin) return std::numeric_limits<std::int64_t>::min();
  return static_cast<std::int64_t>(scaled);
}

void copy_field(char* dst, std::size_t capacity, std::string_view src) noexcept {
  if (capacity == 0) return;
  const std::size_t n = std::min(src.size(), capacity - 1);
  std::memset(dst, 0, capacity);
  std::memcpy(dst, src.data(), n);
}

// CTP 单字符枚举 typedef 是 char（不是 char[1]），必须单独赋值。
void set_char(char& dst, std::string_view src) noexcept {
  dst = src.empty() ? '\0' : src.front();
}

std::string field_string(const char* text) {
  if (text == nullptr) return {};
  return std::string{text};
}

// 6.7.11 的单字符枚举是 char 而不是 char[1]，不能用 field_string。
std::string char_field(char value) noexcept {
  return value == '\0' ? std::string{} : std::string(1, value);
}

// CTP 的 char[] 全部是 GBK；进核心翻译层前统一转 UTF-8。
std::string gbk_to_utf8(const char* text) {
  if (text == nullptr || text[0] == '\0') return {};
#if defined(_WIN32)
  const int wide_len = ::MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
  if (wide_len <= 0) return {};
  std::wstring wide(static_cast<std::size_t>(wide_len), L'\0');
  if (::MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, text, -1, wide.data(), wide_len) <= 0) {
    return {};
  }
  const int utf8_len =
      ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_len, nullptr, 0, nullptr, nullptr);
  if (utf8_len <= 0) return {};
  std::string out(static_cast<std::size_t>(utf8_len), '\0');
  if (::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_len, out.data(), utf8_len, nullptr,
                            nullptr) <= 0) {
    return {};
  }
  if (!out.empty() && out.back() == '\0') out.pop_back();
  return out;
#else
  return std::string{text};
#endif
}

bool rsp_failed(const CThostFtdcRspInfoField* info) noexcept {
  return info != nullptr && info->ErrorID != 0;
}

std::int64_t steady_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// 调度钩子：进程级全局。生产路径恒为空（一次原子读 + 分支）。
std::atomic<ScheduleHook> g_schedule_hook{nullptr};
std::atomic<void*> g_schedule_context{nullptr};

// 在关键临界点触发钩子。point 用稳定字符串，测试据此决定要不要插手。
void fire_schedule_hook(const char* point) noexcept {
  const ScheduleHook hook = g_schedule_hook.load(std::memory_order_acquire);
  if (hook == nullptr) return;
  hook(point, g_schedule_context.load(std::memory_order_acquire));
}

// CThostFtdcOrderField::OrderStatus -> domain 终态候选。价格传 0：查询只确认
// "状态与累计量"，成交均价仍以 OnRtnTrade/ReqQryTrade 的权威成交价为准。
qft::domain::OrderStatus confirmed_status(const CThostFtdcOrderField& field) noexcept {
  const std::string status = char_field(field.OrderStatus);
  if (status == qft::trade_ctp::order_status::kAllTraded) {
    return qft::domain::OrderStatus::Filled;
  }
  if (status == qft::trade_ctp::order_status::kPartTradedQueueing ||
      status == qft::trade_ctp::order_status::kPartTradedNotQueueing) {
    return qft::domain::OrderStatus::PartiallyFilled;
  }
  if (status == qft::trade_ctp::order_status::kCanceled) {
    return qft::domain::OrderStatus::Canceled;
  }
  if (status == qft::trade_ctp::order_status::kUnknown) {
    return qft::domain::OrderStatus::Unknown;
  }
  return qft::domain::OrderStatus::Accepted;
}

}  // namespace

const char* session_state_name(SessionState state) noexcept {
  switch (state) {
    case SessionState::Disconnected: return "Disconnected";
    case SessionState::Connecting: return "Connecting";
    case SessionState::Authenticating: return "Authenticating";
    case SessionState::LoggingIn: return "LoggingIn";
    case SessionState::Confirming: return "Confirming";
    case SessionState::Ready: return "Ready";
    case SessionState::Failed: return "Failed";
  }
  return "Unknown";
}

struct TraderSdkAdapter::Impl final {
  Impl(TraderConfig cfg, qft::trade_ctp::OrderBinding& order_binding, ReportSink report_sink,
       StatusSink status)
      : config(std::move(cfg)),
        binding(order_binding),
        sink(std::move(report_sink)),
        status_sink(std::move(status)),
        translator(binding),
        backoff_ms_(config.reconnect_base_ms > 0 ? config.reconnect_base_ms : 500) {
    api_ = CThostFtdcTraderApi::CreateFtdcTraderApi(config.flow_path.c_str());
    if (api_ == nullptr) return;
    front_ = config.front_address;
    api_->RegisterSpi(&spi);
    api_->RegisterFront(front_.data());  // RegisterFront 要求可写 char*
    api_->SubscribePrivateTopic(THOST_TERT_QUICK);
    api_->SubscribePublicTopic(THOST_TERT_QUICK);
    // 注意：Init() 只在 start() 里调用。未连接就 ReqUserLogin 必被柜台拒绝。
  }

  ~Impl() {
    stopping_.store(true, std::memory_order_release);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (api_ != nullptr) {
      // 与行情侧同一条生命周期铁律：先摘 SPI 再 Release，Release 后不能 Join。
      api_->RegisterSpi(nullptr);
      api_->Release();
      api_ = nullptr;
    }
  }

  // ---- 工作线程：所有 API 请求都在这里发起，绝不在 SPI 回调里重入 ----
  void session_loop() noexcept {
    while (!stopping_.load(std::memory_order_acquire)) {
      std::unique_lock<std::mutex> lock(mu_);
      cv_.wait_for(lock, std::chrono::milliseconds(20),
                   [this] { return stopping_.load(std::memory_order_acquire); });
      lock.unlock();

      if (!front_connected_.load(std::memory_order_acquire)) continue;
      // 凭证/权限类失败是永久错误：柜台按次累计锁定计数，自动重走认证链
      // 只会在一次进程运行里把剩余次数耗光。必须由调用方换凭据后重启。
      if (auth_fatal_.load(std::memory_order_acquire)) continue;
      const std::int64_t now = steady_ms();
      if (now < retry_at_ms_.load(std::memory_order_acquire)) continue;

      if (!ready_.load(std::memory_order_acquire)) {
        const bool pending = need_auth_.load(std::memory_order_acquire) ||
                             need_login_.load(std::memory_order_acquire) ||
                             need_settle_.load(std::memory_order_acquire);
        const std::int64_t deadline = stage_deadline_ms_.load(std::memory_order_acquire);
        // deadline==0 表示尚未发出请求（无期限），不能当成"已超时"。
        if (pending && deadline != 0 && now > deadline) {
          publish(SessionState::Failed, "会话请求超时，重走认证链", 0);
          reset_session_chain();
          schedule_backoff();
          continue;
        }
        if (need_auth_.exchange(false)) {
          send_authenticate();
        } else if (need_login_.exchange(false)) {
          send_login();
        } else if (need_settle_.exchange(false)) {
          send_settlement_confirm();
        }
        continue;
      }

      // ready 之后：周期刷新与事件刷新都只在工作线程发查询，绝不在 SPI 回调里重入。
      // in-flight 时不重入；事件在窗口内合并，只查一次。
      if (account_queries_inflight_.load(std::memory_order_acquire) != 0) continue;
      const std::int64_t next = next_account_refresh_ms_.load(std::memory_order_acquire);
      const bool periodic_due =
          config.account_refresh_ms > 0 && (next == 0 || now >= next);
      if (!account_refresh_due_.load(std::memory_order_acquire) && !periodic_due) continue;
      if (now < next) continue;  // 节流窗口未到；下一次循环再看
      account_refresh_due_.store(false, std::memory_order_release);
      send_account_query();
      send_positions_query();
      next_account_refresh_ms_.store(now + refresh_gap_ms(), std::memory_order_release);
    }
  }

  // 两次资金/持仓查询之间的最小间隔 = 合并窗口与周期刷新间隔的较大者。
  // 这里曾经写成 max(1, account_refresh_ms)：默认 account_refresh_ms=0 时只有 1ms，
  // 事件一来工作线程立刻发查询，"合并窗口"根本不存在——一笔成交会连发资金+持仓
  // 三组查询，撞上 CTP 约 1 次/秒的查询流控后快照被判无效，风控从此拒单。
  std::int64_t refresh_gap_ms() const noexcept {
    const std::int64_t gap =
        std::max<std::int64_t>({1, config.account_refresh_throttle_ms, config.account_refresh_ms});
    // 运行期守卫：两次查询的间隔不得小于合并窗口。间隔一小，事件一来就连发
    // 资金+持仓查询，撞上 CTP 约 1 次/秒的流控后快照被判无效、风控从此拒单。
    QFT_ENSURE_MSG(gap >= static_cast<std::int64_t>(std::max(1, config.account_refresh_throttle_ms)),
                   "refresh_gap",
                   std::string{"gap_ms="} + std::to_string(gap));
    return gap;
  }

  void request_account_refresh() noexcept {
    const std::int64_t throttle =
        std::max<std::int64_t>(1, config.account_refresh_throttle_ms > 0
                                      ? config.account_refresh_throttle_ms
                                      : 1);
    const std::int64_t desired = steady_ms() + throttle;
    std::int64_t current = next_account_refresh_ms_.load(std::memory_order_acquire);
    // 多次事件合并：只把下一次查询时间提前，不把已经安排好的更早查询推后。
    // current == 0 表示"从未安排过"，同样要提前到 now+throttle；否则第一次事件
    // 会被工作线程立刻消费，合并窗口形同虚设。
    while ((current == 0 || current > desired) &&
           !next_account_refresh_ms_.compare_exchange_weak(
               current, desired, std::memory_order_acq_rel, std::memory_order_acquire)) {
    }
    account_refresh_due_.store(true, std::memory_order_release);
    cv_.notify_all();
  }

  void send_authenticate() noexcept {
    if (config.app_id.empty() || config.auth_code.empty()) {
      publish(SessionState::Failed, "SimNow/实盘需要先认证：缺少 --app-id 或 --auth-code", 0);
      return;  // 配置错误不重试，否则每 500ms 打一次柜台
    }
    CThostFtdcReqAuthenticateField req{};
    copy_field(req.BrokerID, sizeof(req.BrokerID), config.broker_id);
    copy_field(req.UserID, sizeof(req.UserID), config.investor_id);
    copy_field(req.UserProductInfo, sizeof(req.UserProductInfo), config.app_id);
    copy_field(req.AuthCode, sizeof(req.AuthCode), config.auth_code);
    copy_field(req.AppID, sizeof(req.AppID), config.app_id);
    const int id = next_request_id();
    auth_req_id_.store(id, std::memory_order_release);
    stage_deadline_ms_.store(steady_ms() + kSessionRequestTimeoutMs, std::memory_order_release);
    publish(SessionState::Authenticating, "客户端认证已发送", 0);
    if (api_->ReqAuthenticate(&req, id) != 0) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      need_auth_.store(true, std::memory_order_release);
      schedule_backoff();
    }
  }

  void send_login() noexcept {
    CThostFtdcReqUserLoginField req{};
    copy_field(req.BrokerID, sizeof(req.BrokerID), config.broker_id);
    copy_field(req.UserID, sizeof(req.UserID), config.investor_id);
    copy_field(req.Password, sizeof(req.Password), config.password);
    copy_field(req.UserProductInfo, sizeof(req.UserProductInfo), config.app_id);
    copy_field(req.InterfaceProductInfo, sizeof(req.InterfaceProductInfo), config.app_id);
    // 6.7.11 的认证码走 ReqAuthenticate，绝不能再塞进 ProtocolInfo。
    const int id = next_request_id();
    login_req_id_.store(id, std::memory_order_release);
    stage_deadline_ms_.store(steady_ms() + kSessionRequestTimeoutMs, std::memory_order_release);
    publish(SessionState::LoggingIn, "用户登录已发送", 0);
    if (api_->ReqUserLogin(&req, id) != 0) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      need_login_.store(true, std::memory_order_release);
      schedule_backoff();
    }
  }

  void send_settlement_confirm() noexcept {
    CThostFtdcSettlementInfoConfirmField req{};
    copy_field(req.BrokerID, sizeof(req.BrokerID), config.broker_id);
    copy_field(req.InvestorID, sizeof(req.InvestorID), config.investor_id);
    std::string trading_day;
    {
      std::lock_guard<std::mutex> lock(mu_);
      trading_day = trading_day_;
    }
    copy_field(req.ConfirmDate, sizeof(req.ConfirmDate), trading_day);
    const int id = next_request_id();
    settle_req_id_.store(id, std::memory_order_release);
    stage_deadline_ms_.store(steady_ms() + kSessionRequestTimeoutMs, std::memory_order_release);
    publish(SessionState::Confirming, "结算单确认已发送", 0);
    if (api_->ReqSettlementInfoConfirm(&req, id) != 0) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      need_settle_.store(true, std::memory_order_release);
      schedule_backoff();
    }
  }

  // ready/pending_queries 的修改与唤醒必须落在同一把锁内：否则
  // wait_until_ready/wait_queries_done 在 mu_ 下读 predicate、notify 却在锁外发，
  // 会出现"检查完还没睡、唤醒已经过去"的丢唤醒窗口（CI 偶发假超时）。
  void set_ready(bool value) noexcept {
    // 运行期守卫：ready 置位的瞬间，状态必须已经发布为 Ready。
    //
    // 埋点必须在这里，不能放在调用点。放在 on_settlement_confirm 里紧跟
    // publish(Ready) 之后是"恒真"的——那条检查只能证明"publish 刚刚执行过"，
    // 而它声称要抓的缺陷恰恰是"publish 被挪到后面"。挪到后面时，那条检查
    // 依然恒真，守卫等于不存在。
    //
    // 放进 set_ready：谁把 set_ready(true) 写在 publish 之前，这里就会看到
    // 旧状态（通常是 Confirming）并立刻留证，与调用点顺序无关。
    // 只有置位为 true 时才检查；断线/重连走 set_ready(false)，不该报违规。
    if (value) {
      QFT_ENSURE(state_.load(std::memory_order_acquire) == SessionState::Ready,
                 "ready_publish_order");
    }
    std::lock_guard<std::mutex> lock(mu_);
    ready_.store(value, std::memory_order_release);
    cv_.notify_all();
  }

  void begin_query() noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    pending_queries_.fetch_add(1, std::memory_order_release);
  }

  void finish_query() noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    // 错误路径与应答末包可能都走到这里；重复 finish 不得把计数减成负数，
    // 否则 wait_queries_done 会提前返回，读到还没到齐的半截快照。
    if (pending_queries_.load(std::memory_order_relaxed) > 0) {
      pending_queries_.fetch_sub(1, std::memory_order_release);
    }
    cv_.notify_all();
  }

  void reset_session_chain() noexcept {
    need_auth_.store(true, std::memory_order_release);
    need_login_.store(false, std::memory_order_release);
    need_settle_.store(false, std::memory_order_release);
    set_ready(false);
    stage_deadline_ms_.store(0, std::memory_order_release);
  }

  void schedule_backoff() noexcept {
    reconnect_attempts_.fetch_add(1, std::memory_order_relaxed);
    const int current = backoff_ms_.load(std::memory_order_relaxed);
    const int next = std::min(config.reconnect_max_ms > current ? config.reconnect_max_ms : current,
                              current * 2);
    backoff_ms_.store(next, std::memory_order_relaxed);
    retry_at_ms_.store(steady_ms() + current, std::memory_order_release);
    cv_.notify_all();
  }

  [[nodiscard]] int next_request_id() noexcept { return request_id_.fetch_add(1); }

  // ---- SPI 回调：只置标志/翻译回报，不调用任何 API 请求 ----
  void on_front_connected() noexcept {
    backoff_ms_.store(config.reconnect_base_ms > 0 ? config.reconnect_base_ms : 500,
                      std::memory_order_relaxed);
    front_connected_.store(true, std::memory_order_release);
    retry_at_ms_.store(0, std::memory_order_release);
    reset_session_chain();
    publish(SessionState::Connecting, "交易前置已连接，开始认证", 0);
  }

  void on_front_disconnected(int reason) noexcept {
    // CTP 6.7.x 前置由 SDK 自动重连（固定间隔），这里只撤销会话有效状态，
    // 不再二次 Init 或自建连接线程；重连后的认证/登录由状态机接手。
    front_connected_.store(false, std::memory_order_release);
    reset_session_chain();
    reconnect_attempts_.fetch_add(1, std::memory_order_relaxed);
    publish(SessionState::Disconnected, "交易前置断开，等待 SDK 重连", reason);
  }

  void on_authenticate(bool success, std::string_view message, int request_id) noexcept {
    if (request_id != auth_req_id_.load(std::memory_order_acquire)) return;  // 旧会话迟到应答
    if (!success) {
      reset_session_chain();
      schedule_backoff();
      publish(SessionState::Failed, "客户端认证失败：" + std::string{message}, 0);
      return;
    }
    stage_deadline_ms_.store(steady_ms() + kSessionRequestTimeoutMs, std::memory_order_release);
    need_login_.store(true, std::memory_order_release);
    publish(SessionState::LoggingIn, "客户端认证成功", 0);
    cv_.notify_all();
  }

  void on_login(bool success, std::string_view message, const CThostFtdcRspUserLoginField* login,
                int request_id) noexcept {
    if (request_id != login_req_id_.load(std::memory_order_acquire)) return;
    if (!success || login == nullptr) {
      // 不 reset_session_chain()/schedule_backoff()：密码错误、账号不活跃等
      // 柜台拒绝是永久失败，重发登录只会消耗"连续输错 N 次锁定"的余额。
      // 置永久失败并停发请求，让调用方拿到 Failed 后换凭据重启进程。
      auth_fatal_.store(true, std::memory_order_release);
      set_ready(false);
      publish(SessionState::Failed, "用户登录失败：" + std::string{message}, 0);
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mu_);
      trading_day_ = field_string(login->TradingDay);
      max_order_ref_.store(static_cast<std::uint64_t>(
                               std::strtoull(field_string(login->MaxOrderRef).c_str(), nullptr, 10)),
                           std::memory_order_release);
    }
    stage_deadline_ms_.store(steady_ms() + kSessionRequestTimeoutMs, std::memory_order_release);
    need_settle_.store(true, std::memory_order_release);
    publish(SessionState::Confirming, "登录成功，确认结算单", 0);
    cv_.notify_all();
  }

  void on_settlement_confirm(bool success, std::string_view message, int request_id) noexcept {
    if (request_id != settle_req_id_.load(std::memory_order_acquire)) return;
    if (!success) {
      reset_session_chain();
      schedule_backoff();
      publish(SessionState::Failed, "结算单确认失败：" + std::string{message}, 0);
      return;
    }
    // 这里顺序有讲究，注释集中放在语句之前（语句必须连成一段，变异测试才能整段替换）：
    //   1) 先发布状态、再置 ready：wait_until_ready 被唤醒后立刻读 state()，
    //      反过来就可能读到还没发布的旧状态，"会话就绪"断言会偶发失败；
    //   2) ready_publish_order 守卫不在这里，而在 set_ready() 内部——放在调用点
    //      会恒真（只能证明"publish 刚执行过"），恰恰抓不到"publish 被挪到后面"；
    //   3) 确定性调度点：状态已发布、ready 尚未置位。钩子可以在这里让等待线程
    //      跑一次并读 state()——顺序写反时这一步必然读到旧状态，问题从偶发变必现。
    publish(SessionState::Ready, "会话就绪", 0);
    fire_schedule_hook("publish_before_ready");
    set_ready(true);
    stage_deadline_ms_.store(0, std::memory_order_release);
    next_account_refresh_ms_.store(
        config.account_refresh_ms > 0 ? steady_ms() + config.account_refresh_ms : 0,
        std::memory_order_release);
  }

  void on_order(CThostFtdcOrderField* field) noexcept {
    if (field == nullptr) return;
    CtpOrderField out = to_order_field(*field);
    auto event = translator.translate_order(out);
    if (event) emit(out.order_ref, std::move(*event));
    (void)binding.rebind_from_report(out.order_ref, out.order_sys_id, out.front_id,
                                     out.session_id);
  }

  void on_trade(CThostFtdcTradeField* field) noexcept {
    if (field == nullptr) return;
    CtpTradeField out;
    out.order_ref = field_string(field->OrderRef);
    out.order_sys_id = field_string(field->OrderSysID);
    out.trade_id = field_string(field->TradeID);
    out.instrument = field_string(field->InstrumentID);
    out.exchange_id = field_string(field->ExchangeID);
    out.direction = char_field(field->Direction);
    out.offset_flag = char_field(field->OffsetFlag);
    out.hedge_flag = char_field(field->HedgeFlag);
    out.price = field->Price;
    out.volume = field->Volume;  // 增量成交，TradeID 去重
    out.trading_day = field_string(field->TradingDay);
    out.trade_time = field_string(field->TradeTime);
    out.sequence_no = field->SequenceNo;
    auto event = translator.translate_trade(out);
    if (event) emit(out.order_ref, std::move(*event));
  }

  void on_query_order(CThostFtdcOrderField* field, CThostFtdcRspInfoField* info, int request_id,
                      bool is_last) noexcept {
    if (request_id != orders_query_id_.load(std::memory_order_acquire)) return;
    if (rsp_failed(info)) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      publish_log("查单失败：" + gbk_to_utf8(info->ErrorMsg));
    }
    if (field != nullptr) {
      CtpOrderField out = to_order_field(*field);
      {
        std::lock_guard<std::mutex> lock(query_mu_);
        queried_orders_.push_back(out);
      }
      (void)binding.rebind_from_report(out.order_ref, out.order_sys_id, out.front_id,
                                       out.session_id);
      qft::domain::QueryEvent query;
      query.confirmed = confirmed_status(*field);
      query.cumulative_qty = qft::domain::Qty{field->VolumeTraded};
      // 不把委托价当成交价，避免污染均价。
      query.price = qft::domain::Price{};
      emit(out.order_ref, std::move(query));
    }
    if (is_last) finish_query();
  }

  void on_query_trade(CThostFtdcTradeField* field, CThostFtdcRspInfoField* info, int request_id,
                      bool is_last) noexcept {
    if (request_id != trades_query_id_.load(std::memory_order_acquire)) return;
    if (rsp_failed(info)) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      publish_log("查成交失败：" + gbk_to_utf8(info->ErrorMsg));
    }
    if (field != nullptr) {
      CtpTradeField fake{};
      fake.order_ref = field_string(field->OrderRef);
      fake.order_sys_id = field_string(field->OrderSysID);
      fake.trade_id = field_string(field->TradeID);
      fake.instrument = field_string(field->InstrumentID);
      fake.exchange_id = field_string(field->ExchangeID);
      fake.direction = char_field(field->Direction);
      fake.offset_flag = char_field(field->OffsetFlag);
      fake.hedge_flag = char_field(field->HedgeFlag);
      fake.price = field->Price;
      fake.volume = field->Volume;
      fake.trading_day = field_string(field->TradingDay);
      fake.trade_time = field_string(field->TradeTime);
      fake.sequence_no = field->SequenceNo;
      {
        // 保留柜台的原始成交行：结算对账与日报要用它（成交笔数、成交额、成交价）。
        std::lock_guard<std::mutex> lock(query_mu_);
        queried_trades_.push_back(fake);
      }
      auto event = translator.translate_trade(fake);
      if (event) emit(fake.order_ref, std::move(*event));
    }
    if (is_last) finish_query();
  }

  void on_query_account(CThostFtdcTradingAccountField* field, CThostFtdcRspInfoField* info,
                        int request_id, bool is_last) noexcept {
    if (request_id != account_query_id_.load(std::memory_order_acquire)) return;
    const bool failed = rsp_failed(info);
    if (failed) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      publish_log("查资金失败：" + gbk_to_utf8(info->ErrorMsg));
    }
    if (!failed && field != nullptr) {
      // 用 ExchangeMargin 之外的 CurrMargin：它是本账户当前实际占用的保证金。
      std::lock_guard<std::mutex> lock(account_mu_);
      account_snap_.equity_raw = money_to_raw(field->Balance);
      account_snap_.available_raw = money_to_raw(field->Available);
      account_snap_.margin_used_raw = money_to_raw(field->CurrMargin);
      account_snap_.account_valid = true;
      account_snap_.account_error = 0;
    } else if (failed) {
      std::lock_guard<std::mutex> lock(account_mu_);
      account_snap_.account_valid = false;
      account_snap_.account_error = info == nullptr ? -1 : info->ErrorID;
    }
    if (is_last) finish_account_query();
  }

  void on_query_position(CThostFtdcInvestorPositionField* field, CThostFtdcRspInfoField* info,
                         int request_id, bool is_last) noexcept {
    if (request_id != positions_query_id_.load(std::memory_order_acquire)) return;
    const bool failed = rsp_failed(info);
    if (failed) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      publish_log("查持仓失败：" + gbk_to_utf8(info->ErrorMsg));
    }
    {
      std::lock_guard<std::mutex> lock(account_mu_);
      // 按查询 id 整表重建：每个 id 只清一次，且只在它自己的首包清。
      // 旧查询的迟到回报已被上面的 id 比较丢弃，不会混进本轮；也不在
      // 发请求时清，避免并发读者在首包到达前看到一份空持仓。
      if (positions_accumulated_for_id_ != request_id) {
        account_snap_.positions.clear();
        positions_accumulated_for_id_ = request_id;
      }
      if (!failed && field != nullptr) {
        const std::string instrument = field_string(field->InstrumentID);
        // PosiDirection: '1'=净, '2'=多, '3'=空；只统计多头持仓手数（净=正、空=负）。
        const char direction = field->PosiDirection;
        std::int64_t signed_qty = field->Position;
        if (direction == '3') signed_qty = -signed_qty;
        if (!instrument.empty()) account_snap_.positions[instrument] += signed_qty;
      }
      if (is_last) {
        account_snap_.positions_valid = !failed;
        account_snap_.positions_error = failed ? (info == nullptr ? -1 : info->ErrorID) : 0;
      }
    }
    if (is_last) finish_account_query();
  }

  void send_account_query() noexcept {
    CThostFtdcQryTradingAccountField field{};
    copy_field(field.BrokerID, sizeof(field.BrokerID), config.broker_id);
    copy_field(field.InvestorID, sizeof(field.InvestorID), config.investor_id);
    const int id = next_request_id();
    account_query_id_.store(id, std::memory_order_release);
    begin_account_query();
    if (api_->ReqQryTradingAccount(&field, id) != 0) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      {
        std::lock_guard<std::mutex> lock(account_mu_);
        account_snap_.account_valid = false;
      }
      finish_account_query();
    }
  }

  void send_positions_query() noexcept {
    CThostFtdcQryInvestorPositionField field{};
    copy_field(field.BrokerID, sizeof(field.BrokerID), config.broker_id);
    copy_field(field.InvestorID, sizeof(field.InvestorID), config.investor_id);
    const int id = next_request_id();
    positions_query_id_.store(id, std::memory_order_release);
    begin_account_query();
    if (api_->ReqQryInvestorPosition(&field, id) != 0) {
      request_errors_.fetch_add(1, std::memory_order_relaxed);
      {
        std::lock_guard<std::mutex> lock(account_mu_);
        account_snap_.positions_valid = false;
      }
      finish_account_query();
    }
  }

  void begin_account_query() noexcept {
    account_queries_inflight_.fetch_add(1, std::memory_order_release);
    begin_query();
  }

  void finish_account_query() noexcept {
    const int remaining = account_queries_inflight_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining <= 0) account_queries_inflight_.store(0, std::memory_order_release);
    finish_query();
  }

  void on_order_action_reject(std::string_view order_ref, std::string_view message,
                              int request_id) noexcept {
    // 同一个撤销请求可能同时收到 OnRspOrderAction 错误与 OnErrRtnOrderAction。
    // 按 request_id 去重：一次柜台拒绝只记一次，重试的新 request_id 才另记一次。
    int counted = last_counted_cancel_reject_id_.load(std::memory_order_relaxed);
    if (request_id >= 0 && request_id > counted &&
        last_counted_cancel_reject_id_.compare_exchange_strong(
            counted, request_id, std::memory_order_acq_rel, std::memory_order_relaxed)) {
      cancel_rejects_.fetch_add(1, std::memory_order_relaxed);
    }
    if (request_id >= 0 && request_id == cancel_req_id_.load(std::memory_order_acquire)) {
      cancel_ack_result_.store(0, std::memory_order_release);  // false = 被拒
      cancel_ack_seen_.store(true, std::memory_order_release);
      std::lock_guard<std::mutex> lock(mu_);
      cv_.notify_all();
    }
    publish_log("撤单被拒 order_ref=" + std::string{order_ref} + " " + std::string{message});
  }

  void on_order_action_ack(int request_id) noexcept {
    if (request_id < 0 || request_id != cancel_req_id_.load(std::memory_order_acquire)) return;
    cancel_ack_result_.store(1, std::memory_order_release);  // true = 柜台接受
    cancel_ack_seen_.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mu_);
    cv_.notify_all();
  }

  CtpOrderField to_order_field(const CThostFtdcOrderField& field) const {
    CtpOrderField out;
    out.order_ref = field_string(field.OrderRef);
    out.order_sys_id = field_string(field.OrderSysID);
    out.instrument = field_string(field.InstrumentID);
    out.exchange_id = field_string(field.ExchangeID);
    out.direction = char_field(field.Direction);
    out.offset_flag = field_string(field.CombOffsetFlag);
    out.hedge_flag = field_string(field.CombHedgeFlag);
    out.order_status = char_field(field.OrderStatus);
    out.order_submit_status = char_field(field.OrderSubmitStatus);
    out.volume_total_original = field.VolumeTotalOriginal;
    out.volume_traded = field.VolumeTraded;  // 累计量，不是增量
    out.volume_total = field.VolumeTotal;
    out.limit_price = field.LimitPrice;
    out.status_msg = gbk_to_utf8(field.StatusMsg);
    out.trading_day = field_string(field.TradingDay);
    out.front_id = field.FrontID;
    out.session_id = field.SessionID;
    return out;
  }

  void emit(const std::string& order_ref, OrderEventData data) {
    // 回报可能来自多个 SDK 线程；串行化 sink 调用，上层分配 event_seq 才不会撞号。
    std::lock_guard<std::mutex> lock(report_mu_);
    const auto entry = binding.find_by_ref(order_ref);
    if (!entry || !sink) return;  // 未绑定的回报不进 OMS
    if (changes_account(data)) request_account_refresh();
    sink(Report{entry->local_id, std::move(data)});
  }

  void emit_insert_reject(const char* order_ref, int error_id, std::string message) {
    const std::string ref = order_ref == nullptr ? std::string{} : std::string{order_ref};
    const std::string key = ref + "|" + std::to_string(error_id);
    std::lock_guard<std::mutex> lock(report_mu_);
    if (!seen_insert_rejects_.insert(key).second) return;  // 同错误重复回显不重复拒单
    // 有界去重：长期运行不能让脏回显无限增长。
    if (seen_insert_rejects_.size() > kMaxRejectKeys) {
      seen_insert_rejects_.erase(reject_keys_.front());
      reject_keys_.pop_front();
    }
    reject_keys_.push_back(key);
    if (message.empty()) message = "CTP 报单错误 " + std::to_string(error_id);
    const auto entry = binding.find_by_ref(ref);
    if (!entry || !sink) return;
    request_account_refresh();  // 拒单也是终态，风控下一次读到的必须是刷新后的快照
    sink(Report{entry->local_id, OrderEventData{qft::domain::RejectEvent{std::move(message)}}});
  }

  struct StatusSnapshot {
    SessionState state{SessionState::Disconnected};
    std::string message;
    int reason{0};
    std::uint64_t attempt{0};
    StatusSink sink;
  };

  void publish(SessionState state, std::string message, int reason) noexcept {
    StatusSnapshot snapshot;
    {
      std::lock_guard<std::mutex> lock(mu_);
      state_.store(state, std::memory_order_release);
      snapshot.state = state;
      snapshot.message = std::move(message);
      snapshot.reason = reason;
      snapshot.attempt = reconnect_attempts_.load(std::memory_order_relaxed);
      snapshot.sink = status_sink;
      cv_.notify_all();  // 状态与唤醒同一把锁
    }
    deliver(std::move(snapshot));
  }

  // 查询/撤单失败只告警，不改变会话状态（Ready 仍然成立）。
  void publish_log(std::string message) noexcept {
    StatusSnapshot snapshot;
    {
      std::lock_guard<std::mutex> lock(mu_);
      snapshot.state = state_.load(std::memory_order_acquire);
      snapshot.message = std::move(message);
      snapshot.attempt = reconnect_attempts_.load(std::memory_order_relaxed);
      snapshot.sink = status_sink;
    }
    deliver(std::move(snapshot));
  }

  static void deliver(StatusSnapshot snapshot) noexcept {
    if (snapshot.sink) {
      snapshot.sink(SessionStatus{snapshot.state, snapshot.message, snapshot.reason,
                                  snapshot.attempt});
    }
  }

  class Spi final : public CThostFtdcTraderSpi {
   public:
    explicit Spi(Impl& owner) noexcept : owner_(owner) {}

    void OnFrontConnected() override { owner_.on_front_connected(); }
    void OnFrontDisconnected(int reason) override { owner_.on_front_disconnected(reason); }

    void OnRspAuthenticate(CThostFtdcRspAuthenticateField*, CThostFtdcRspInfoField* info, int id,
                           bool) override {
      const std::string message = rsp_failed(info) ? gbk_to_utf8(info->ErrorMsg) : std::string{};
      owner_.on_authenticate(!rsp_failed(info), message, id);
    }

    void OnRspUserLogin(CThostFtdcRspUserLoginField* login, CThostFtdcRspInfoField* info, int id,
                        bool) override {
      const std::string message = rsp_failed(info) ? gbk_to_utf8(info->ErrorMsg) : std::string{};
      owner_.on_login(!rsp_failed(info), message, login, id);
    }

    void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*,
                                    CThostFtdcRspInfoField* info, int id, bool) override {
      const std::string message = rsp_failed(info) ? gbk_to_utf8(info->ErrorMsg) : std::string{};
      owner_.on_settlement_confirm(!rsp_failed(info), message, id);
    }

    void OnRspOrderInsert(CThostFtdcInputOrderField* input, CThostFtdcRspInfoField* info, int,
                          bool) override {
      if (input == nullptr || !rsp_failed(info)) return;
      owner_.emit_insert_reject(input->OrderRef, info->ErrorID, gbk_to_utf8(info->ErrorMsg));
    }

    void OnErrRtnOrderInsert(CThostFtdcInputOrderField* input, CThostFtdcRspInfoField* info) override {
      if (input == nullptr) return;
      owner_.emit_insert_reject(input->OrderRef, info == nullptr ? -1 : info->ErrorID,
                                info == nullptr ? std::string{"报单被柜台拒绝"}
                                                : gbk_to_utf8(info->ErrorMsg));
    }

    void OnRtnOrder(CThostFtdcOrderField* field) override { owner_.on_order(field); }
    void OnRtnTrade(CThostFtdcTradeField* field) override { owner_.on_trade(field); }

    void OnRspQryOrder(CThostFtdcOrderField* field, CThostFtdcRspInfoField* info, int id,
                       bool is_last) override {
      owner_.on_query_order(field, info, id, is_last);
    }

    void OnRspQryTrade(CThostFtdcTradeField* field, CThostFtdcRspInfoField* info, int id,
                       bool is_last) override {
      owner_.on_query_trade(field, info, id, is_last);
    }

    void OnRspQryTradingAccount(CThostFtdcTradingAccountField* field, CThostFtdcRspInfoField* info,
                                int id, bool is_last) override {
      owner_.on_query_account(field, info, id, is_last);
    }

    void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField* field,
                                  CThostFtdcRspInfoField* info, int id, bool is_last) override {
      owner_.on_query_position(field, info, id, is_last);
    }

    void OnRspOrderAction(CThostFtdcInputOrderActionField* action, CThostFtdcRspInfoField* info,
                          int id, bool) override {
      if (!rsp_failed(info)) {
        owner_.on_order_action_ack(id);
        return;
      }
      owner_.on_order_action_reject(action == nullptr ? "" : field_string(action->OrderRef),
                                    gbk_to_utf8(info->ErrorMsg), id);
    }

    void OnErrRtnOrderAction(CThostFtdcOrderActionField* action, CThostFtdcRspInfoField* info) override {
      owner_.on_order_action_reject(action == nullptr ? "" : field_string(action->OrderRef),
                                    info == nullptr ? "撤单失败" : gbk_to_utf8(info->ErrorMsg),
                                    owner_.cancel_req_id_.load(std::memory_order_acquire));
    }

    void OnRspError(CThostFtdcRspInfoField* info, int, bool) override {
      if (rsp_failed(info)) {
        owner_.request_errors_.fetch_add(1, std::memory_order_relaxed);
      }
    }

   private:
    Impl& owner_;
  };

  TraderConfig config;
  qft::trade_ctp::OrderBinding& binding;
  ReportSink sink;
  StatusSink status_sink;
  qft::trade_ctp::ReportTranslator translator;
  Spi spi{*this};
  CThostFtdcTraderApi* api_{nullptr};
  std::string front_;

  std::atomic<SessionState> state_{SessionState::Disconnected};
  std::atomic<bool> front_connected_{false};
  std::atomic<bool> ready_{false};
  std::atomic<bool> stopping_{false};
  std::atomic<bool> started_{false};
  std::atomic<bool> need_auth_{false};
  std::atomic<bool> need_login_{false};
  std::atomic<bool> need_settle_{false};
  std::atomic<bool> auth_fatal_{false};  // 凭证/权限类永久失败，进程内不再重试
  std::atomic<int> auth_req_id_{-1};
  std::atomic<int> login_req_id_{-1};
  std::atomic<int> settle_req_id_{-1};
  std::atomic<int> request_id_{1};
  std::atomic<std::int64_t> stage_deadline_ms_{0};
  std::atomic<std::int64_t> retry_at_ms_{0};
  std::atomic<int> backoff_ms_{500};
  std::atomic<int> cancel_req_id_{-1};
  std::atomic<int> cancel_ack_result_{0};
  std::atomic<bool> cancel_ack_seen_{false};
  std::atomic<std::uint64_t> reconnect_attempts_{0};
  std::atomic<std::uint64_t> request_errors_{0};
  std::atomic<std::uint64_t> cancel_rejects_{0};
  std::atomic<int> last_counted_cancel_reject_id_{-1};
  std::atomic<int> pending_queries_{0};
  std::atomic<int> orders_query_id_{-1};
  std::atomic<int> trades_query_id_{-1};
  std::atomic<int> account_query_id_{-1};
  std::atomic<int> positions_query_id_{-1};
  std::atomic<int> account_queries_inflight_{0};
  std::atomic<bool> account_refresh_due_{false};
  std::atomic<std::int64_t> next_account_refresh_ms_{0};

  std::mutex mu_;
  std::mutex report_mu_;
  std::mutex account_mu_;
  std::mutex query_mu_;
  // 已经为哪一轮持仓查询做过整表清空；由 account_mu_ 保护。
  std::int64_t positions_accumulated_for_id_{-1};
  std::condition_variable cv_;
  std::thread worker_;
  std::string trading_day_;
  std::atomic<std::uint64_t> max_order_ref_{0};
  std::set<std::string> seen_insert_rejects_;
  std::deque<std::string> reject_keys_;
  std::vector<CtpOrderField> queried_orders_;
  std::vector<CtpTradeField> queried_trades_;
  AccountSnapshotData account_snap_;
};

TraderSdkAdapter::TraderSdkAdapter(TraderConfig config, qft::trade_ctp::OrderBinding& binding,
                                   ReportSink sink, StatusSink status_sink)
    : impl_(std::make_unique<Impl>(std::move(config), binding, std::move(sink),
                                   std::move(status_sink))) {}

TraderSdkAdapter::~TraderSdkAdapter() = default;

void TraderSdkAdapter::set_schedule_hook(ScheduleHook hook, void* context) noexcept {
  // 先发布 context 再发布 hook：钩子被看到时 context 一定已经就位。
  g_schedule_context.store(context, std::memory_order_release);
  g_schedule_hook.store(hook, std::memory_order_release);
}

bool TraderSdkAdapter::start(int timeout_ms) {
  if (impl_ == nullptr || impl_->api_ == nullptr || impl_->started_.exchange(true)) return false;
  impl_->publish(SessionState::Connecting, "交易 API 已 Init，等待前置连接", 0);
  impl_->worker_ = std::thread([this] { impl_->session_loop(); });
  impl_->api_->Init();
  return wait_until_ready(timeout_ms);
}

int TraderSdkAdapter::submit(const CtpInputOrder& input) {
  if (impl_ == nullptr || impl_->api_ == nullptr || input.order_ref.empty() ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcInputOrderField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), input.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), input.investor_id);
  copy_field(field.UserID, sizeof(field.UserID), input.user_id);
  copy_field(field.OrderRef, sizeof(field.OrderRef), input.order_ref);
  copy_field(field.InstrumentID, sizeof(field.InstrumentID), input.instrument);
  copy_field(field.ExchangeID, sizeof(field.ExchangeID), input.exchange_id);
  set_char(field.OrderPriceType, input.order_price_type);
  set_char(field.Direction, input.direction);
  copy_field(field.CombOffsetFlag, sizeof(field.CombOffsetFlag), input.comb_offset_flag);
  copy_field(field.CombHedgeFlag, sizeof(field.CombHedgeFlag), input.comb_hedge_flag);
  set_char(field.TimeCondition, input.time_condition);
  set_char(field.VolumeCondition, input.volume_condition);
  set_char(field.ContingentCondition, input.contingent_condition);
  set_char(field.ForceCloseReason, input.force_close_reason);
  field.LimitPrice = input.limit_price;
  field.StopPrice = input.stop_price;
  field.VolumeTotalOriginal = input.volume_total_original;
  field.MinVolume = input.min_volume;
  field.IsAutoSuspend = input.is_auto_suspend ? 1 : 0;
  field.UserForceClose = input.user_force_close ? 1 : 0;
  const int request_id = impl_->next_request_id();
  if (impl_->api_->ReqOrderInsert(&field, request_id) != 0) {
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return request_id;
}

int TraderSdkAdapter::cancel(const CancelRequest& request) {
  if (impl_ == nullptr || impl_->api_ == nullptr || request.order_ref.empty() ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcInputOrderActionField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), impl_->config.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), impl_->config.investor_id);
  copy_field(field.UserID, sizeof(field.UserID),
             request.user_id.empty() ? impl_->config.investor_id : request.user_id);
  copy_field(field.OrderRef, sizeof(field.OrderRef), request.order_ref);
  copy_field(field.OrderSysID, sizeof(field.OrderSysID), request.order_sys_id);
  copy_field(field.ExchangeID, sizeof(field.ExchangeID), request.exchange_id);
  copy_field(field.InstrumentID, sizeof(field.InstrumentID), request.instrument);
  field.FrontID = static_cast<TThostFtdcFrontIDType>(request.front_id);
  field.SessionID = static_cast<TThostFtdcSessionIDType>(request.session_id);
  set_char(field.ActionFlag, qft::trade_ctp::ctp_const::kActionDelete);
  const int request_id = impl_->next_request_id();
  impl_->cancel_req_id_.store(request_id, std::memory_order_release);
  impl_->cancel_ack_result_.store(0, std::memory_order_release);
  impl_->cancel_ack_seen_.store(false, std::memory_order_release);
  if (impl_->api_->ReqOrderAction(&field, request_id) != 0) {
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return request_id;
}

int TraderSdkAdapter::query_orders() {
  if (impl_ == nullptr || impl_->api_ == nullptr ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcQryOrderField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), impl_->config.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), impl_->config.investor_id);
  const int id = impl_->next_request_id();
  impl_->orders_query_id_.store(id, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(impl_->query_mu_);
    impl_->queried_orders_.clear();
  }
  impl_->begin_query();
  if (impl_->api_->ReqQryOrder(&field, id) != 0) {
    impl_->finish_query();
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return id;
}

int TraderSdkAdapter::query_trades() {
  if (impl_ == nullptr || impl_->api_ == nullptr ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcQryTradeField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), impl_->config.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), impl_->config.investor_id);
  const int id = impl_->next_request_id();
  impl_->trades_query_id_.store(id, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(impl_->query_mu_);
    impl_->queried_trades_.clear();
  }
  impl_->begin_query();
  if (impl_->api_->ReqQryTrade(&field, id) != 0) {
    impl_->finish_query();
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return id;
}

int TraderSdkAdapter::query_account() {
  if (impl_ == nullptr || impl_->api_ == nullptr ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcQryTradingAccountField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), impl_->config.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), impl_->config.investor_id);
  const int id = impl_->next_request_id();
  impl_->account_query_id_.store(id, std::memory_order_release);
  impl_->begin_account_query();
  if (impl_->api_->ReqQryTradingAccount(&field, id) != 0) {
    impl_->finish_account_query();
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return id;
}

int TraderSdkAdapter::query_positions() {
  if (impl_ == nullptr || impl_->api_ == nullptr ||
      !impl_->ready_.load(std::memory_order_acquire)) {
    return -1;
  }
  CThostFtdcQryInvestorPositionField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), impl_->config.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), impl_->config.investor_id);
  const int id = impl_->next_request_id();
  impl_->positions_query_id_.store(id, std::memory_order_release);
  impl_->begin_account_query();
  if (impl_->api_->ReqQryInvestorPosition(&field, id) != 0) {
    impl_->finish_account_query();
    impl_->request_errors_.fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  return id;
}

void TraderSdkAdapter::request_account_refresh() noexcept {
  if (impl_ != nullptr) impl_->request_account_refresh();
}

AccountSnapshotData TraderSdkAdapter::account_snapshot() const {
  if (impl_ == nullptr) return {};
  std::lock_guard<std::mutex> lock(impl_->account_mu_);
  return impl_->account_snap_;
}

CancelAckResult TraderSdkAdapter::wait_cancel_ack(int timeout_ms) {
  if (impl_ == nullptr) return CancelAckResult::Timeout;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::unique_lock<std::mutex> lock(impl_->mu_);
  if (!impl_->cv_.wait_until(lock, deadline, [this] {
        return impl_->cancel_ack_seen_.load(std::memory_order_acquire);
      })) {
    return CancelAckResult::Timeout;
  }
  return impl_->cancel_ack_result_.load(std::memory_order_acquire) != 0
             ? CancelAckResult::Accepted
             : CancelAckResult::Rejected;
}

std::vector<qft::trade_ctp::CtpOrderField> TraderSdkAdapter::queried_orders() const {
  if (impl_ == nullptr) return {};
  std::lock_guard<std::mutex> lock(impl_->query_mu_);
  return impl_->queried_orders_;
}

std::vector<qft::trade_ctp::CtpTradeField> TraderSdkAdapter::queried_trades() const {
  if (impl_ == nullptr) return {};
  std::lock_guard<std::mutex> lock(impl_->query_mu_);
  return impl_->queried_trades_;
}

std::uint64_t TraderSdkAdapter::cancel_rejects() const noexcept {
  return impl_ == nullptr ? 0 : impl_->cancel_rejects_.load(std::memory_order_relaxed);
}

bool TraderSdkAdapter::wait_queries_done(int timeout_ms) {
  if (impl_ == nullptr) return false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::unique_lock<std::mutex> lock(impl_->mu_);
  return impl_->cv_.wait_until(lock, deadline, [this] {
    return impl_->pending_queries_.load(std::memory_order_acquire) == 0;
  });
}

bool TraderSdkAdapter::wait_until_ready(int timeout_ms) {
  if (impl_ == nullptr) return false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::unique_lock<std::mutex> lock(impl_->mu_);
  return impl_->cv_.wait_until(lock, deadline, [this] {
    return impl_->ready_.load(std::memory_order_acquire);
  });
}

bool TraderSdkAdapter::logged_in() const noexcept {
  return impl_ != nullptr && impl_->ready_.load(std::memory_order_acquire);
}

SessionState TraderSdkAdapter::state() const noexcept {
  return impl_ == nullptr ? SessionState::Disconnected
                          : impl_->state_.load(std::memory_order_acquire);
}

std::string TraderSdkAdapter::trading_day() const {
  if (impl_ == nullptr) return {};
  std::lock_guard<std::mutex> lock(impl_->mu_);
  return impl_->trading_day_;
}

std::uint64_t TraderSdkAdapter::max_order_ref() const noexcept {
  return impl_ == nullptr ? 0 : impl_->max_order_ref_.load(std::memory_order_relaxed);
}

std::uint64_t TraderSdkAdapter::reconnect_attempts() const noexcept {
  return impl_ == nullptr ? 0 : impl_->reconnect_attempts_.load(std::memory_order_relaxed);
}

std::uint64_t TraderSdkAdapter::request_errors() const noexcept {
  return impl_ == nullptr ? 0 : impl_->request_errors_.load(std::memory_order_relaxed);
}

}  // namespace qft::trade_ctp_sdk
