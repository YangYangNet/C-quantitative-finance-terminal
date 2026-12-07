#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#include <qft/trade_ctp/report_translator.hpp>

// 厂商头是 GBK 编码，工程按 /utf-8 编译时中文注释会报 C4819/C4828；/WX 下需局部关闭。
#pragma warning(push)
#pragma warning(disable : 4100 4819 4828)
#include <ThostFtdcTraderApi.h>
#include <ThostFtdcUserApiStruct.h>
#pragma warning(pop)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace qft::trade_ctp_sdk {
namespace {

using qft::trade_ctp::CtpInputOrder;
using qft::trade_ctp::CtpOrderField;
using qft::trade_ctp::CtpTradeField;
using qft::domain::OrderEventData;

void copy_field(char* dst, std::size_t capacity, std::string_view src) noexcept {
  if (capacity == 0) return;
  const std::size_t n = std::min(src.size(), capacity - 1);
  std::memset(dst, 0, capacity);
  std::memcpy(dst, src.data(), n);
}

// CTP 单字符枚举 typedef 是 char（不是 char[1]），必须单独赋值。
void set_char(char& dst, std::string_view src) noexcept {
  dst = src.empty() ? '\0' : src.front();
}

// CTP 的 char[] 全部是 GBK；进核心翻译层前统一转 UTF-8。
std::string gbk_to_utf8(const char* text) {
  if (text == nullptr || text[0] == '\0') return {};
#if defined(_WIN32)
  const int wide_len = ::MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
  if (wide_len <= 0) return {};
  std::wstring wide(static_cast<std::size_t>(wide_len), L'\0');
  if (::MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, text, -1, wide.data(), wide_len) <= 0) {
    return {};
  }
  const int utf8_len =
      ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_len, nullptr, 0, nullptr, nullptr);
  if (utf8_len <= 0) return {};
  std::string out(static_cast<std::size_t>(utf8_len), '\0');
  if (::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_len, out.data(), utf8_len, nullptr,
                            nullptr) <= 0) {
    return {};
  }
  if (!out.empty() && out.back() == '\0') out.pop_back();
  return out;
#else
  return std::string{text};
#endif
}

bool rsp_failed(const CThostFtdcRspInfoField* info) noexcept {
  return info != nullptr && info->ErrorID != 0;
}

}  // namespace

struct TraderSdkAdapter::Impl final : public CThostFtdcTraderSpi {
  Impl(TraderConfig cfg, qft::trade_ctp::OrderBinding& binding, ReportSink sink)
      : config(std::move(cfg)), binding(binding), sink(std::move(sink)), translator(binding) {
    api_ = CThostFtdcTraderApi::CreateFtdcTraderApi(config.flow_path.c_str());
    if (api_ == nullptr) return;
    front_ = config.front_address;
    api_->RegisterSpi(this);
    api_->RegisterFront(front_.data());  // RegisterFront 要求可写 char*
    api_->SubscribePrivateTopic(THOST_TERT_QUICK);
    api_->SubscribePublicTopic(THOST_TERT_QUICK);
    api_->Init();
  }

  ~Impl() {  // CTP SPI 的析构不是 virtual：本类只按具体类型销毁，不做多态删除。
    if (api_ != nullptr) {
      // 与行情侧同一条生命周期铁律：先摘 SPI 再 Release，Release 后不能 Join。
      api_->RegisterSpi(nullptr);
      api_->Release();
      api_ = nullptr;
    }
  }

  void OnRspUserLogin(CThostFtdcRspUserLoginField* login, CThostFtdcRspInfoField* info, int,
                      bool) override {
    if (rsp_failed(info) || login == nullptr) return;
    trading_day_ = login->TradingDay;
    logged_in_.store(true, std::memory_order_release);
  }

  void OnRspOrderInsert(CThostFtdcInputOrderField* input, CThostFtdcRspInfoField* info, int,
                        bool) override {
    if (input == nullptr || !rsp_failed(info)) return;
    emit_insert_reject(input->OrderRef, info->ErrorID,
                       gbk_to_utf8(info->ErrorMsg));
  }

