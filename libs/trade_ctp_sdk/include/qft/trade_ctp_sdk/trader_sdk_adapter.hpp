#pragma once

#include <qft/domain/order_event.hpp>
#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/order_binding.hpp>

#include <functional>
#include <memory>
#include <string>
#include <utility>

// CTP 交易 SDK 会话层：只负责 ThostTraderApi 生命周期、登录/结算确认、
// 报文字段搬运和回调转发。状态机与业务决策都不在这里（ADR-030）。
//
// 仅在 QFT_BUILD_TRADE_CTP_SDK=ON 且本机存在 CTP 交易 API 时构建；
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
};

// 回报 = (本地 OrderId, 领域事件数据)；event_seq 由上层 OMS 统一分配。
using Report = std::pair<qft::domain::OrderId, qft::domain::OrderEventData>;
using ReportSink = std::function<void(const Report&)>;

class TraderSdkAdapter final {
 public:
  TraderSdkAdapter(TraderConfig config, qft::trade_ctp::OrderBinding& binding, ReportSink sink);
  ~TraderSdkAdapter();
  TraderSdkAdapter(const TraderSdkAdapter&) = delete;
  TraderSdkAdapter& operator=(const TraderSdkAdapter&) = delete;

  // 建连、登录、结算单确认；timeout_ms 内未登录返回 false。
  [[nodiscard]] bool start(int timeout_ms = 5000);

  // 翻译后的报单字段 → ReqOrderInsert；返回 CTP 请求号，失败返回 -1。
  [[nodiscard]] int submit(const qft::trade_ctp::CtpInputOrder& input);

  [[nodiscard]] bool logged_in() const noexcept;
  [[nodiscard]] std::string trading_day() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace qft::trade_ctp_sdk
