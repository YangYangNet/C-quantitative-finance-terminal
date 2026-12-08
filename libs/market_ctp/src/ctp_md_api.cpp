#include <qft/market_ctp/ctp_md_api.hpp>

namespace qft::market_ctp {
namespace {

class UnavailableCtpMdApiAdapter final : public CtpMdApiAdapter {
 public:
  void set_events(CtpMdEvents*) noexcept override {}
  [[nodiscard]] qft::core::Result<void> connect(const CtpLoginConfig&) override {
    return qft::core::Result<void>::fail(qft::core::make_error(
        qft::core::Status::internal_error,
        "CTP 厂商 API 适配器未注入：请把实现 CtpMdApiAdapter 的适配器传给 CtpFeed"));
  }
  void login() override {}
  void subscribe(const std::vector<std::string>&) override {}
  void query_instruments(const std::vector<std::string>&) override {}
  void disconnect() noexcept override {}
};

}  // namespace

std::unique_ptr<CtpMdApiAdapter> make_unavailable_ctp_md_api_adapter() {
  return std::make_unique<UnavailableCtpMdApiAdapter>();
}

}  // namespace qft::market_ctp
