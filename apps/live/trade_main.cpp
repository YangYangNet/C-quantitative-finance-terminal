// 交易侧命令行入口：`--feed sim` 完全离线跑通「下单 → 回报 → 审计落库 → 重启恢复」。
// `--feed ctp` 在编译了 SDK/桩后走同一套 OMS 投影：风控 → 报单 → 回报落库 →
// 等终态 → 查单对账；没等到终态一律非零退出，不虚报闭环。
#include <qft/core/decimal.hpp>
#include <qft/core/result.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/domain/risk_gate.hpp>
#include <qft/simtrade/sim_trader.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#ifdef QFT_HAS_TRADE_CTP_SDK
#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

namespace {

#ifdef QFT_HAS_TRADE_CTP_SDK
namespace sdk = qft::trade_ctp_sdk;
#endif
namespace tc = qft::trade_ctp;
using qft::domain::Order;
using qft::domain::OrderEvent;
using qft::domain::OrderEventData;
using qft::domain::OrderId;
using qft::domain::Timestamp;
using qft::simtrade::OrderRequest;
using qft::simtrade::Scenario;
using qft::simtrade::ScenarioKind;
using qft::simtrade::Tick;
using qft::storage::OrderStore;

constexpr std::int64_t kDemoTsNs = 1765000000000000000LL;
constexpr std::int64_t kScale = qft::domain::Decimal::kScale;

Timestamp demo_ts() noexcept { return Timestamp{std::chrono::nanoseconds{kDemoTsNs}}; }

Timestamp now_ts() {
  return Timestamp{std::chrono::nanoseconds(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count())};
}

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

bool required_int(int argc, char** argv, std::string_view name, std::int64_t& out,
                  std::string_view error) {
  const std::string value = option(argc, argv, name);
  if (value.empty()) {
    std::cerr << "实盘模式必须显式提供 " << name << "：" << error << "\n";
    return false;
  }
  try {
    std::size_t used = 0;
    const long long parsed = std::stoll(value, &used);
    if (used != value.size()) throw std::invalid_argument{"trailing"};
    out = static_cast<std::int64_t>(parsed);
    return true;
  } catch (const std::exception&) {
    std::cerr << name << " 不是整数: " << value << "\n";
    return false;
  }
}

int optional_int(int argc, char** argv, std::string_view name, int fallback, int min_value) {
  const std::string value = option(argc, argv, name);
  if (value.empty()) return fallback;
  try {
    std::size_t used = 0;
    const long long parsed = std::stoll(value, &used);
    if (used != value.size() || parsed < min_value || parsed > std::numeric_limits<int>::max()) {
      throw std::invalid_argument{"range"};
    }
    return static_cast<int>(parsed);
  } catch (const std::exception&) {
    std::cerr << name << " 必须是 >= " << min_value << " 的整数: " << value << "\n";
    return -1;
  }
}

// 委托价与最新价都必须走与领域层相同的 1e-8 定点解析：
// stoll("3100.5") 会在尾随字符处失败，不能让 CLI 和领域层对同一字符串有不同解释。
bool required_fixed_point_price(int argc, char** argv, std::string_view name,
                                std::int64_t& raw) {
  const std::string value = option(argc, argv, name);
  if (value.empty()) {
    std::cerr << "实盘模式必须显式提供 " << name << "：价格不能用默认值代替行情\n";
    return false;
  }
  auto parsed = qft::core::Decimal::parse(value);
  if (!parsed || parsed->raw() <= 0) {
    std::cerr << name << " 不是合法定点价格: " << value << "\n";
    return false;
  }
  raw = parsed->raw();
  return true;
}

bool required_price(int argc, char** argv, std::int64_t& raw) {
  return required_fixed_point_price(argc, argv, "--price", raw);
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

  std::map<OrderId, Order> online;
  for (const OrderEvent& event : received) {
    const auto req_it = trader.submitted_requests().find(event.order_id);
    if (req_it == trader.submitted_requests().end()) continue;
    auto [it, inserted] = online.try_emplace(
        event.order_id, qft::simtrade::make_sim_order(event.order_id, req_it->second, demo_ts()));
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

#ifdef QFT_HAS_TRADE_CTP_SDK
// 极简 OMS：把适配器回报投影到 domain 状态机并逐条落 SQLite。
// 真实 OMS 会有更多路由，这里只覆盖"一笔订单的审计闭环"这条最小路径。
struct CtpOms {
  OrderStore& store;
  std::map<OrderId, Order> orders;
  qft::domain::EventSeq next_seq{1};
  std::function<void()> request_account_refresh{};
  std::mutex mu;
  std::condition_variable cv;
  bool terminal{false};
  bool failed{false};
  std::size_t persisted_events{0};

  void project(OrderId id, OrderEventData data) {
    OrderEvent event;
    {
      std::lock_guard<std::mutex> lock(mu);
      if (failed) return;
      auto it = orders.find(id);
      if (it == orders.end()) return;  // 未绑定回报不进 OMS
      Order& order = it->second;
      // 查单结果是权威状态：内存里还在途时先合法迁移到 Unknown，再按查询确认。
      if (const auto* query = std::get_if<qft::domain::QueryEvent>(&data)) {
        if (!order.is_terminal() && order.status != qft::domain::OrderStatus::Unknown) {
          append_locked(order, qft::domain::TimeoutEvent{});
        }
        if (order.is_terminal() && query->confirmed != order.status) {
          failed = true;
          std::cerr << "对账不一致: 本地=" << status_text(order) << " 柜台="
                    << qft::domain::order_status_name(query->confirmed) << "\n";
          cv.notify_all();
          return;
        }
      }
      append_locked(order, std::move(data));
      // 成交/撤单/拒单改变了可用资金与持仓：请求一次节流刷新。
      // 只置 SDK 的原子标志，不在回报回调里直接重入 CTP 查询。
      const bool account_dirty =
          order.status == qft::domain::OrderStatus::Filled ||
          order.status == qft::domain::OrderStatus::PartiallyFilled ||
          order.status == qft::domain::OrderStatus::Canceled ||
          order.status == qft::domain::OrderStatus::Rejected;
      if (account_dirty && request_account_refresh) request_account_refresh();
      if (order.is_terminal()) terminal = true;
      cv.notify_all();
    }
  }

  bool wait_terminal(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                       [this] { return terminal || failed; }) &&
           terminal && !failed;
  }

  bool wait_canceled(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] {
      if (failed || orders.empty()) return false;
      return orders.begin()->second.status == qft::domain::OrderStatus::Canceled;
    });
  }

