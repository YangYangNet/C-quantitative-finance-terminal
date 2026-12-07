#pragma once

#include <qft/core/result.hpp>
#include <qft/market_ctp/ctp_types.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// 厂商 API 适配面：CtpFeed 只依赖这个接口，不直接 include thostmduserapi.h。
// 真实适配器由持有 CTP SDK 的一层实现；未注入时用 make_unavailable_... 占位，
// start() 会明确失败而不是静默假装已连接。
namespace qft::market_ctp {

class CtpMdEvents {
 public:
  virtual ~CtpMdEvents() = default;
  virtual void on_ctp_front_connected() noexcept = 0;
  virtual void on_ctp_front_disconnected(std::int32_t reason) noexcept = 0;
  virtual void on_ctp_login_succeeded() noexcept = 0;
  virtual void on_ctp_login_failed(std::string_view reason) noexcept = 0;
  // 非登录请求（ReqQryInstrument/SubscribeMarketData 等）的错误只记数/日志，
  // 不能走 login_failed，否则查询权限问题会变成每分钟一次的重连风暴。
  virtual void on_ctp_request_error(int error_id, std::string_view message) noexcept = 0;
  // 订阅诊断：SubscribeMarketData 的同步返回值，以及 OnRspSubMarketData
  // 逐合约的异步应答，都走这里。confirmed=true 表示柜台确认该合约订阅成功；
  // 失败时 error_id/message 来自柜台应答，或同步返回值非 0 时由适配器填充。
  // 两者都只计数/日志，不能进入 Failed/重连路径。
  virtual void on_ctp_subscribe_result(int error_id, std::string_view message,
                                       bool confirmed) noexcept = 0;
  virtual void on_ctp_rtn_instrument(const CtpInstrument& instrument) noexcept = 0;
  virtual void on_ctp_rtn_depth_market_data(const CtpDepthMarketData& data) noexcept = 0;
};

class CtpMdApiAdapter {
 public:
  virtual ~CtpMdApiAdapter() = default;
  virtual void set_events(CtpMdEvents* events) noexcept = 0;
  [[nodiscard]] virtual qft::core::Result<void> connect(const CtpLoginConfig& config) = 0;
  // 柜台连上后由工作线程调用；绝不在 SPI 回调里发起 API 调用（避免重入）。
  virtual void login() = 0;
  virtual void subscribe(const std::vector<std::string>& symbols) = 0;
  // 只查订阅合约；空集合不能发全市场 ReqQryInstrument（会淹没有界队列）。
  virtual void query_instruments(const std::vector<std::string>& symbols) = 0;
  virtual void disconnect() noexcept = 0;
};

[[nodiscard]] std::unique_ptr<CtpMdApiAdapter> make_unavailable_ctp_md_api_adapter();

}  // namespace qft::market_ctp
