#pragma once

#include <qft/domain/order_event.hpp>
#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/order_binding.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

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

class TraderSdkAdapter final {
 public:
  TraderSdkAdapter(TraderConfig config, qft::trade_ctp::OrderBinding& binding, ReportSink sink,
                   StatusSink status_sink = {});
  ~TraderSdkAdapter();
  TraderSdkAdapter(const TraderSdkAdapter&) = delete;
  TraderSdkAdapter& operator=(const TraderSdkAdapter&) = delete;

  // 只调用 Init()：认证请求必须由 OnFrontConnected 之后的工作线程发起。
  // start 在 timeout_ms 内等待完整会话就绪，超时返回 false（不是"登录中"）。
  [[nodiscard]] bool start(int timeout_ms = 5000);

  [[nodiscard]] int submit(const qft::trade_ctp::CtpInputOrder& input);
  [[nodiscard]] int cancel(const CancelRequest& request);
  [[nodiscard]] int query_orders();
  [[nodiscard]] int query_trades();

  // 查询类请求最后一个应答到达才返回 true；未发出查询时返回 false。
  [[nodiscard]] bool wait_queries_done(int timeout_ms = 5000);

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
