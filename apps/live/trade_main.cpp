// 交易侧命令行入口：`--feed sim` 完全离线跑通「下单 → 回报 → 审计落库 → 重启恢复」。
// --feed ctp 只在编译了可选 SDK 适配目标时可用；真实 SimNow 联调尚未完成。
#include <qft/core/result.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/simtrade/sim_trader.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#ifdef QFT_HAS_TRADE_CTP_SDK
#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

using qft::domain::Order;
using qft::domain::OrderEvent;
using qft::domain::OrderId;
using qft::domain::Timestamp;
using qft::simtrade::OrderRequest;
using qft::simtrade::Scenario;
using qft::simtrade::ScenarioKind;
using qft::simtrade::Tick;
using qft::storage::OrderStore;

// 固定的演示种子：重启后仍能用 client_tag 找回下单参数，重建恢复种子。
constexpr std::int64_t kDemoTsNs = 1765000000000000000LL;
constexpr std::int64_t kScale = qft::domain::Decimal::kScale;

Timestamp demo_ts() noexcept { return Timestamp{std::chrono::nanoseconds{kDemoTsNs}}; }

std::string option(int argc, char** argv, std::string_view name, std::string fallback = {}) {
  for (int i = 1; i + 1 < argc; ++i) {
    if (name == argv[i]) return argv[i + 1];
  }
  return fallback;
}

bool has_flag(int argc, char** argv, std::string_view flag) {
  for (int i = 1; i < argc; ++i) {
    if (flag == argv[i]) return true;
  }
  return false;
}

Scenario demo_scenario() {
  Scenario scenario;
  scenario.seed = 20261207;
  for (int i = 0; i < 3; ++i) {
    Tick tick;
    tick.ts = Timestamp{std::chrono::nanoseconds{kDemoTsNs + i * 1000000000LL}};
    tick.last = qft::domain::Price{qft::domain::Decimal::from_raw((3510 + i) * kScale)};
    scenario.ticks.push_back(tick);
  }
  for (int i = 0; i < 3; ++i) {
    OrderRequest req;
    req.kind = ScenarioKind::FullFill;
    req.instrument = qft::domain::InstrumentId{1 + static_cast<std::uint32_t>(i)};
    req.side = i == 2 ? qft::domain::Side::Sell : qft::domain::Side::Buy;
    req.offset = qft::domain::Offset::Open;
    req.type = qft::domain::OrderType::Limit;
    req.qty = qft::domain::Qty{2};
    req.limit = qft::domain::Price{qft::domain::Decimal::from_raw((3520 + i) * kScale)};
    req.submit_tick = 0;
    req.client_tag = "trade-sim-" + std::to_string(i + 1);
    scenario.requests.push_back(req);
  }
  return scenario;
}

std::map<std::string, OrderRequest> requests_by_tag(const Scenario& scenario) {
  std::map<std::string, OrderRequest> out;
  for (const OrderRequest& req : scenario.requests) out.emplace(req.client_tag, req);
  return out;
}

std::string status_text(const Order& order) {
  return std::string{qft::domain::order_status_name(order.status)};
}

int run_sim(const std::filesystem::path& db_path) {
  std::error_code ec;
  if (db_path.has_parent_path()) std::filesystem::create_directories(db_path.parent_path(), ec);

  auto opened = OrderStore::open(db_path);
  if (!opened) {
    std::cerr << "打开审计库失败: " << opened.error().message << "\n";
    return 2;
  }
  OrderStore store = std::move(*opened);
  const Scenario scenario = demo_scenario();
  const auto catalog = requests_by_tag(scenario);

  const auto seed_factory = [&catalog](OrderId ref, std::string_view client_tag,
                                       std::string_view) -> qft::core::Result<Order> {
    const auto it = catalog.find(std::string{client_tag});
    if (it == catalog.end()) {
      return qft::core::Result<Order>::fail(qft::core::make_error(
          qft::core::Status::internal_error, "演示目录缺少 client=" + std::string{client_tag}));
    }
    return qft::core::Result<Order>::ok(qft::simtrade::make_sim_order(ref, it->second, demo_ts()));
  };

  // 每次启动先恢复：快照与事件逐字段不符就拒绝继续交易。
  auto recovered = qft::storage::recover_orders(store, seed_factory);
  if (!recovered) {
    std::cerr << "恢复失败: " << recovered.error().message << "\n";
    return 2;
  }
  if (!recovered->ok()) {
    std::cerr << "账本不一致，拒绝启动:\n";
    for (const std::string& problem : recovered->problems) std::cerr << "  " << problem << "\n";
    return 2;
  }
  if (!recovered->orders.empty()) {
    std::cout << "已从 SQLite 恢复 " << recovered->orders.size() << " 笔订单，本轮不再重复下单\n";
    for (const auto& [ref, order] : recovered->orders) {
      std::cout << "  ref=" << ref << " client=" << order.client_id.view()
                << " status=" << status_text(order) << " filled=" << order.filled.v << "\n";
    }
    return 0;
  }

  std::vector<OrderEvent> received;
  qft::simtrade::SimTrader trader{
      {}, {}, [&received](const OrderEvent& event) { received.push_back(event); }};
  std::size_t next_request = 0;
  for (std::size_t i = 0; i < scenario.ticks.size(); ++i) {
    (void)trader.submit_due(scenario, i, next_request);
    trader.on_tick(scenario.ticks[i]);
  }
  trader.finalize(scenario.ticks.back());

  // OMS 镜像：用与恢复路径相同的种子函数投影事件，保证两边可比。
  std::map<OrderId, Order> online;
  for (const OrderEvent& event : received) {
    const auto req_it = trader.submitted_requests().find(event.order_id);
    if (req_it == trader.submitted_requests().end()) continue;
    auto [it, inserted] = online.try_emplace(
        event.order_id,
        qft::simtrade::make_sim_order(event.order_id, req_it->second, demo_ts()));
    (void)inserted;
    auto applied = qft::domain::apply_event(it->second, event);
    if (!applied) {
      std::cerr << "OMS 投影失败 ref=" << event.order_id << ": " << applied.error().message << "\n";
      return 2;
    }
  }

  std::vector<Order> snapshots;
  snapshots.reserve(online.size());
  for (const auto& [ref, order] : online) {
    (void)ref;
    snapshots.push_back(order);
  }
  auto written = store.write_batch(received, snapshots);
  if (!written) {
    std::cerr << "写入审计库失败: " << written.error().message << "\n";
    return 2;
  }

  std::cout << "写入 " << received.size() << " 条事件、" << snapshots.size()
            << " 条订单快照到 " << db_path.string() << "\n";
  for (const auto& [ref, order] : online) {
    std::cout << "  ref=" << ref << " client=" << order.client_id.view()
              << " status=" << status_text(order) << " filled=" << order.filled.v << "\n";
  }
  std::cout << "再次运行同一命令即可验证重启恢复\n";
  return 0;
}

