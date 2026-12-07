#include <qft/market_ctp_sdk/ctp_sdk_adapter.hpp>

// 厂商头文件是 GBK 编码且带大量未引用形参，项目 /WX 下会把 C4828/C4100
// 当错误。只在包含点屏蔽，项目自身代码仍保持 /W4 /WX。
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <ThostFtdcMdApi.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace qft::market_ctp_sdk {
namespace {

using qft::market_ctp::CtpDepthMarketData;
using qft::market_ctp::CtpInstrument;
using qft::market_ctp::CtpLoginConfig;
using qft::market_ctp::CtpMdApiAdapter;
using qft::market_ctp::CtpMdEvents;

template <std::size_t N>
std::string field_string(const char (&value)[N]) {
  std::size_t length = 0;
  while (length < N && value[length] != '\0') ++length;
  return std::string(value, length);
}

void copy_field(char* destination, std::size_t size, const std::string& value) {
  if (size == 0) return;
  const auto count = std::min(value.size(), size - 1);
  std::memcpy(destination, value.data(), count);
  destination[count] = '\0';
}

class CtpSdkAdapter final : public CtpMdApiAdapter {
 public:
  ~CtpSdkAdapter() override { disconnect(); }

  void set_events(CtpMdEvents* events) noexcept override { events_.store(events); }

  qft::core::Result<void> connect(const CtpLoginConfig& config) override {
    if (config.front_address.empty()) {
      return qft::core::Result<void>::fail(qft::core::make_error(
          qft::core::Status::config_parse_error, "CTP --front 不能为空"));
    }
    disconnect();
    config_ = config;
    // 真实 SDK 的工厂函数名是 CreateFtdcMdApi（不是桩头里的 CreateFtdMdApi）。
    // flow 文件放到系统临时目录，避免 SDK 在工作目录留下 DialogRsp.con 等文件。
    const auto flow_dir = std::filesystem::temp_directory_path() / "qft-ctp-flow";
    std::error_code ec;
    std::filesystem::create_directories(flow_dir, ec);
    auto* api = CThostFtdcMdApi::CreateFtdcMdApi(flow_dir.string().c_str());
    if (!api) {
      return qft::core::Result<void>::fail(qft::core::make_error(
          qft::core::Status::internal_error, "CreateFtdMdApi 失败"));
    }
    auto* spi = new CtpMdSpi(this);
    api_.store(api);
    spi_ = spi;
    api->RegisterSpi(spi);
    api->RegisterFront(const_cast<char*>(config.front_address.c_str()));
    api->Init();  // 非阻塞；OnFrontConnected 会由 CTP 线程回调
    return qft::core::Result<void>::ok();
  }

  // 由 CtpFeed 工作线程调用，绝不在 SPI 回调里调用 API。
  void login() override {
    auto* api = api_.load();
    if (!api) return;
    CThostFtdcReqUserLoginField request{};
    copy_field(request.BrokerID, sizeof(request.BrokerID), config_.broker_id);
    copy_field(request.UserID, sizeof(request.UserID), config_.user_id);
    copy_field(request.Password, sizeof(request.Password), config_.password);
    // 真实 CThostFtdcReqUserLoginField 没有 AppID/AuthCode：那是 TraderApi
    // ReqAuthenticate 的字段。行情会话不发送认证请求，配置里的两项留给
    // 后续 libs/trade_ctp 使用，避免把交易认证塞进行情登录。
    const int request_id = next_request_id();
    const int result = api->ReqUserLogin(&request, request_id);
    if (result != 0 && events_.load()) {
      events_.load()->on_ctp_login_failed("ReqUserLogin 发送失败，错误码 " +
                                          std::to_string(result));
    }
  }

  void subscribe(const std::vector<std::string>& symbols) override {
    auto* api = api_.load();
    if (!api || symbols.empty()) return;
    std::vector<std::string> storage(symbols);
    std::vector<char*> pointers;
    pointers.reserve(storage.size());
    for (auto& symbol : storage) pointers.push_back(symbol.data());
    // 同步返回值是"请求是否被接受"的唯一即时证据：0=已提交，负值=未提交
    // （未登录/流控/状态机未就绪）。旧实现直接丢弃，导致 msgs=0 时无法区分
    // "没提交"与"提交了但柜台没数据"。
    const int result = api->SubscribeMarketData(pointers.data(), static_cast<int>(pointers.size()));
    if (result != 0) {
      subscribe_send_errors_.fetch_add(1, std::memory_order_relaxed);
      if (auto* events = events_.load()) {
        events->on_ctp_subscribe_result(result, "SubscribeMarketData 同步返回非 0", false);
      }
    }
  }

  void query_instruments(const std::vector<std::string>& /*symbols*/) override {
    // 真实 CThostFtdcMdApi 没有 ReqQryInstrument/OnRspQryInstrument：合约表
    // 属于 TraderApi。桩头里的那套查询是测试替身专用的，真适配器不能调用。
    // 成交额改由 CThostFtdcDepthMarketDataField::Turnover 差分取得，不再依赖
    // 行情会话查合约乘数。
  }

  void disconnect() noexcept override {
    auto* api = api_.exchange(nullptr);
    auto* spi = spi_;
    spi_ = nullptr;
    if (api) {
      // 真实 SDK 的 Release() 内部已 Stop/Join 工作线程（栈上可见
      // CThread::Join()），之后再调 Join() 是对已释放对象的 use-after-free，
      // 实测退出码 0xC0000409。先摘掉 SPI 防止回调打进将销毁的对象，
      // 再 Release()，由它完成线程收口。
      api->RegisterSpi(nullptr);
      api->Release();
    }
    delete spi;
  }

  void on_front_connected() noexcept {
    if (auto* events = events_.load()) events->on_ctp_front_connected();
  }

  void on_front_disconnected(std::int32_t reason) noexcept {
    if (auto* events = events_.load()) events->on_ctp_front_disconnected(reason);
  }

  void on_login_result(bool success, std::string_view message) noexcept {
    if (auto* events = events_.load()) {
      if (success) {
        events->on_ctp_login_succeeded();
      } else {
        events->on_ctp_login_failed(message);
      }
    }
  }

  void on_request_error(int error_id, std::string_view message) noexcept {
    // 查询/订阅类请求失败只计数，保持 Subscribed；只有登录失败才进入重连路径。
    request_errors_.fetch_add(1, std::memory_order_relaxed);
    if (auto* events = events_.load()) events->on_ctp_request_error(error_id, message);
  }

  void on_subscribe_result(int error_id, std::string_view message, bool confirmed) noexcept {
    if (confirmed) {
      subscribe_confirmed_.fetch_add(1, std::memory_order_relaxed);
    } else {
      subscribe_failures_.fetch_add(1, std::memory_order_relaxed);
    }
    if (auto* events = events_.load()) {
      events->on_ctp_subscribe_result(error_id, message, confirmed);
    }
  }

  void on_instrument(const CThostFtdcInstrumentField& field) noexcept {
    CtpInstrument instrument;
    instrument.symbol = field_string(field.InstrumentID);
    instrument.exchange = field_string(field.ExchangeID);
    instrument.name_gbk = field_string(field.InstrumentName);  // CTP 原样 GBK
    instrument.volume_multiple = static_cast<int>(field.VolumeMultiple);
    if (auto* events = events_.load()) events->on_ctp_rtn_instrument(instrument);
  }

  void on_market_data(const CThostFtdcDepthMarketDataField& field) noexcept {
    CtpDepthMarketData data;
    data.symbol = field_string(field.InstrumentID);
    data.action_day = field_string(field.ActionDay);
    data.trading_day = field_string(field.TradingDay);
    data.update_time = field_string(field.UpdateTime);
    data.update_millisec = field.UpdateMillisec;
    data.last_price = field.LastPrice;
    data.volume = static_cast<std::int64_t>(field.Volume);
    data.turnover = field.Turnover;
    data.open_interest = static_cast<std::int64_t>(field.OpenInterest);
    data.bid_price1 = field.BidPrice1;
    data.ask_price1 = field.AskPrice1;
    data.bid_volume1 = field.BidVolume1;
    data.ask_volume1 = field.AskVolume1;
    if (auto* events = events_.load()) events->on_ctp_rtn_depth_market_data(data);
  }

 private:
  class CtpMdSpi final : public CThostFtdcMdSpi {
   public:
    explicit CtpMdSpi(CtpSdkAdapter* owner) : owner_(owner) {}

    void OnFrontConnected() override { owner_->on_front_connected(); }
    void OnFrontDisconnected(int reason) override { owner_->on_front_disconnected(reason); }

    void OnRspUserLogin(CThostFtdcRspUserLoginField*, CThostFtdcRspInfoField* info, int,
                        bool) override {
      const bool ok = info == nullptr || info->ErrorID == 0;
      owner_->on_login_result(ok, ok ? std::string_view{} : field_string(info->ErrorMsg));
    }

    void OnRspSubMarketData(CThostFtdcSpecificInstrumentField* instrument,
                            CThostFtdcRspInfoField* info, int, bool) override {
      // 每个合约一次应答。ErrorID!=0 是柜台明确拒绝（权限/合约不存在）；
      // ErrorID==0 但 instrument 为空不是有效确认，不能算成功。
      const int error_id = (info && info->ErrorID != 0) ? info->ErrorID : 0;
      const bool confirmed = error_id == 0 && instrument != nullptr;
      const std::string_view message =
          error_id != 0 ? field_string(info->ErrorMsg) : std::string_view{};
      if (error_id != 0) owner_->on_request_error(error_id, message);
      owner_->on_subscribe_result(error_id, message, confirmed);
    }

    void OnRtnDepthMarketData(CThostFtdcDepthMarketDataField* data) override {
      if (data) owner_->on_market_data(*data);
    }

    void OnRspError(CThostFtdcRspInfoField* info, int, bool) override {
      if (info && info->ErrorID != 0) {
        owner_->on_request_error(info->ErrorID, field_string(info->ErrorMsg));
      }
    }

   private:
    CtpSdkAdapter* owner_ = nullptr;
  };

  [[nodiscard]] int next_request_id() noexcept {
    return request_id_.fetch_add(1, std::memory_order_relaxed);
  }

  std::atomic<CtpMdEvents*> events_{nullptr};
  std::atomic<CThostFtdcMdApi*> api_{nullptr};
  CtpMdSpi* spi_ = nullptr;  // worker 独占，回调只走 owner_
  std::atomic<std::uint64_t> request_errors_{0};
  std::atomic<std::uint64_t> subscribe_send_errors_{0};
  std::atomic<std::uint64_t> subscribe_confirmed_{0};
  std::atomic<std::uint64_t> subscribe_failures_{0};
  CtpLoginConfig config_;
  std::atomic<int> request_id_{1};
};

}  // namespace

std::unique_ptr<CtpMdApiAdapter> make_ctp_sdk_adapter() {
  return std::make_unique<CtpSdkAdapter>();
}

}  // namespace qft::market_ctp_sdk
