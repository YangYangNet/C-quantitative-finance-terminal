#include <qft/trade_ctp/ctp_fields.hpp>

namespace qft::trade_ctp {

std::string_view direction_of(qft::domain::Side side) noexcept {
  // THOST_FTDC_D_Buy = "0", THOST_FTDC_D_Sell = "1"。
  return side == qft::domain::Side::Buy ? std::string_view{"0"} : std::string_view{"1"};
}

std::string_view offset_flag_of(qft::domain::Offset offset) noexcept {
  using qft::domain::Offset;
  switch (offset) {
    case Offset::Open: return "0";        // THOST_FTDC_OF_Open
    case Offset::Close: return "1";       // THOST_FTDC_OF_Close
    case Offset::CloseToday: return "2";  // THOST_FTDC_OF_CloseToday
    case Offset::Auto: return "3";        // THOST_FTDC_OF_CloseYesterday 不用；Auto 由上层解析
  }
  return "0";
}

std::string_view hedge_flag_of(qft::domain::HedgeFlag hedge) noexcept {
  using qft::domain::HedgeFlag;
  switch (hedge) {
    case HedgeFlag::Speculation: return "0";  // THOST_FTDC_HF_Speculation
    case HedgeFlag::Hedge: return "1";
    case HedgeFlag::Arbitrage: return "2";
  }
  return "0";
}

}  // namespace qft::trade_ctp
