#include <qft/trade_ctp/ctp_fields.hpp>

namespace qft::trade_ctp {

std::string_view direction_of(qft::domain::Side side) noexcept {
  return side == qft::domain::Side::Buy ? ctp_const::kBuy : ctp_const::kSell;
}

std::optional<std::string_view> offset_flag_of(qft::domain::Offset offset) noexcept {
  using qft::domain::Offset;
  switch (offset) {
    case Offset::Open: return ctp_const::kOpen;
    case Offset::Close: return ctp_const::kClose;
    case Offset::CloseToday: return ctp_const::kCloseToday;
    // Auto 无协议值：OMS 必须先按持仓拆分平今/平昨，不能由翻译层猜。
    case Offset::Auto: return std::nullopt;
  }
  return std::nullopt;
}

std::string_view hedge_flag_of(qft::domain::HedgeFlag hedge) noexcept {
  using qft::domain::HedgeFlag;
  switch (hedge) {
    case HedgeFlag::Speculation: return ctp_const::kSpeculation;
    case HedgeFlag::Arbitrage: return ctp_const::kArbitrage;
    case HedgeFlag::Hedge: return ctp_const::kHedge;
  }
  return ctp_const::kSpeculation;
}

std::string_view stop_contingent_condition(qft::domain::Side side,
                                           qft::domain::OrderType type) noexcept {
  using qft::domain::OrderType;
  if (type != OrderType::Stop && type != OrderType::StopLimit) return ctp_const::kImmediately;
  // 买止损：最新价涨到/越过止损价触发；卖止损：跌到/越过止损价触发。
  // 采用严格不等号（头文件 '5'/'7'），等号变体 '6'/'8' 未启用。
  return side == qft::domain::Side::Buy ? ctp_const::kLastPriceGreaterThanStopPrice
                                        : ctp_const::kLastPriceLesserThanStopPrice;
}

}  // namespace qft::trade_ctp
