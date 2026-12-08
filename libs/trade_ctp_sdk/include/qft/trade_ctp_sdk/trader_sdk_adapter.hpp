#pragma once

#include <qft/domain/order_event.hpp>
#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/order_binding.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// CTP 交易 SDK 会话层：只负责 ThostTraderApi 生命周期、认证/登录/结算确认、
// 撤单与查单请求、报文字段搬运和回调翻译。状态机与业务决策都不在这里（ADR-030）。
//
// 仅在 QFT_BUILD_TRADE_CTP_SDK=ON 且本机存在 CTP 交易 API（或 CI 桩）时构建；
// 核心翻译层 qft_trade_ctp 不依赖本目标。
namespace qft::trade_ctp_sdk {

struct TraderConfig {
  std::string front_address;  // tcp://host:port
  std::string flow_path;      // CTP 流文件目录
  std::string broker_id;
  std::string investor_id;
  std::string password;
  std::string app_id;
  std::string auth_code;
  // 认证/登录失败后的重登录退避；CTP 前置的 TCP 重连由 SDK 自己完成，
  // 这里退避的是"重连成功后的重新认证链"，不在回调里二次 Init。
  int reconnect_base_ms{500};
  int reconnect_max_ms{10000};
  // >0 时工作线程按此间隔重发资金/持仓查询；0 表示只查一次（由调用方显式触发）。
  // 风控必须读柜台真快照，周期刷新让长时间挂机时权益不会停留在登录那一刻。
  int account_refresh_ms{0};
  // 成交/撤单/拒单等事件触发刷新时的合并窗口：窗口内多次事件只查一次。
  int account_refresh_throttle_ms{200};
};

// 柜台账户快照的原始搬运结果：金额一律 1e-8 定点 raw，合约代码保持交易所原样，
// 不在 SDK 层做 InstrumentId 映射（那是业务层职责，SDK 只认交易所字符串）。
// 任一查询收到非零 ErrorID 或从未应答，valid 为 false，调用方必须拒单而不是用 0 兜底。
struct AccountSnapshotData {
  std::int64_t equity_raw{0};       // CThostFtdcTradingAccountField::Balance
  std::int64_t available_raw{0};    // ::Available
  std::int64_t margin_used_raw{0};  // ::CurrMargin
  std::map<std::string, std::int64_t> positions{};  // InstrumentID -> 净持仓（多正空负）
  bool account_valid{false};
  bool positions_valid{false};
  int account_error{0};
  int positions_error{0};

  [[nodiscard]] bool valid() const noexcept { return account_valid && positions_valid; }
};

// ready 只在 OnRspSettlementInfoConfirm 成功之后置位。
enum class SessionState {
  Disconnected,
  Connecting,
  Authenticating,
  LoggingIn,
  Confirming,
  Ready,
  Failed,
};

[[nodiscard]] const char* session_state_name(SessionState state) noexcept;

struct SessionStatus {
  SessionState state{SessionState::Disconnected};
  std::string message;
  int reason{0};           // OnFrontDisconnected 的原始原因码
  std::uint64_t attempt{0};  // 重登录尝试次数
};
using StatusSink = std::function<void(const SessionStatus&)>;

// 回报 = (本地 OrderId, 领域事件数据)；event_seq 由上层 OMS 统一分配。
using Report = std::pair<qft::domain::OrderId, qft::domain::OrderEventData>;
using ReportSink = std::function<void(const Report&)>;

struct CancelRequest {
  std::string order_ref;
  std::string order_sys_id;
  std::string exchange_id;
  std::string instrument;
  std::string user_id;
  std::int64_t front_id{0};
  std::int64_t session_id{0};
};

enum class CancelAckResult : std::uint8_t { Timeout, Accepted, Rejected };

// 确定性调度注入点：只在测试里注册回调，用来把"谁先跑"从概率变成必然。
//
// 为什么需要它：像"先发布状态、再置 ready"这类顺序约束，靠"跑 500 次没挂"
// 无法证明——"500 次不挂"在概率上区分不了"真修好了"和"窗口变窄了"。
// 注册一个回调在临界窗口里让等待线程跑一次，问题就从偶发变成 100% 复现。
//
// 生产路径上这个指针恒为空，多一次原子读；不注册就没有任何行为变化。
// 回调在适配器自己的工作线程上被调用，因此它必须短、且不得阻塞等待自己。
using ScheduleHook = void (*)(const char* point, void* context);

class TraderSdkAdapter final {
 public:
  TraderSdkAdapter(TraderConfig config, qft::trade_ctp::OrderBinding& binding, ReportSink sink,
                   StatusSink status_sink = {});
  ~TraderSdkAdapter();
  TraderSdkAdapter(const TraderSdkAdapter&) = delete;
  TraderSdkAdapter& operator=(const TraderSdkAdapter&) = delete;

  // 注册调度钩子；传 nullptr 取消注册。point 形如 "publish_before_ready"。
  // 进程级全局（一个测试进程里通常只有一个适配器在跑）。
  static void set_schedule_hook(ScheduleHook hook, void* context) noexcept;

  // 只调用 Init()：认证请求必须由 OnFrontConnected 之后的工作线程发起。
  // start 在 timeout_ms 内等待完整会话就绪，超时返回 false（不是"登录中"）。
  [[nodiscard]] bool start(int timeout_ms = 5000);

  [[nodiscard]] int submit(const qft::trade_ctp::CtpInputOrder& input);
  [[nodiscard]] int cancel(const CancelRequest& request);
  [[nodiscard]] int query_orders();
  [[nodiscard]] int query_trades();
  [[nodiscard]] int query_account();
  [[nodiscard]] int query_positions();

  // 查询类请求最后一个应答到达才返回 true；未发出查询时返回 false。
  [[nodiscard]] bool wait_queries_done(int timeout_ms = 5000);
  // 成交/撤单/拒单后由 OMS 调用：工作线程在节流窗口内合并成一次资金+持仓刷新。
  // 只置原子标志，不在 SPI 回调里重入 CTP API。
  void request_account_refresh() noexcept;
  // 柜台账户快照，加锁取最新副本。周期/事件刷新由工作线程写入，读侧无需额外同步。
  [[nodiscard]] AccountSnapshotData account_snapshot() const;
  // 撤单请求是否被柜台应答接受；失败应答也算"已应答"，由调用方决定是否重试。
  [[nodiscard]] CancelAckResult wait_cancel_ack(int timeout_ms = 3000);
  // 最近一次 ReqQryOrder 回吐的原始报单（用于本地在途/柜台无单的反向对账）。
  [[nodiscard]] std::vector<qft::trade_ctp::CtpOrderField> queried_orders() const;
  // 最近一次 ReqQryTrade 回吐的原始成交行（结算对账与日报的成交笔数/成交额）。
  [[nodiscard]] std::vector<qft::trade_ctp::CtpTradeField> queried_trades() const;
  [[nodiscard]] std::uint64_t cancel_rejects() const noexcept;

  [[nodiscard]] bool wait_until_ready(int timeout_ms = 5000);
  [[nodiscard]] bool logged_in() const noexcept;  // 等价于 state()==Ready
  [[nodiscard]] SessionState state() const noexcept;
  [[nodiscard]] std::string trading_day() const;  // OnRspUserLogin 写入，加锁读取
  [[nodiscard]] std::uint64_t max_order_ref() const noexcept;
  [[nodiscard]] std::uint64_t reconnect_attempts() const noexcept;
  [[nodiscard]] std::uint64_t request_errors() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace qft::trade_ctp_sdk
