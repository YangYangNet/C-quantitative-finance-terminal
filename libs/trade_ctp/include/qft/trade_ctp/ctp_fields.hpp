#pragma once

#include <qft/domain/order.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// CTP 报单/回报字段的中性镜像：字段名与 CThostFtdc*Field 一一对应，
// 但本头文件不 include 厂商头。这样核心翻译逻辑可离线单测，也便于
// 以后替换柜台而不碰领域层（ADR-026/ADR-030）。
//
// 约定：所有 char[] 在进入本层前已由 SDK 适配层做 GBK→UTF-8 转换。
namespace qft::trade_ctp {

// CTP 协议常量表。**唯一来源**：CTP 6.7.11
// include/ThostFtdcUserApiDataType.h 的 #define；逐条对拍见 tests/test_trade_ctp.cpp
// 的 TradeCtpProtocolGolden。禁止在翻译层写魔法字符，新增常量先更新这张表与 golden。
//
// 容易记错的三组（已按官方头文件校对）：
//   GFS='2' / GFD='3'（不是 GFD='2'）；IOC='1'（不是 '3'）；
//   LastPriceGreaterEqualStopPrice='6' / LastPriceLesserThanStopPrice='7'
//   （'6' 不是 LessThan）。
namespace ctp_const {

// 下表是官方 6.7.11 ThostFtdcUserApiDataType.h 的完整字符枚举镜像，
// 逐条对拍由 tests/test_trade_ctp.cpp 的 TradeCtpProtocolGolden 完成；
// 提供 QFT_CTP_HEADER_DIR 时还会编译期对照厂商头文件里的 #define。
// 翻译层只使用其中一部分，其余保留是为了让"抄反常量"无处藏身。

// THOST_FTDC_D_Buy / THOST_FTDC_D_Sell
inline constexpr std::string_view kBuy = "0";
inline constexpr std::string_view kSell = "1";

// THOST_FTDC_OF_*：'2' 是强平，不是平今；平今='3'、平昨='4'。
inline constexpr std::string_view kOpen = "0";
inline constexpr std::string_view kClose = "1";
inline constexpr std::string_view kForceClose = "2";
inline constexpr std::string_view kCloseToday = "3";
inline constexpr std::string_view kCloseYesterday = "4";

// THOST_FTDC_OPT_*：'1' 是 AnyPrice(市价)，'2' 才是 LimitPrice(限价)。
inline constexpr std::string_view kAnyPrice = "1";
inline constexpr std::string_view kLimitPrice = "2";
inline constexpr std::string_view kBestPrice = "3";
inline constexpr std::string_view kLastPrice = "4";
inline constexpr std::string_view kLastPricePlusOneTicks = "5";
inline constexpr std::string_view kLastPricePlusTwoTicks = "6";
inline constexpr std::string_view kLastPricePlusThreeTicks = "7";
inline constexpr std::string_view kAskPrice1 = "8";
inline constexpr std::string_view kAskPrice1PlusOneTicks = "9";
inline constexpr std::string_view kAskPrice1PlusTwoTicks = "A";
inline constexpr std::string_view kAskPrice1PlusThreeTicks = "B";
inline constexpr std::string_view kBidPrice1 = "C";
inline constexpr std::string_view kBidPrice1PlusOneTicks = "D";
inline constexpr std::string_view kBidPrice1PlusTwoTicks = "E";
inline constexpr std::string_view kBidPrice1PlusThreeTicks = "F";
inline constexpr std::string_view kFiveLevelPrice = "G";

// THOST_FTDC_TC_*：CTP 没有独立 FOK，FOK = IOC + 成交量条件 CV。
inline constexpr std::string_view kIOC = "1";
inline constexpr std::string_view kGFS = "2";
inline constexpr std::string_view kGFD = "3";
inline constexpr std::string_view kGTD = "4";
inline constexpr std::string_view kGTC = "5";
inline constexpr std::string_view kGFA = "6";

// THOST_FTDC_VC_*
inline constexpr std::string_view kAV = "1";
inline constexpr std::string_view kMV = "2";
inline constexpr std::string_view kCV = "3";

// THOST_FTDC_CC_*：止损单触发条件（见本文件 stop_contingent_condition 的说明）。
inline constexpr std::string_view kImmediately = "1";
inline constexpr std::string_view kTouch = "2";
inline constexpr std::string_view kTouchProfit = "3";
inline constexpr std::string_view kParkedOrder = "4";
inline constexpr std::string_view kLastPriceGreaterThanStopPrice = "5";
inline constexpr std::string_view kLastPriceGreaterEqualStopPrice = "6";
inline constexpr std::string_view kLastPriceLesserThanStopPrice = "7";
inline constexpr std::string_view kLastPriceLesserEqualStopPrice = "8";
inline constexpr std::string_view kAskPriceGreaterThanStopPrice = "9";
inline constexpr std::string_view kAskPriceGreaterEqualStopPrice = "A";
inline constexpr std::string_view kAskPriceLesserThanStopPrice = "B";
inline constexpr std::string_view kAskPriceLesserEqualStopPrice = "C";
inline constexpr std::string_view kBidPriceGreaterThanStopPrice = "D";
inline constexpr std::string_view kBidPriceGreaterEqualStopPrice = "E";
inline constexpr std::string_view kBidPriceLesserThanStopPrice = "F";
inline constexpr std::string_view kBidPriceLesserEqualStopPrice = "H";

// THOST_FTDC_HF_*：投机='1'、套利='2'、套保='3'。
inline constexpr std::string_view kSpeculation = "1";
inline constexpr std::string_view kArbitrage = "2";
inline constexpr std::string_view kHedge = "3";
inline constexpr std::string_view kMarketMaker = "5";
inline constexpr std::string_view kSpecHedge = "6";
inline constexpr std::string_view kHedgeSpec = "7";

// THOST_FTDC_FCC_*
inline constexpr std::string_view kNotForceClose = "0";
inline constexpr std::string_view kLackDeposit = "1";
inline constexpr std::string_view kClientOverPositionLimit = "2";
inline constexpr std::string_view kMemberOverPositionLimit = "3";
inline constexpr std::string_view kNotMultiple = "4";
inline constexpr std::string_view kViolation = "5";
inline constexpr std::string_view kOther = "6";
inline constexpr std::string_view kPersonDeliv = "7";
inline constexpr std::string_view kNotverifycapital = "8";
inline constexpr std::string_view kLocalLackDeposit = "9";
inline constexpr std::string_view kLocalViolationNocheck = "a";
inline constexpr std::string_view kLocalViolation = "b";

// THOST_FTDC_AF_*：删除(撤单)='0'，'3' 是改单且必须带改价字段。
// 上一版把 kActionDelete 写成 '3'，实盘撤单会被柜台当改单丢弃。
inline constexpr std::string_view kActionDelete = "0";
inline constexpr std::string_view kActionModify = "3";

// THOST_FTDC_OSS_*：报单提交状态。'4' 才是 InsertRejected，
// 把 '2'(ModifySubmitted) 当拒单会让真拒单识别不到、OMS 等满超时。
inline constexpr std::string_view kInsertSubmitted = "0";
inline constexpr std::string_view kCancelSubmitted = "1";
inline constexpr std::string_view kModifySubmitted = "2";
inline constexpr std::string_view kAccepted = "3";
inline constexpr std::string_view kInsertRejected = "4";
inline constexpr std::string_view kCancelRejected = "5";
inline constexpr std::string_view kModifyRejected = "6";

// THOST_FTDC_OST_*：报单状态。
inline constexpr std::string_view kAllTraded = "0";
inline constexpr std::string_view kPartTradedQueueing = "1";
inline constexpr std::string_view kPartTradedNotQueueing = "2";
inline constexpr std::string_view kNoTradeQueueing = "3";
inline constexpr std::string_view kNoTradeNotQueueing = "4";
inline constexpr std::string_view kCanceled = "5";
inline constexpr std::string_view kUnknown = "a";
inline constexpr std::string_view kNotTouched = "b";
inline constexpr std::string_view kTouched = "c";

}  // namespace ctp_const

// 语义分组别名：业务代码用 order_status::/submit_status:: 表达意图，
// 数值只在 ctp_const 里定义一份，golden 同时校验两组。
namespace order_status {
using ctp_const::kAllTraded;
using ctp_const::kCanceled;
using ctp_const::kNoTradeNotQueueing;
using ctp_const::kNoTradeQueueing;
using ctp_const::kNotTouched;
using ctp_const::kPartTradedNotQueueing;
using ctp_const::kPartTradedQueueing;
using ctp_const::kTouched;
using ctp_const::kUnknown;
}  // namespace order_status

// 查询对账用：这些状态都表示柜台仍有活单；本地 Expired 时不能与之共存。
[[nodiscard]] inline bool is_open_order_status(std::string_view status) noexcept {
  return status == ctp_const::kPartTradedQueueing ||
         status == ctp_const::kPartTradedNotQueueing ||
         status == ctp_const::kNoTradeQueueing || status == ctp_const::kNoTradeNotQueueing ||
         status == ctp_const::kNotTouched || status == ctp_const::kTouched;
}

namespace submit_status {
using ctp_const::kAccepted;
using ctp_const::kCancelRejected;
using ctp_const::kCancelSubmitted;
using ctp_const::kInsertRejected;
using ctp_const::kInsertSubmitted;
using ctp_const::kModifyRejected;
using ctp_const::kModifySubmitted;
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
  std::string offset_flag;      // '0'=开 '1'=平 '3'=平今 '4'=平昨（'2'=强平，不会出现）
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
  std::string order_price_type;  // '2'=限价 '1'=市价（AnyPrice）
  std::string direction;
  std::string comb_offset_flag;
  std::string comb_hedge_flag;
  double limit_price{0.0};
  std::int32_t volume_total_original{0};
  std::string time_condition;    // '3'=GFD '5'=GTC '1'=IOC；FOK 也用 '1' + CV
  std::string volume_condition;  // '1'=AV '2'=MV '3'=CV（FOK）
  std::int32_t min_volume{0};
  std::string contingent_condition;  // '1'=Immediately，止损单为 '5'/'7'
  std::string force_close_reason;    // '0'=NotForceClose
  double stop_price{0.0};
  bool is_auto_suspend{false};
  bool user_force_close{false};
};

[[nodiscard]] std::string_view direction_of(qft::domain::Side side) noexcept;
// Offset::Auto 是"平今优先还是平昨优先"的业务决策，不是 CTP 常量：
// 必须由 OMS 按持仓拆分后给出 Close/CloseToday/CloseYesterday，此处返回 nullopt。
[[nodiscard]] std::optional<std::string_view> offset_flag_of(qft::domain::Offset offset) noexcept;
[[nodiscard]] std::string_view hedge_flag_of(qft::domain::HedgeFlag hedge) noexcept;
// Stop/StopLimit 的触发条件按方向选：买止损用 LastPriceGreaterThanStopPrice，
// 卖止损用 LastPriceLesserThanStopPrice；非止损单用 Immediately。
[[nodiscard]] std::string_view stop_contingent_condition(qft::domain::Side side,
                                                         qft::domain::OrderType type) noexcept;

}  // namespace qft::trade_ctp
