// 交易侧命令行入口：`--feed sim` 完全离线跑通「下单 → 回报 → 审计落库 → 重启恢复」。
// `--feed ctp` 在编译了 SDK/桩后走同一套 OMS 投影：风控 → 报单 → 回报落库 →
// 等终态 → 查单对账；没等到终态一律非零退出，不虚报闭环。
#include <qft/core/decimal.hpp>
#include <qft/core/guard.hpp>
#include <qft/core/result.hpp>
#include <qft/domain/order.hpp>
#include <qft/domain/order_event.hpp>
#include <qft/domain/risk_gate.hpp>
#include <qft/simtrade/sim_trader.hpp>
#include <qft/storage/order_store.hpp>
#include <qft/trade_ctp/daily_report.hpp>
#include <qft/trade_ctp/order_binding.hpp>
#include <qft/trade_ctp/reconciliation.hpp>
#include <qft/trade_ctp/report_translator.hpp>

#ifdef QFT_HAS_TRADE_CTP_SDK
#include <qft/trade_ctp_sdk/trader_sdk_adapter.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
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

// sim 剧本里的 InstrumentId 是夹具编号，不是合约代码。审计表要给人看，
// 启动时必须把 id -> 可读代码登记进 instrument_refs；实盘用 --instrument 真值。
struct DemoInstrumentRef {
  qft::domain::InstrumentId id;
  const char* symbol;
  const char* exchange;
};

constexpr DemoInstrumentRef kDemoInstrumentRefs[]{
    {1, "rb2610", "SHFE"}, {2, "IF2610", "CFFEX"}, {3, "cu2610", "SHFE"}};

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
  for (const DemoInstrumentRef& ref : kDemoInstrumentRefs) {
    auto saved_ref = store.save_instrument_ref(ref.id, ref.symbol, ref.exchange);
    if (!saved_ref) {
      std::cerr << "登记合约代码失败: " << saved_ref.error().message << "\n";
      return 2;
    }
  }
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

  // 撤单前必须问一句状态机：现在该不该撤、该不该发、还是该等。
  // 判定来自 domain 的 cancel_action_for（命令 × 状态表），不是这里手写的 if：
  // 手写分支会漏格子——"已成交的单又被发撤单"就是这么来的，领域层会判
  // "非法状态迁移 Filled --cancel--> ?"，整轮运行被判失败。
  qft::domain::CancelAction cancel_action(OrderId id) {
    std::lock_guard<std::mutex> lock(mu);
    const auto it = orders.find(id);
    if (it == orders.end()) return qft::domain::CancelAction::Skip;
    return qft::domain::cancel_action_for(it->second.status);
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

// CTP 成交价是 double，转成 1e-8 定点 raw（与适配器的口径一致）。
std::int64_t price_to_raw(double price) {
  if (!std::isfinite(price)) return 0;
  return static_cast<std::int64_t>(std::llround(price * 100000000.0));
}

std::string now_iso() {
  const std::time_t seconds = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm parts{};
  localtime_s(&parts, &seconds);
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &parts);
  return buffer;
}

// 已实现盈亏：平仓单与开仓单按品种 FIFO 配对。
// 配不上的平仓量不猜盈亏，单独计数（日报里的 unmatched_closing_qty）。
std::int64_t realized_pnl(const std::map<OrderId, Order>& orders, std::int64_t multiplier,
                          std::int64_t& unmatched) {
  unmatched = 0;
  std::int64_t pnl = 0;
  // 品种 -> (开仓均价 raw, 余量手数)
  std::map<std::string, std::vector<std::pair<std::int64_t, std::int64_t>>> lots;
  std::vector<const Order*> closers;
  for (const auto& [id, order] : orders) {
    if (order.filled.v <= 0) continue;
    if (order.offset == qft::domain::Offset::Open) {
      lots[std::to_string(order.instrument)].push_back({order.avg_fill_price.raw(), order.filled.v});
    } else {
      closers.push_back(&order);
    }
  }
  for (const Order* closer : closers) {
    std::int64_t remaining = closer->filled.v;
    auto& queue = lots[std::to_string(closer->instrument)];
    for (auto& lot : queue) {
      if (remaining <= 0) break;
      const std::int64_t matched = std::min(remaining, lot.second);
      const std::int64_t price_delta =
          qft::core::saturated_sub(closer->avg_fill_price.raw(), lot.first);
      pnl = qft::core::saturated_add(
          pnl, qft::core::saturated_mul(qft::core::saturated_mul(price_delta, matched), multiplier));
      lot.second -= matched;
      remaining -= matched;
    }
    unmatched += remaining;
  }
  return pnl;
}