  void OnErrRtnOrderInsert(CThostFtdcInputOrderField* input, CThostFtdcRspInfoField* info) override {
    if (input == nullptr) return;
    emit_insert_reject(input->OrderRef, info == nullptr ? -1 : info->ErrorID,
                       info == nullptr ? std::string{"报单被柜台拒绝"}
                                       : gbk_to_utf8(info->ErrorMsg));
  }

  void OnRtnOrder(CThostFtdcOrderField* field) override {
    if (field == nullptr) return;
    CtpOrderField out;
    out.order_ref = field->OrderRef;
    out.order_sys_id = field->OrderSysID;
    out.instrument = field->InstrumentID;
    out.exchange_id = field->ExchangeID;
    out.direction = field->Direction;
    out.offset_flag = field->CombOffsetFlag;
    out.hedge_flag = field->CombHedgeFlag;
    out.order_status = field->OrderStatus;
    out.order_submit_status = field->OrderSubmitStatus;
    out.volume_total_original = field->VolumeTotalOriginal;
    out.volume_traded = field->VolumeTraded;  // 累计量，不是增量
    out.volume_total = field->VolumeTotal;
    out.limit_price = field->LimitPrice;
    out.status_msg = gbk_to_utf8(field->StatusMsg);
    out.trading_day = field->TradingDay;
    out.front_id = field->FrontID;
    out.session_id = field->SessionID;

    auto event = translator.translate_order(out);
    if (event) emit(out.order_ref, std::move(*event));
    // 重绑定让后续成交回报能按 OrderRef 找到本地订单。
    (void)binding.rebind_from_report(out.order_ref, out.order_sys_id, out.front_id,
                                     out.session_id);
  }

  void OnRtnTrade(CThostFtdcTradeField* field) override {
    if (field == nullptr) return;
    CtpTradeField out;
    out.order_ref = field->OrderRef;
    out.order_sys_id = field->OrderSysID;
    out.trade_id = field->TradeID;
    out.instrument = field->InstrumentID;
    out.exchange_id = field->ExchangeID;
    out.direction = field->Direction;
    out.offset_flag = field->OffsetFlag;
    out.hedge_flag = field->HedgeFlag;
    out.price = field->Price;
    out.volume = field->Volume;  // 增量成交，TradeID 去重
    out.trading_day = field->TradingDay;
    out.trade_time = field->TradeTime;
    out.sequence_no = field->SequenceNo;

    auto event = translator.translate_trade(out);
    if (event) emit(out.order_ref, std::move(*event));
  }

  void emit(const std::string& order_ref, OrderEventData data) {
    const auto* entry = binding.find_by_ref(order_ref);
    if (entry == nullptr || !sink) return;  // 未绑定的回报不进 OMS
    sink(Report{entry->local_id, std::move(data)});
  }

  void emit_insert_reject(const char* order_ref, int error_id, std::string message) {
    const std::string ref = order_ref == nullptr ? std::string{} : std::string{order_ref};
    const std::string key = ref + "|" + std::to_string(error_id);
    if (!seen_insert_rejects_.insert(key).second) return;  // 同错误重复回显不重复拒单
    if (message.empty()) message = "CTP 报单错误 " + std::to_string(error_id);
    emit(ref, OrderEventData{qft::domain::RejectEvent{std::move(message)}});
  }

  TraderConfig config;
  qft::trade_ctp::OrderBinding& binding;
  ReportSink sink;
  qft::trade_ctp::ReportTranslator translator;

  std::atomic<bool> logged_in_{false};
  std::string trading_day_;
  std::atomic<int> request_id_{0};
  std::set<std::string> seen_insert_rejects_;
  CThostFtdcTraderApi* api_{nullptr};
  std::string front_;
};