int run_ctp(int argc, char** argv, const std::filesystem::path& db_path) {
#ifndef QFT_HAS_TRADE_CTP_SDK
  (void)argc;
  (void)argv;
  (void)db_path;
  std::cerr << "--feed ctp 需要 QFT_BUILD_TRADE_CTP_SDK=ON 且本机安装 CTP 交易 API；"
               "当前未启用。真实 SimNow 联调尚未完成。\n";
  return 2;
#else
  // 有 SDK 时也只做「翻译 + 发单 + 回报落库」；风控由调用方完成，状态机在 domain。
  auto opened = OrderStore::open(db_path);
  if (!opened) {
    std::cerr << "打开审计库失败: " << opened.error().message << "\n";
    return 2;
  }
  OrderStore store = std::move(*opened);

  qft::trade_ctp::OrderBinding binding;
  std::vector<OrderEvent> received;
  qft::trade_ctp_sdk::TraderConfig config;
  config.front_address = option(argc, argv, "--front");
  config.flow_path = option(argc, argv, "--flow", "data/ctp_flow");
  config.broker_id = option(argc, argv, "--broker");
  config.investor_id = option(argc, argv, "--investor");
  config.password = option(argc, argv, "--password");
  config.app_id = option(argc, argv, "--app-id");
  config.auth_code = option(argc, argv, "--auth-code");
  if (config.front_address.empty() || config.broker_id.empty() || config.investor_id.empty()) {
    std::cerr << "ctp 模式需要 --front --broker --investor（密码可用环境变量另行注入）\n";
    return 2;
  }

  const std::string instrument = option(argc, argv, "--instrument", "rb2601");
  const std::int64_t price_raw = std::stoll(option(argc, argv, "--price", "3500"));
  const std::int64_t qty = std::stoll(option(argc, argv, "--qty", "1"));
  const OrderId ref = 1;
  const auto client_tag = option(argc, argv, "--client-tag", "trade-ctp-1");
  Order order = qft::domain::make_order(
      ref, qft::domain::ClientOrderId{client_tag}, qft::domain::InstrumentId{1},
      qft::domain::Side::Buy, qft::domain::Offset::Open, qft::domain::OrderType::Limit,
      qft::domain::Qty{qty},
      qft::domain::Price{qft::domain::Decimal::from_raw(price_raw * kScale)}, demo_ts());
  const std::string order_ref = "1000001";
  if (!binding.bind(order_ref, ref, order.client_id)) return 2;

  const auto input = qft::trade_ctp::ReportTranslator::to_input_order(
      order, order_ref, instrument, config.broker_id, config.investor_id);
  if (!input) {
    std::cerr << "报单翻译失败: " << input.error().message << "\n";
    return 2;
  }

  qft::trade_ctp_sdk::TraderSdkAdapter adapter{
      config, binding,
      [](const qft::trade_ctp_sdk::Report&) {
        // 回报落库需要 OMS 分配 event_seq；真实联调前先在测试夹具里闭环。
      }};
  if (!adapter.start()) {
    std::cerr << "CTP 登录失败或超时\n";
    return 2;
  }
  const int request_id = adapter.submit(*input);
  std::cout << "CTP 报单请求号=" << request_id << " trading_day=" << adapter.trading_day()
            << "\n";
  // 回报的审计落库由 OMS 层负责，本入口不在这里伪造状态机（ADR-030）。
  (void)store;
  (void)received;
  return 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  if (has_flag(argc, argv, "--help")) {
    std::cout << "用法: qft-trade [--feed sim|ctp] [--db <path>] [--front ... --broker ... "
                 "--investor ...]\n";
    return 0;
  }
  const std::string feed = option(argc, argv, "--feed", "sim");
  const std::filesystem::path db_path = option(argc, argv, "--db", "data/orders.db");
  if (feed == "sim") return run_sim(db_path);
  if (feed == "ctp") return run_ctp(argc, argv, db_path);
  std::cerr << "未知 --feed: " << feed << "\n";
  return 2;
}