  // 撤单前必须先问一句：这笔单是不是已经到终态了。
  // 已经成交/撤单/拒单的单再打撤单，领域层会判"非法状态迁移 Filled --cancel--> ?"，
  // 整轮运行被判失败——把"已经结束"当成"需要结束"。
  bool is_terminal(OrderId id) {
    std::lock_guard<std::mutex> lock(mu);
    const auto it = orders.find(id);
    return it != orders.end() && it->second.is_terminal();
  }

 private:
  void append_locked(Order& order, OrderEventData data) {
    const OrderEvent event{next_seq++, order.id, now_ts(), std::move(data)};
    auto applied = qft::domain::apply_event(order, event);
    if (!applied) {
      failed = true;
      std::cerr << "OMS 投影失败 ref=" << order.id << ": " << applied.error().message << "\n";
      cv.notify_all();
      return;
    }
    auto written = store.write_batch({event}, {order});
    if (!written) {
      failed = true;
      std::cerr << "审计落库失败: " << written.error().message << "\n";
      cv.notify_all();
      return;
    }
    ++persisted_events;
  }
};
#endif

int run_ctp(int argc, char** argv, const std::filesystem::path& db_path) {
#ifndef QFT_HAS_TRADE_CTP_SDK
  (void)argc;
  (void)argv;
  (void)db_path;
  std::cerr << "--feed ctp 需要 QFT_BUILD_TRADE_CTP_SDK=ON（本机 SDK 或 release-ctp 桩 preset）；"
               "当前未启用。真实 SimNow 联调尚未完成。\n";
  return 2;
#else
  std::error_code ec;
  if (db_path.has_parent_path()) std::filesystem::create_directories(db_path.parent_path(), ec);

  auto opened = OrderStore::open(db_path);
  if (!opened) {
    std::cerr << "打开审计库失败: " << opened.error().message << "\n";
    return 2;
  }
  OrderStore store = std::move(*opened);

  sdk::TraderConfig config;
  config.front_address = option(argc, argv, "--front");
  config.flow_path = option(argc, argv, "--flow", "data/ctp_flow");
  config.broker_id = option(argc, argv, "--broker");
  config.investor_id = option(argc, argv, "--investor");
  config.password = option(argc, argv, "--password");
  config.app_id = option(argc, argv, "--app-id");
  config.auth_code = option(argc, argv, "--auth-code");
  if (const std::string value = option(argc, argv, "--account-refresh-ms"); !value.empty()) {
    config.account_refresh_ms = std::stoi(value);
  }
  const std::string instrument = option(argc, argv, "--instrument");
  const std::string exchange = option(argc, argv, "--exchange");
  const std::string client_tag = option(argc, argv, "--client-tag", "trade-ctp-1");
  // 不提供过期合约/价格的假默认值：实盘必须显式指定交易标的、交易所与报价。
  // --exchange 不能默认 SHFE：rb 是 SHFE、i 是 DCE、IF 是 CFFEX，猜错会被柜台拒单。
  if (config.front_address.empty() || config.broker_id.empty() || config.investor_id.empty() ||
      config.app_id.empty() || config.auth_code.empty() || instrument.empty() ||
      exchange.empty()) {
    std::cerr << "ctp 模式需要 --front --broker --investor --app-id --auth-code --instrument "
                 "--exchange\n";
    return 2;
  }

  std::int64_t price_raw = 0;
  std::int64_t qty = 0;
  std::int64_t multiplier = 0;
  std::int64_t equity = 0;
  std::int64_t available = 0;
  std::int64_t last_price_raw = 0;
  std::int64_t wait_ms = 30000;
  std::int64_t cancel_after_ms = 0;
  int cancel_timeout_ms = 3000;
  // --equity/--available 是 sim 模式的假账户参数；ctp 模式必须从柜台查询真快照，
  // 手填参数不得进入实盘风控（否则保证金/持仓/价格三条检查形同虚设）。
  if (has_flag(argc, argv, "--equity") || has_flag(argc, argv, "--available")) {
    std::cerr << "ctp 模式不接受 --equity/--available：权益与可用资金必须来自柜台查询\n";
    return 2;
  }
  if (!required_price(argc, argv, price_raw) ||
      !required_int(argc, argv, "--qty", qty, "必须指定手数") ||
      !required_int(argc, argv, "--multiplier", multiplier, "合约乘数来自合约表") ||
      !required_fixed_point_price(argc, argv, "--last-price", last_price_raw)) {
    return 2;
  }
  // 最新价不属于交易 API 的回报字段（它是行情侧职责），ctp 模式仍由调用方显式
  // 提供，但必须注明来源；不提供则拒单，不用委托价冒充最新价。
  if (last_price_raw <= 0) {
    std::cerr << "ctp 模式 --last-price 必须为正数（来自行情快照）：" << last_price_raw << "\n";
    return 2;
  }
  (void)equity;
  (void)available;
  if (const std::string value = option(argc, argv, "--wait-ms"); !value.empty()) wait_ms = std::stoll(value);
  if (const std::string value = option(argc, argv, "--cancel-after-ms"); !value.empty()) {
    cancel_after_ms = std::stoll(value);
  }
  cancel_timeout_ms = optional_int(argc, argv, "--cancel-timeout-ms", 3000, 1);
  if (cancel_timeout_ms < 0) return 2;
  // 严格模式：撤单未确认 / 对账告警必须让进程失败，而不是只打一行日志。
  const bool strict = has_flag(argc, argv, "--strict");

  const OrderId ref = 1;
  Order seed = qft::domain::make_order(
      ref, qft::domain::ClientOrderId{client_tag}, qft::domain::InstrumentId{1},
      qft::domain::Side::Buy, qft::domain::Offset::Open, qft::domain::OrderType::Limit,
      qft::domain::Qty{qty}, qft::domain::Price{qft::domain::Decimal::from_raw(price_raw)},
      demo_ts());  // 种子时间必须跨重启稳定，否则回放与快照的 updated_ts 不符
  const auto seed_factory = [&seed, &client_tag, &instrument](OrderId id, std::string_view tag,
                                                              std::string_view ins)
      -> qft::core::Result<Order> {
    // orders 表 instrument 存的是内部 InstrumentId 字符串（见 order_store），
    // 交易所合约代码 instrument 只用于 CTP 报单，不参与快照比对。
    if (id != seed.id || tag != client_tag || ins != std::to_string(seed.instrument)) {
      return qft::core::Result<Order>::fail(qft::core::make_error(
          qft::core::Status::internal_error,
          "审计库含本入口不认识的订单，拒绝带病恢复: client=" + std::string{tag}));
    }
    return qft::core::Result<Order>::ok(seed);
  };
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

  CtpOms oms{store};
  oms.orders = recovered->orders;
  auto existing_events = store.load_events();
  if (!existing_events) {
    std::cerr << "读取事件失败: " << existing_events.error().message << "\n";
    return 2;
  }
  for (const auto& event : *existing_events) {
    oms.next_seq = std::max(oms.next_seq, static_cast<qft::domain::EventSeq>(event.seq + 1));
  }
  if (oms.orders.empty()) oms.orders.emplace(ref, seed);
  int cancel_unconfirmed = 0;
  int recon_warn = 0;
  const auto print_cancel_summary = [&] {
    if (cancel_after_ms > 0) {
      std::cerr << "撤单未确认数=" << cancel_unconfirmed << "\n";
    }
  };

  tc::OrderBinding binding;
  sdk::TraderSdkAdapter adapter{
      config, binding,
      [&oms](const sdk::Report& report) { oms.project(report.first, report.second); },
      [](const sdk::SessionStatus& status) {
        std::cerr << "[ctp-session] " << sdk::session_state_name(status.state) << " "
                  << status.message << "\n";
      }};
  oms.request_account_refresh = [&adapter] { adapter.request_account_refresh(); };
  if (!adapter.start(10000)) {
    std::cerr << "CTP 认证/登录/结算确认未完成或超时，当前状态="
              << sdk::session_state_name(adapter.state()) << "\n";
    return 2;
  }

  std::string order_ref = option(argc, argv, "--order-ref");
  if (order_ref.empty()) {
    tc::OrderRefAllocator allocator{adapter.max_order_ref()};
    order_ref = allocator.next();
  }
  if (!binding.bind(order_ref, ref, qft::domain::ClientOrderId{client_tag})) {
    std::cerr << "OrderRef 绑定失败: " << order_ref << "\n";
    return 2;
  }
  std::cout << "会话就绪 trading_day=" << adapter.trading_day() << " OrderRef=" << order_ref
            << "\n";

  if (oms.orders.empty() || oms.orders.begin()->second.status == qft::domain::OrderStatus::Created) {
    // 事前风控在这里执行：适配器/翻译层只是调用方，不替业务跳过检查。
    qft::domain::risk_gate::RiskRequest risk;
    risk.live = true;
    risk.client_id = qft::domain::ClientOrderId{client_tag};
    risk.instrument = seed.instrument;
    risk.side = seed.side;
    risk.offset = seed.offset;
    risk.type = seed.type;
    risk.qty = seed.qty;
    risk.qty_multiplier = multiplier;
    risk.price = seed.price;
    // 权益/可用/保证金/持仓必须来自柜台。缺任一快照一律拒单并落 RejectEvent，
    // 绝不用 0 或命令行假值兜底——那会让风控三条检查形同虚设。
    if (adapter.query_account() < 0 || adapter.query_positions() < 0 ||
        !adapter.wait_queries_done(5000)) {
      std::cerr << "柜台资金/持仓查询未完成，拒绝带病下单\n";
      oms.project(ref, qft::domain::RejectEvent{"柜台资金/持仓查询未完成"});
      return 2;
    }
    const sdk::AccountSnapshotData snap = adapter.account_snapshot();
    if (!snap.valid()) {
      std::cerr << "柜台账户快照无效 account_error=" << snap.account_error
                << " positions_error=" << snap.positions_error << "，拒绝下单\n";
      oms.project(ref, qft::domain::RejectEvent{"柜台账户快照无效"});
      return 2;
    }
    qft::domain::risk_gate::AccountSnapshot account;
    account.equity = qft::domain::Money{qft::domain::Decimal::from_raw(snap.equity_raw)};
    account.available = qft::domain::Money{qft::domain::Decimal::from_raw(snap.available_raw)};
    account.margin_used =
        qft::domain::Money{qft::domain::Decimal::from_raw(snap.margin_used_raw)};
    account.last_price =
        qft::domain::Price{qft::domain::Decimal::from_raw(last_price_raw)};
    // 持仓以交易所合约代码为键；本 CLI 只交易 --instrument 一个标的，
    // 其余合约的持仓不映射到内部 InstrumentId，避免把别的品种当成 rb 的持仓。
    for (const auto& [ins, position_qty] : snap.positions) {
      if (ins == instrument) account.positions[seed.instrument] = qft::domain::Qty{position_qty};
    }
    account.live_trading_enabled = true;
    for (const auto& [id, order] : oms.orders) {
      // 尚未落库的本次订单不能把自己当成"重复 ClientOrderId"。
      if (id == ref || order.client_id == seed.client_id) continue;
      if (!order.is_terminal()) account.active_client_ids.push_back(order.client_id);
    }
    const auto decision = qft::domain::risk_gate::check(risk, account);
    if (const auto* reject = qft::domain::risk_gate::rejected(decision)) {
      std::cerr << "风控拒单: " << reject->reason << "\n";
      oms.project(ref, qft::domain::RejectEvent{reject->reason});
      return 2;
    }

    auto input = tc::ReportTranslator::to_input_order(seed, order_ref, instrument, config.broker_id,
                                                      config.investor_id);
    if (!input) {
      std::cerr << "报单翻译失败: " << input.error().message << "\n";
      // 本地失败也要落拒因，不能让审计表留下孤立的 Created。
      oms.project(ref, qft::domain::RejectEvent{input.error().message});
      return 2;
    }
    input->exchange_id = exchange;  // 交易所必须显式提供，不能默认 SHFE。
    // 命令侧事件由调用方写：风控过后 Submit/Sent，柜台回报才可能 Ack/AckFill。
    oms.project(ref, qft::domain::SubmitEvent{});
    oms.project(ref, qft::domain::SentEvent{});
    const int request_id = adapter.submit(*input);
    if (request_id < 0) {
      std::cerr << "ReqOrderInsert 未提交\n";
      // 请求没发出去同样是拒单，必须落 RejectEvent，否则 DB 里停在 Submitted。
      oms.project(ref, qft::domain::RejectEvent{"ReqOrderInsert 未提交"});
      return 2;
    }
    std::cout << "报单请求号=" << request_id << "\n";
    if (cancel_after_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(cancel_after_ms));
      if (oms.is_terminal(ref)) {
        // 已经到终态的单不需要撤单：往终态单打撤单会让领域层判"非法状态迁移
        // Filled --cancel--> ?"，整轮运行被判失败——把"已经结束"当成"需要结束"。
        std::cerr << "撤单跳过：订单已到终态\n";
      } else {
        sdk::CancelRequest cancel;
        cancel.order_ref = order_ref;
        cancel.exchange_id = exchange;
        cancel.instrument = instrument;
        const auto entry = binding.find_by_ref(order_ref);
        if (entry) {
          cancel.order_sys_id = entry->order_sys_id;
          cancel.front_id = entry->front_id;
          cancel.session_id = entry->session_id;
        }
        // 撤单命令事件只落一次；重试是同一个撤单意图，不能重复推进状态机。
        oms.project(ref, qft::domain::CancelEvent{});
        bool confirmed = false;
        for (int attempt = 1; attempt <= 3 && !confirmed; ++attempt) {
          if (adapter.cancel(cancel) < 0) {
            std::cerr << "撤单请求未提交 attempt=" << attempt << "\n";
            break;
          }
          const sdk::CancelAckResult ack = adapter.wait_cancel_ack(cancel_timeout_ms);
          confirmed = ack == sdk::CancelAckResult::Accepted || oms.wait_canceled(0);
          if (!confirmed && attempt < 3) {
            std::cerr << "撤单未确认 attempt=" << attempt << "，重试\n";
          }
        }
        if (!confirmed) ++cancel_unconfirmed;
      }
    }
    if (!oms.wait_terminal(static_cast<int>(wait_ms))) {
      std::cerr << "未在 " << wait_ms << "ms 内等到终态，不宣称闭环\n";
      print_cancel_summary();
      return 2;
    }
    print_cancel_summary();
  }

  // 启动/重启都查单对账：查成交补历史成交价，QueryEvent 交给 OMS 核对终态。
  if (adapter.query_orders() < 0 || adapter.query_trades() < 0 || !adapter.wait_queries_done(5000)) {
    std::cerr << "查单/查成交未完成，不能认定对账通过\n";
    print_cancel_summary();
    return 2;
  }
  const auto counter_orders = adapter.queried_orders();
  {
    std::lock_guard<std::mutex> lock(oms.mu);
    if (oms.failed) {
      print_cancel_summary();
      return 2;
    }
    // 反向告警：本地认为还在途，但柜台查单里没有对应 OrderRef，不能被 QueryEvent 静默放过。
    for (const auto& [id, order] : oms.orders) {
      if (order.is_terminal()) continue;
      const auto entry = binding.find_by_local(id);
      if (!entry) continue;
      const bool found = std::any_of(
          counter_orders.begin(), counter_orders.end(),
          [&](const tc::CtpOrderField& counter) { return counter.order_ref == entry->order_ref; });
      if (!found) {
        ++recon_warn;
        std::cerr << "[recon-warn] 本地在途但柜台查无此单 ref=" << entry->order_ref
                  << " status=" << status_text(order) << "\n";
      }
    }
    // 终态 Expired 与柜台仍挂单互斥：这不是"告警"，必须拒绝宣称对账通过。
    const Order& local = oms.orders.begin()->second;
    if (local.status == qft::domain::OrderStatus::Expired) {
      const auto entry = binding.find_by_local(ref);
      if (entry) {
        for (const auto& counter : counter_orders) {
          if (counter.order_ref != entry->order_ref ||
              !tc::is_open_order_status(counter.order_status)) {
            continue;
          }
          std::cerr << "本地终态 Expired 但柜台仍查到挂单 ref=" << counter.order_ref
                    << " status=" << counter.order_status << "\n";
          print_cancel_summary();
          return 2;
        }
      }
    }
    std::cout << "审计落库 " << oms.persisted_events << " 条事件；最终状态 "
              << status_text(local) << " filled=" << local.filled.v << " avg="
              << local.avg_fill_price.raw() << " cancel_unconfirmed=" << cancel_unconfirmed
              << " recon_warn=" << recon_warn << "\n";
  }
  // 严格模式：撤单未确认或对账告警都不算通过。以前这两种情况只打印一行字，
  // 退出码仍是 0，冒烟脚本只看退出码就会把"撤单三次没确认""柜台查无此单"
  // 当成 PASS——那是把不确定当确定。
  if (strict && (cancel_unconfirmed > 0 || recon_warn > 0)) {
    std::cerr << "严格模式失败：撤单未确认 " << cancel_unconfirmed << "，对账告警 "
              << recon_warn << "\n";
    return 3;
  }
  return 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  if (has_flag(argc, argv, "--help")) {
    std::cout << "用法: qft-trade [--feed sim|ctp] [--db <path>] [--front ... --broker ... "
                 "--investor ... --app-id ... --auth-code ... --instrument ... --exchange ... "
                 "--price ... --qty ... --multiplier ... --last-price ...] "
                 "[--account-refresh-ms <n>] [--cancel-after-ms <n>] [--cancel-timeout-ms <n>] "
                 "[--strict]\n"
                 "  ctp 模式的权益/可用/保证金/持仓从柜台查询；--equity/--available 仅 sim 模式可用\n"
                 "  --price/--last-price 都用定点解析（支持 3100.5）；--exchange 必填，不再默认 SHFE\n"
                 "  --strict：撤单未确认或对账告警时以退出码 3 失败（默认只告警不失败）\n";
    return 0;
  }
  const std::string feed = option(argc, argv, "--feed", "sim");
  const std::filesystem::path db_path = option(argc, argv, "--db", "data/orders.db");
  if (feed == "sim") return run_sim(db_path);
  if (feed == "ctp") return run_ctp(argc, argv, db_path);
  std::cerr << "未知 --feed: " << feed << "\n";
  return 2;
}
