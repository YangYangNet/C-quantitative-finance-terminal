#include "sandbox_worker.hpp"

#include <QDateTime>

#include <utility>
#include <vector>

#include "qft/core/decimal.hpp"

namespace {

qft::market::Quote to_quote(const QuoteEvent& ev) {
  qft::market::Quote q;
  q.ts = ev.ts;
  q.symbol = ev.symbol.toStdString();
  q.last = qft::core::price_from_raw(ev.last_raw);
  q.prev_close = qft::core::price_from_raw(ev.prev_close_raw);
  q.open = qft::core::price_from_raw(ev.last_raw);
  q.high = qft::core::price_from_raw(ev.high_raw);
  q.low = qft::core::price_from_raw(ev.low_raw);
  q.volume_lots = ev.volume_lots;
  q.turnover = qft::core::money_from_raw(ev.turnover_raw);
  q.quality = static_cast<std::uint16_t>(ev.quality);
  return q;
}

}  // namespace

SandboxWorker::SandboxWorker(QStringList symbols, QObject* parent)
    : QObject(parent), symbols_(std::move(symbols)) {}

SandboxWorker::~SandboxWorker() = default;

void SandboxWorker::begin() {
  qft::strategy::register_builtin_strategies();
  strategy_ = qft::strategy::StrategyRegistry::instance().create("ma_cross");
  if (!strategy_) {
    emit runtimeLog("无法创建模型 ma_cross");
    return;
  }

  const auto params = strategy_->schema().validate({{"fast", "5"}, {"slow", "20"}, {"lots", "100"}});
  if (!params.has_value()) {
    emit runtimeLog(QString::fromStdString("模型参数校验失败: " + params.error().message));
    return;
  }

  qft::strategy::RunConfig cfg;
  const auto cash = qft::core::Decimal::parse("10000000.00");
  cfg.initial_cash = qft::core::Money{cash.has_value() ? *cash : qft::core::Decimal{}};
  cfg.assumptions.slippage_bps = 2;
  cfg.assumptions.fee_bps = 3;
  cfg.timeframe = qft::market::Timeframe::m1;

  runner_ = std::make_unique<qft::strategy::SandboxRunner>(cfg, *strategy_, *params);
  if (auto started = runner_->start(); !started.has_value()) {
    emit runtimeLog(QString::fromStdString("沙盒启动失败: " + started.error().message));
    return;
  }
  emit runtimeLog("决策引擎已启动（虚拟资金 1000 万，不进市场）");
  emit_account();

  timer_ = new QTimer(this);
  connect(timer_, &QTimer::timeout, this, &SandboxWorker::poll);
  timer_->start(3000);
  poll();
}

void SandboxWorker::shutdown() {
  if (timer_) {
    timer_->stop();
    delete timer_;
    timer_ = nullptr;
  }
  if (runner_) {
    const auto stopped = runner_->stop();
    if (stopped.has_value()) emit runtimeLog("决策引擎已停止");
  }
}

void SandboxWorker::setDecisionRunning(bool running) {
  running_ = running;
  if (runner_) runner_->set_decision_running(running);
  emit runtimeLog(running ? "恢复决策：模型继续对新价格分析"
                          : "停止决策：不再产生新决策，行情与持仓盯市照常");
}

void SandboxWorker::poll() {
  if (!runner_) return;
  std::vector<std::string> requested;
  requested.reserve(static_cast<std::size_t>(symbols_.size()));
  for (const auto& s : symbols_) requested.push_back(s.toStdString());

  auto fetched = qft::market::fetch_tencent_quotes(requested);
  if (!fetched.has_value()) {
    const auto wait = backoff_.on_failure();
    emit statusEvent(QString::fromStdString("行情拉取失败，退避 " + std::to_string(wait) + " ms"),
                     false);
    emit runtimeLog(QString::fromStdString("拉取失败: " + fetched.error().message));
    return;
  }
  backoff_.on_success();
  emit statusEvent(QString::fromStdString("真实行情 · 延迟 " + std::to_string(fetched->latency_ms) +
                                          " ms"),
                   true);

  for (const auto& q : fetched->quotes) {
    QuoteEvent ev;
    ev.symbol = QString::fromStdString(q.symbol);
    ev.ts = q.ts;
    ev.last_raw = q.last.v.raw();
    ev.prev_close_raw = q.prev_close.v.raw();
    ev.high_raw = q.high.v.raw();
    ev.low_raw = q.low.v.raw();
    ev.turnover_raw = q.turnover.v.raw();
    ev.volume_lots = q.volume_lots;
    ev.quality = q.quality;
    emit quoteEvent(ev);

    const auto res = runner_->on_quote(to_quote(ev));
    if (!res.has_value()) {
      emit runtimeLog(QString::fromStdString("行情处理失败: " + res.error().message));
      continue;
    }
  }
  flush_events();
  emit_account();
}

