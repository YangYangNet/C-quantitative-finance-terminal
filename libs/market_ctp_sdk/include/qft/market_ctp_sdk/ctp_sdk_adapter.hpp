#pragma once

#include <qft/market_ctp/ctp_md_api.hpp>

#include <memory>

// 只有显式启用 QFT_BUILD_CTP_SDK 并提供 CTP_SDK_ROOT 时才编译这个适配器。
// 它严格实现 CtpMdApiAdapter：SPI 回调只转发事件，不阻塞、不发起 API 调用。
namespace qft::market_ctp_sdk {

[[nodiscard]] std::unique_ptr<qft::market_ctp::CtpMdApiAdapter> make_ctp_sdk_adapter();

}  // namespace qft::market_ctp_sdk
