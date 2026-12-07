#pragma once

#include <qft/domain/order.hpp>

#include <cstdint>
#include <string>
#include <string_view>

// CTP 报单/回报字段的中性镜像：字段名与 CThostFtdc*Field 一一对应，
// 但本头文件不 include 厂商头。这样核心翻译逻辑可离线单测，也便于
// 以后替换柜台而不碰领域层（ADR-026/ADR-030）。
//
// 约定：所有 char[] 在进入本层前已由 SDK 适配层做 GBK→UTF-8 转换。
namespace qft::trade_ctp {

// CTP 报单状态常量（ThostFtdcOrderStatusType）中与 OMS 相关的子集。
// 用字符串常量而不是厂商枚举，避免把厂商头带进核心。
namespace order_status {
inline constexpr std::string_view kAllTraded = "0";      // 全部成交
inline constexpr std::string_view kPartTradedQueueing = "1";  // 部分成交还在队列
inline constexpr std::string_view kPartTradedNotQueueing = "2";
inline constexpr std::string_view kNoTradeQueueing = "3";     // 未成交还在队列
inline constexpr std::string_view kNoTradeNotQueueing = "4";
inline constexpr std::string_view kCanceled = "5";            // 已撤单
inline constexpr std::string_view kUnknown = "a";             // 未知
}  // namespace order_status

// CTP 报单提交状态（OrderSubmitStatus）：被拒/错单的权威信号。
namespace submit_status {
inline constexpr std::string_view kInsertSubmitted = "0";
inline constexpr std::string_view kInsertAccepted = "1";
inline constexpr std::string_view kInsertRejected = "2";   // 拒单
inline constexpr std::string_view kCancelSubmitted = "3";
inline constexpr std::string_view kCancelAccepted = "4";
inline constexpr std::string_view kCancelRejected = "5";
}  // namespace submit_status

// 成交回报的关键字段：OnRtnTrade 提供的是**增量**成交（Volume 为本次成交量），
// 与 OnRtnOrder 的累计成交量（VolumeTraded）语义不同，不可混用。
struct CtpTradeField {
  std::string order_ref;        // 报单引用（数字串），重绑定键
  std::string order_sys_id;     // 交易所报单编号，重绑定备选键
  std::string trade_id;         // 成交编号，去重主键
  std::string instrument;
  std::string exchange_id;
  std::string direction;        // '0'=买 '1'=卖（CTP 常量）
  std::string offset_flag;      // '0'=开 '1'=平 '2'=平今 '3'=平昨
  std::string hedge_flag;
  double price{0.0};            // 成交价：只在此处从 CTP double 解析成定点
  std::int32_t volume{0};
  std::string trading_day;      // 交易日（元数据，不是时间）
  std::string trade_time;       // HH:MM:SS
  std::int64_t sequence_no{0};  // 交易所序号
};

// 报单回报的关键字段（OnRtnOrder）。
struct CtpOrderField {
  std::string order_ref;
  std::string order_sys_id;
  std::string instrument;
  std::string exchange_id;
  std::string direction;
  std::string offset_flag;
  std::string hedge_flag;
  std::string order_status;      // order_status::*
  std::string order_submit_status;  // submit_status::*
  std::int32_t volume_total_original{0};
  std::int32_t volume_traded{0};     // 累计成交量（CTP 权威）
  std::int32_t volume_total{0};      // 剩余量
  double limit_price{0.0};
  std::string status_msg;        // 错误/状态说明（GBK 已转 UTF-8）
  std::string trading_day;
  std::int64_t front_id{0};
  std::int64_t session_id{0};
};

// 报单请求翻译结果：字段值已按 CTP 常量填好，SDK 适配层只做 strcpy 与调用。
// 用 std::string 承载 char[] 内容，避免核心层依赖 CTP 固定长度类型。
struct CtpInputOrder {
  std::string broker_id;
  std::string investor_id;
  std::string user_id;
  std::string order_ref;
  std::string instrument;
  std::string exchange_id;
  std::string order_price_type;  // '1'=限价 '2'=市价（AnyPrice）
  std::string direction;
  std::string comb_offset_flag;
  std::string comb_hedge_flag;
  double limit_price{0.0};
  std::int32_t volume_total_original{0};
  std::string time_condition;    // '1'=GFD '3'=IOC '4'=FOK
  std::string volume_condition;  // '1'=AV '2'=MV '3'=FQ
  std::int32_t min_volume{0};
  std::string contingent_condition;  // '1'=Immediately
  std::string force_close_reason;    // '0'=NotForceClose
  double stop_price{0.0};
  bool is_auto_suspend{false};
  bool user_force_close{false};
};

[[nodiscard]] std::string_view direction_of(qft::domain::Side side) noexcept;
[[nodiscard]] std::string_view offset_flag_of(qft::domain::Offset offset) noexcept;
[[nodiscard]] std::string_view hedge_flag_of(qft::domain::HedgeFlag hedge) noexcept;

}  // namespace qft::trade_ctp