void SandboxWorker::flush_events() {
  if (!runner_) return;
  const auto& res = runner_->result();

  for (; flag_seen_ < res.flagged_quotes.size(); ++flag_seen_) {
    const auto& q = res.flagged_quotes[flag_seen_];
    emit runtimeLog(QString::fromStdString("质量标记 " + q.symbol + " flags=" +
                                           std::to_string(q.quality) + "（披露，不交易不聚合）"));
  }
  for (; bar_seen_ < res.bars.size(); ++bar_seen_) {
    const auto& b = res.bars[bar_seen_];
    BarEvent ev;
    ev.symbol = QString::fromStdString(b.symbol);
    ev.ts = b.ts;
    ev.open_raw = b.open.v.raw();
    ev.high_raw = b.high.v.raw();
    ev.low_raw = b.low.v.raw();
    ev.close_raw = b.close.v.raw();
    ev.volume_lots = b.volume_lots;
    ev.quality = static_cast<int>(b.quality);
    emit barEvent(ev);
  }
  for (; dec_seen_ < res.decisions.size(); ++dec_seen_) {
    const auto& d = res.decisions[dec_seen_];
    emit decisionEvent(QString::fromStdString(d.decision_id), d.ts, QString::fromStdString(d.symbol),
                       QString::fromUtf8(qft::engine::to_string(d.action).data()),
                       d.qty, QString::fromStdString(d.model_version),
                       QString::fromStdString(d.reason));
  }
  for (; fill_seen_ < res.fills.size(); ++fill_seen_) {
    const auto& f = res.fills[fill_seen_];
    emit fillEvent(QString::fromStdString(f.decision_id), f.ts, QString::fromStdString(f.symbol),
                   QString::fromUtf8(qft::engine::to_string(f.action).data()), f.qty,
                   f.price.v.raw(), f.fee.v.raw(), f.realized_pnl.v.raw());
  }
  for (; sample_seen_ < res.samples.size(); ++sample_seen_) {
    const auto& s = res.samples[sample_seen_];
    emit sampleEvent(QString::fromStdString(s.sample_id), s.ts, QString::fromStdString(s.symbol),
                     s.qty, QString::fromStdString(s.reason), s.realized_pnl.v.raw());
  }
  for (; rej_seen_ < res.rejections.size(); ++rej_seen_) {
    const auto& r = res.rejections[rej_seen_];
    emit runtimeLog(QString::fromStdString("拒绝 " + r.decision_id + ": " + r.reason));
  }
}

void SandboxWorker::emit_account() {
  if (!runner_) return;
  const auto& ledger = runner_->ledger();
  emit accountEvent(ledger.cash().v.raw(), ledger.realized().v.raw(), ledger.unrealized().v.raw(),
                    ledger.equity().v.raw(), static_cast<int>(runner_->result().samples.size()));

  QStringList rows;
  for (const auto& [symbol, pos] : ledger.positions()) {
    const qft::core::Money unrealized = pos.last * qft::core::Qty{pos.qty} - pos.cost_basis;
    rows << QString("%1|%2|%3|%4|%5")
                .arg(QString::fromStdString(symbol))
                .arg(pos.qty)
                .arg(QString::fromStdString(pos.cost_basis.v.to_string(2)))
                .arg(QString::fromStdString(pos.last.v.to_string(2)))
                .arg(QString::fromStdString(unrealized.v.to_string(2)));
  }
  emit positionsEvent(rows);
}