TraderSdkAdapter::TraderSdkAdapter(TraderConfig config, qft::trade_ctp::OrderBinding& binding,
                                   ReportSink sink)
    : impl_(std::make_unique<Impl>(std::move(config), binding, std::move(sink))) {}

TraderSdkAdapter::~TraderSdkAdapter() = default;

bool TraderSdkAdapter::start(int timeout_ms) {
  if (impl_ == nullptr || impl_->api_ == nullptr) return false;
  CThostFtdcReqUserLoginField login{};
  copy_field(login.BrokerID, sizeof(login.BrokerID), impl_->config.broker_id);
  copy_field(login.UserID, sizeof(login.UserID), impl_->config.investor_id);
  copy_field(login.Password, sizeof(login.Password), impl_->config.password);
  copy_field(login.UserProductInfo, sizeof(login.UserProductInfo), impl_->config.app_id);
  copy_field(login.InterfaceProductInfo, sizeof(login.InterfaceProductInfo), impl_->config.app_id);
  // 6.7.11 的认证码走 ProtocolInfo（该版本没有 AuthInfo 字段）。
  copy_field(login.ProtocolInfo, sizeof(login.ProtocolInfo), impl_->config.auth_code);
  if (impl_->api_->ReqUserLogin(&login, ++impl_->request_id_) != 0) return false;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (impl_->logged_in_.load(std::memory_order_acquire)) {
      CThostFtdcSettlementInfoConfirmField confirm{};
      copy_field(confirm.BrokerID, sizeof(confirm.BrokerID), impl_->config.broker_id);
      copy_field(confirm.InvestorID, sizeof(confirm.InvestorID), impl_->config.investor_id);
      copy_field(confirm.ConfirmDate, sizeof(confirm.ConfirmDate), impl_->trading_day_);
      impl_->api_->ReqSettlementInfoConfirm(&confirm, ++impl_->request_id_);
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

int TraderSdkAdapter::submit(const CtpInputOrder& input) {
  if (impl_ == nullptr || impl_->api_ == nullptr || input.order_ref.empty()) return -1;
  CThostFtdcInputOrderField field{};
  copy_field(field.BrokerID, sizeof(field.BrokerID), input.broker_id);
  copy_field(field.InvestorID, sizeof(field.InvestorID), input.investor_id);
  copy_field(field.UserID, sizeof(field.UserID), input.user_id);
  copy_field(field.OrderRef, sizeof(field.OrderRef), input.order_ref);
  copy_field(field.InstrumentID, sizeof(field.InstrumentID), input.instrument);
  copy_field(field.ExchangeID, sizeof(field.ExchangeID), input.exchange_id);
  set_char(field.OrderPriceType, input.order_price_type);
  set_char(field.Direction, input.direction);
  copy_field(field.CombOffsetFlag, sizeof(field.CombOffsetFlag), input.comb_offset_flag);
  copy_field(field.CombHedgeFlag, sizeof(field.CombHedgeFlag), input.comb_hedge_flag);
  set_char(field.TimeCondition, input.time_condition);
  set_char(field.VolumeCondition, input.volume_condition);
  set_char(field.ContingentCondition, input.contingent_condition);
  set_char(field.ForceCloseReason, input.force_close_reason);
  field.LimitPrice = input.limit_price;
  field.StopPrice = input.stop_price;
  field.VolumeTotalOriginal = input.volume_total_original;
  field.MinVolume = input.min_volume;
  field.IsAutoSuspend = input.is_auto_suspend ? 1 : 0;
  field.UserForceClose = input.user_force_close ? 1 : 0;
  const int request_id = ++impl_->request_id_;
  return impl_->api_->ReqOrderInsert(&field, request_id) == 0 ? request_id : -1;
}

bool TraderSdkAdapter::logged_in() const noexcept {
  return impl_ != nullptr && impl_->logged_in_.load(std::memory_order_acquire);
}

std::string TraderSdkAdapter::trading_day() const {
  return impl_ == nullptr ? std::string{} : impl_->trading_day_;
}

}  // namespace qft::trade_ctp_sdk
