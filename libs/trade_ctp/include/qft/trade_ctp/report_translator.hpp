#pragma once

#include <qft/trade_ctp/ctp_fields.hpp>
#include <qft/trade_ctp/order_binding.hpp>

#include <qft/core/result.hpp>
#include <qft/domain/order_event.hpp>

#include <cstddef>
#include <deque>
#include <optional>
#include <set>
#include <string>

// 回报翻译：只把 CTP 字段翻译成 domain::OrderEventData，不调用 apply_event、
// 不改变订单状态（状态机留在 domain，ADR-026/ADR-030）。
//
// 去重分两层：
//  1. 成交编号 TradeID：同一 trade_id 只翻一次（券商重推）。
//  2. OnRtnOrder 的状态回显：同一 (OrderRef, OrderStatus, VolumeTraded) 只翻一次，
//     避免 CTP 每次状态变化都重推历史报文造成重复 Ack。
namespace qft::trade_ctp {

class ReportTranslator {
 public:
  explicit ReportTranslator(OrderBinding& binding) noexcept : binding_(binding) {}

  // 报单请求 → CTP 报单字段。纯翻译，不做风控、不分配 OrderRef。
  // instrument_code 必须由调用方从 InstrumentRegistry 查得（如 "rb2601"）；
  // domain::InstrumentId 只是运行期内部编号，绝不能当交易所合约代码发出去。
  // Offset::Auto、缺少止损价等无法无损翻译的请求返回 Error，由调用方改正后重试。
  [[nodiscard]] static qft::core::Result<CtpInputOrder> to_input_order(
      const qft::domain::Order& order, std::string_view order_ref,
      std::string_view instrument_code, std::string_view broker_id,
      std::string_view investor_id);

  // OnRtnTrade → FillEvent；成交价 double 在此解析为 1e-8 定点。
  // 返回 nullopt 表示重复成交或缺少绑定，调用方不应投递。
  [[nodiscard]] std::optional<qft::domain::OrderEventData> translate_trade(
      const CtpTradeField& field);

  // OnRtnOrder → Ack/AckFill/Reject/Canceled；不合法或重复返回 nullopt。
  [[nodiscard]] std::optional<qft::domain::OrderEventData> translate_order(
      const CtpOrderField& field);

  // CTP 字符串价格 → domain::Price（1e-8 定点）。解析失败返回 nullopt，
  // 不用 atof 隐式截断，避免精度丢失。
  [[nodiscard]] static std::optional<qft::domain::Price> parse_price(double value) noexcept;

 private:
  OrderBinding& binding_;
  // 已翻译过的报单状态回显键：order_ref|status|volume|submit_status。
  // 长期运行必须有界：只保留最近 4096 条，最老键淘汰后同内容再推会重新翻译，
  // 好过让 set 无限增长把进程拖垮。
  std::set<std::string> seen_order_reports_;
  std::deque<std::string> seen_order_report_keys_;
};

}  // namespace qft::trade_ctp