// 结算对账 + 日报：收盘后（或夜盘开始前）跑一次。只查柜台、只比账，不下单。
// 差异必须让进程非零退出（拒单停摆）：明细落 logs/recon-YYYYMMDD.log，
// 日报落 SQLite(daily_reports) 与 logs/daily-YYYYMMDD.md。
int run_reconcile(sdk::TraderSdkAdapter& adapter, CtpOms& oms, OrderStore& store,
                   const std::string& instrument, std::int64_t multiplier, double fee_rate,
                   const std::filesystem::path& log_dir) {
  if (adapter.query_orders() < 0 || adapter.query_trades() < 0 || adapter.query_account() < 0 ||
      adapter.query_positions() < 0 || !adapter.wait_queries_done(5000)) {
    std::cerr << "对账所需的柜台查询未完成，不能出对账结论\n";
    return 2;
  }
  const sdk::AccountSnapshotData snap = adapter.account_snapshot();
  if (!snap.valid()) {
    std::cerr << "柜台账户快照无效 account_error=" << snap.account_error
              << " positions_error=" << snap.positions_error << "，不能出对账结论\n";
    return 2;
  }

  // 本地投影：从持久化事件里取每笔成交（FillEvent 带 broker_trade_id 与累计量）。
  // 用 TradeID 做比对键：它跨重启仍然对得上（OrderRef 只存在于进程内 binding，
  // 重启后就没了，拿它比对必然全成"柜台多一笔"）。
  std::vector<tc::ReconEntry> local;
  {
    auto events = store.load_events();
    if (!events) {
      std::cerr << "读取本地事件失败: " << events.error().message << "\n";
      return 2;
    }
    std::map<OrderId, std::int64_t> last_cumulative;
    for (const OrderEvent& event : *events) {
      const auto* fill = std::get_if<qft::domain::FillEvent>(&event.data);
      if (fill == nullptr || fill->broker_trade_id.empty()) continue;
      const std::int64_t previous = last_cumulative[event.order_id];
      const std::int64_t delta = fill->cumulative_qty.v - previous;
      last_cumulative[event.order_id] = fill->cumulative_qty.v;
      if (delta <= 0) continue;  // 累计量没增长的旧回报不重复计
      local.push_back(tc::ReconEntry{fill->broker_trade_id, instrument, delta});
    }
  }
  // 柜台投影：查成交回来的每笔成交（Volume 是该笔的增量手数）。
  std::vector<tc::ReconEntry> counter;
  for (const auto& trade : adapter.queried_trades()) {
    counter.push_back(tc::ReconEntry{trade.trade_id, trade.instrument, trade.volume});
  }
  const std::vector<tc::ReconDiff> diffs = tc::reconcile_orders(local, counter);

  // 日报输入：成交取柜台的原始成交行；持仓与资金取柜台快照。
  std::vector<tc::DailyFill> fills;
  for (const auto& trade : adapter.queried_trades()) {
    fills.push_back(tc::DailyFill{trade.order_ref, trade.instrument, trade.volume,
                                  price_to_raw(trade.price), false});
  }
  std::vector<tc::DailyPosition> positions;
  for (const auto& [instrument_id, qty] : snap.positions) {
    positions.push_back(tc::DailyPosition{instrument_id, qty});
  }
  std::int64_t unmatched = 0;
  std::int64_t realized = 0;
  {
    std::lock_guard<std::mutex> lock(oms.mu);
    realized = realized_pnl(oms.orders, multiplier, unmatched);
  }

  tc::DailyReportInput input;
  input.trading_day = adapter.trading_day();
  input.fills = fills;
  input.positions = positions;
  input.final_equity_raw = snap.equity_raw;
  input.available_raw = snap.available_raw;
  input.margin_raw = snap.margin_used_raw;
  input.multiplier = multiplier;
  input.fee_rate = fee_rate;
  input.realized_pnl_raw = realized;
  input.unmatched_closing_qty = unmatched;
  input.recon_diffs = static_cast<int>(diffs.size());
  const tc::DailyReport report = tc::build_daily_report(input);
  const std::string json = tc::daily_report_json(report);
  const std::string markdown = tc::daily_report_markdown(report);

  auto saved = store.save_daily_report(report.trading_day, json);
  if (!saved) {
    std::cerr << "日报写入 SQLite 失败: " << saved.error().message << "\n";
    return 2;
  }
  std::error_code ec;
  std::filesystem::create_directories(log_dir, ec);
  const std::filesystem::path report_path = log_dir / ("daily-" + report.trading_day + ".md");
  {
    std::ofstream out(report_path, std::ios::binary | std::ios::trunc);
    if (!out) {
      std::cerr << "日报 markdown 写入失败: " << report_path.string() << "\n";
      return 2;
    }
    out << markdown;
  }
  const std::filesystem::path recon_path = log_dir / ("recon-" + report.trading_day + ".log");
  {
    std::ofstream out(recon_path, std::ios::binary | std::ios::app);
    if (!out) {
      std::cerr << "对账日志写入失败: " << recon_path.string() << "\n";
      return 2;
    }
    out << "# run " << now_iso() << " diffs=" << diffs.size() << "\n";
    for (const tc::ReconDiff& diff : diffs) out << tc::format_recon_diff(diff) << "\n";
  }
  for (const tc::ReconDiff& diff : diffs) {
    std::cerr << tc::format_recon_diff(diff) << "\n";
  }
  std::cout << "对账完成 trading_day=" << report.trading_day << " diffs=" << diffs.size()
            << " 成交笔数=" << report.fill_count << " 日报=" << report_path.string() << "\n";
  // 有差异就不许继续交易：非零退出，让调度器停摆等人处理。
  return diffs.empty() ? 0 : 4;
}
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
  // 单次登录探测：只走到会话 Ready 就退出，不下单、不查询、不出日报。
  // 换密码/换环境后用一次登录确认凭据是否有效，不消耗额外的锁定次数。
  const bool probe_only = has_flag(argc, argv, "--probe");
  // --equity/--available 是 sim 模式的假账户参数；ctp 模式必须从柜台查询真快照，
  // 手填参数不得进入实盘风控。拦截必须先于探测早退：否则 --probe --equity 会被
  // 静默接受，让人误以为探测走过了完整校验。
  if (has_flag(argc, argv, "--equity") || has_flag(argc, argv, "--available")) {
    std::cerr << "ctp 模式不接受 --equity/--available：权益与可用资金必须来自柜台查询\n";
    return 2;
  }
  // 不提供过期合约/价格的假默认值：实盘必须显式指定交易标的、交易所与报价。
  // --exchange 不能默认 SHFE：rb 是 SHFE、i 是 DCE、IF 是 CFFEX，猜错会被柜台拒单。
  if (config.front_address.empty() || config.broker_id.empty() || config.investor_id.empty() ||
      config.app_id.empty() || config.auth_code.empty() || instrument.empty() ||
      exchange.empty()) {
    std::cerr << "ctp 模式需要 --front --broker --investor --app-id --auth-code --instrument "
                 "--exchange\n";
    return 2;
  }

  // 单次登录探测：在打开审计库之前完成。探测只验证凭据是否有效，不应受账本历史
  // 内容影响——手工 --probe --db data/orders.db 复用真库时，账本里可能有别的入口
  // 写的订单，走 recover_orders 会误报"审计库含本入口不认识的订单"而 return 2。
  // 这里用独立的空 binding 与 no-op sink 构造最小 adapter，登录后即退出。
  if (probe_only) {
    tc::OrderBinding probe_binding;
    sdk::TraderSdkAdapter probe_adapter{config, probe_binding,
                                        [](const sdk::Report&) {},
                                        [](const sdk::SessionStatus& status) {
                                          std::cerr << "[ctp-session] "
                                                    << sdk::session_state_name(status.state)
                                                    << " " << status.message << "\n";
                                        }};
    if (!probe_adapter.start(10000)) {
      std::cerr << "CTP 认证/登录/结算确认未完成或超时，当前状态="
                << sdk::session_state_name(probe_adapter.state()) << "\n";
      return 2;
    }
    // start() 成功即证明认证、登录与结算确认都走完了；这一行是探测的唯一判据。
    // 不查单、不下单，避免探测本身制造审计事件或产生"柜台多一笔"的假差异。
    std::cout << "登录探测通过 trading_day=" << probe_adapter.trading_day()
              << " max_order_ref=" << probe_adapter.max_order_ref() << "\n";
    return 0;
  }

  // 探测分支已提前返回，从这里往下都是真正的交易/对账流程；此时才打开账本。
  std::error_code ec;
  if (db_path.has_parent_path()) std::filesystem::create_directories(db_path.parent_path(), ec);
  auto opened = OrderStore::open(db_path);
  if (!opened) {
    std::cerr << "打开审计库失败: " << opened.error().message << "\n";
    return 2;
  }
  OrderStore store = std::move(*opened);

  std::int64_t price_raw = 0;
  std::int64_t qty = 0;
  std::int64_t multiplier = 0;
  std::int64_t equity = 0;
  std::int64_t available = 0;
  std::int64_t last_price_raw = 0;
  std::int64_t wait_ms = 30000;
  std::int64_t cancel_after_ms = 0;
  int cancel_timeout_ms = 3000;
  // 交易参数必须显式给真值。!probe_only 是纵深防御：探测已在上游早退，走到这里
  // 恒为非探测；若有人误把早退块下移，这一条仍能避免探测被交易参数校验挡住。
  if (!probe_only &&
      (!required_price(argc, argv, price_raw) ||
       !required_int(argc, argv, "--qty", qty, "必须指定手数") ||
       !required_int(argc, argv, "--multiplier", multiplier, "合约乘数来自合约表") ||
       !required_fixed_point_price(argc, argv, "--last-price", last_price_raw))) {
    return 2;
  }
  // 最新价不属于交易 API 的回报字段（它是行情侧职责），ctp 模式仍由调用方显式
  // 提供，但必须注明来源；不提供则拒单，不用委托价冒充最新价。
  if (!probe_only && last_price_raw <= 0) {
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
  // 结算对账模式：只查柜台、只比账，不下单；差异必须让进程非零退出（拒单停摆）。
  const bool reconcile_only = has_flag(argc, argv, "--reconcile");
  double fee_rate = 0.0;
  if (const std::string value = option(argc, argv, "--fee-rate"); !value.empty()) {
    try {
      fee_rate = std::stod(value);
    } catch (const std::exception&) {
      std::cerr << "--fee-rate 不是数字: " << value << "\n";
      return 2;
    }
    if (!(fee_rate >= 0.0 && fee_rate < 1.0)) {
      std::cerr << "--fee-rate 必须在 [0, 1) 之间: " << value << "\n";
      return 2;
    }
  }

  const OrderId ref = 1;
  Order seed = qft::domain::make_order(
      ref, qft::domain::ClientOrderId{client_tag}, qft::domain::InstrumentId{1},
      qft::domain::Side::Buy, qft::domain::Offset::Open, qft::domain::OrderType::Limit,
      qft::domain::Qty{qty}, qft::domain::Price{qft::domain::Decimal::from_raw(price_raw)},
      demo_ts());  // 种子时间必须跨重启稳定，否则回放与快照的 updated_ts 不符
  auto saved_ref = store.save_instrument_ref(seed.instrument, instrument, exchange);
  if (!saved_ref) {
    std::cerr << "登记合约代码失败: " << saved_ref.error().message << "\n";
    return 2;
  }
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
  // 对账模式不造种子单：柜台没有它，比对只会产出假差异。
  if (oms.orders.empty() && !reconcile_only) oms.orders.emplace(ref, seed);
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

  if (reconcile_only) {
    // 只对账不下单：差异落 logs/recon-YYYYMMDD.log，日报落 SQLite 与 markdown，
    // 有差异以退出码 4 停摆，等人处理后再继续交易。
    return run_reconcile(adapter, oms, store, instrument, multiplier, fee_rate,
                         std::filesystem::path{"logs"});
  }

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
      // 撤单决策查状态机的"命令 × 状态"表，不在这里手写 if。
      // 三种动作：Send 真的撤；Skip 幂等 no-op（已终态/撤单已在途/还没报单）；
      // Wait 表示还没到可撤状态（未受理或状态未知）——此时既不能撤也不该把
      // 运行判失败，退回"没撤成"计数由上层决定。
      const qft::domain::CancelAction action = oms.cancel_action(ref);
      if (action == qft::domain::CancelAction::Skip) {
        std::cerr << "撤单跳过：状态机判定当前状态无需撤单\n";
      } else if (action == qft::domain::CancelAction::Wait) {
        std::cerr << "撤单未发：状态机判定当前状态尚未可撤\n";
        ++cancel_unconfirmed;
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
                 "  --strict：撤单未确认或对账告警时以退出码 3 失败（默认只告警不失败）\n"
                 "  --reconcile：只做结算对账与日报，不下单；有差异以退出码 4 停摆\n"
                 "  --probe：只登录到 Ready 就退出，验证凭据是否有效；不下单、不查询，消耗 1 次登录\n"
                 "           仅 --feed ctp 可用（sim 无会话），且先于账本打开，可安全复用 --db 真库\n"
                 "  --fee-rate <r>：单边费率（如 0.0005），日报手续费用，默认 0\n";
    return 0;
  }
  const std::string feed = option(argc, argv, "--feed", "sim");
  // --probe 探测的是 CTP 交易会话（认证/登录/结算确认），sim 模式没有会话，
  // 静默忽略会让人误以为"密码验过了"。显式拒绝，别让探测结论失真。
  if (has_flag(argc, argv, "--probe") && feed != "ctp") {
    std::cerr << "--probe 只允许 --feed ctp（当前 --feed " << feed
              << "）；sim 模式没有 CTP 会话，无法验证凭据\n";
    return 2;
  }
  const std::filesystem::path db_path = option(argc, argv, "--db", "data/orders.db");
  int code = 2;
  if (feed == "sim") {
    code = run_sim(db_path);
  } else if (feed == "ctp") {
    code = run_ctp(argc, argv, db_path);
  } else {
    std::cerr << "未知 --feed: " << feed << "\n";
    return 2;
  }
  // 上层对守卫的决策：运行期守卫发现了不变量违规（不该给终态单打撤单、
  // 状态先于 ready 发布、刷新间隔小于合并窗口……），就不能算"正常结束"。
  // 守卫本身只记录不中断，停不停由这一层决定——这里选择：非零退出码 + 现场。
  if (qft::core::guard_degraded()) {
    std::cerr << "运行期守卫触发 " << qft::core::guard_violation_count() << " 次，运行降级\n";
    for (const auto& violation : qft::core::guard_violations()) {
      std::cerr << "  [guard] tag=" << violation.tag << " file=" << violation.file << ":"
                << violation.line << " detail=" << violation.detail << "\n";
    }
    if (code == 0) code = 5;
  }
  return code;
}
