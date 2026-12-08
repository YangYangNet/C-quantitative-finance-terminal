#pragma once

#include <qft/market/bounded_queue.hpp>
#include <qft/market/market_data_port.hpp>
#include <qft/market_ctp/ctp_md_api.hpp>
#include <qft/market_ctp/ctp_session_calendar.hpp>
#include <qft/market_ctp/ctp_types.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// CTP 行情端口：实现 MarketDataPort，所有厂商回调先入有界队列，再由单一
// 工作线程做累计量差分、会话时间编码、30Hz 节流与 sink 回调。
// UI 线程只通过 snapshot()/instrument_name() 读快照，不与行情线程裸共享。
namespace qft::market_ctp {

// 可注入墙钟，便于离线验证"15:00 静默断线后到 21:00 必须重连"。
using CtpWallClock = std::function<std::chrono::system_clock::time_point()>;

class CtpFeed final : public qft::market::MarketDataPort {
 public:
  explicit CtpFeed(std::unique_ptr<CtpMdApiAdapter> adapter, CtpLoginConfig config,
                   std::vector<std::string> symbols = {}, int snapshot_hz = 30,
                   std::chrono::milliseconds reconnect_base_delay =
                       std::chrono::milliseconds(1000),
                   std::size_t queue_capacity = 4096,
                   CtpSessionCalendar calendar = {},
                   CtpWallClock wall_clock = {},
                   std::chrono::milliseconds stale_reconnect_after =
                       std::chrono::milliseconds(20000));
  ~CtpFeed() override;

  [[nodiscard]] qft::core::Result<void> start() override;
  void stop() noexcept override;
  [[nodiscard]] qft::core::Result<void> subscribe(const std::string& stream) override;
  void unsubscribe(const std::string& stream) override;
  void set_sink(qft::market::MarketDataSink* sink) override;
  [[nodiscard]] qft::market::FeedState state() const noexcept override;
  [[nodiscard]] qft::market::FeedStats stats() const noexcept override;
  [[nodiscard]] qft::market::MarketSnapshot snapshot() const noexcept override;

  // CTP 专有数据（差分成交量/持仓、TradingDay、UTF-8 中文合约名）走这个队列，
  // 应用层以后落湖时消费；MarketDataSink::on_tick 仍收到 ABI 不变的 MarketTick。
  [[nodiscard]] qft::market::BoundedQueue<CtpTick>& ctp_tick_queue() noexcept;

  [[nodiscard]] std::optional<std::string> instrument_name(std::string_view symbol) const;

  // 累计量出现负增量（重连/换日后的重置）时的计数，便于验收日志解释差分跳变。
  [[nodiscard]] std::uint64_t volume_resets() const noexcept;

  // 非登录请求（查询/订阅）错误计数；这类错误不进入 Failed/重连路径。
  [[nodiscard]] std::uint64_t request_errors() const noexcept;

  // 订阅诊断：OnRspSubMarketData 逐合约应答中柜台确认/拒绝的次数。
  // 权限未生效时会看到 subscribe_failures 增长而 subscribe_confirmed 不动，
  // 不必再从 msgs=0 反推原因。subscribe_failures 同时计入 request_errors。
  [[nodiscard]] std::uint64_t subscribe_confirmed() const noexcept;
  [[nodiscard]] std::uint64_t subscribe_failures() const noexcept;

  // 当前是否处于正常休市静默（非交易时段）：此状态下不触发 Stale 重连。
  [[nodiscard]] bool idle() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace qft::market_ctp
