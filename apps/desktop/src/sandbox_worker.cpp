#include "sandbox_worker.hpp"

#include <QDateTime>
#include <QTimeZone>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "qft/core/decimal.hpp"
#include "qft/strategy/params.hpp"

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

QString fmt_raw(qint64 raw, int decimals = 8) {
  return QString::fromStdString(qft::core::Decimal::from_raw(raw).to_string(decimals));
}

QString fmt_ts(qint64 ts_ns) {
  const qint64 secs = ts_ns / 1'000'000'000LL;
  return QDateTime::fromSecsSinceEpoch(secs, QTimeZone::UTC).addSecs(8 * 3600).toString(
      "yyyy-MM-dd HH:mm:ss");
}

}  // namespace

SandboxWorker::SandboxWorker(QStringList symbols, QString dataRoot, QObject* parent)
    : QObject(parent), symbols_(std::move(symbols)), data_root_(std::move(dataRoot)) {}

SandboxWorker::~SandboxWorker() = default;

void SandboxWorker::begin() {
  timer_ = new QTimer(this);
  connect(timer_, &QTimer::timeout, this, &SandboxWorker::poll);
  timer_->start(3000);
  startRunner();
  poll();
}

void SandboxWorker::startRunner() {
  qft::strategy::register_builtin_strategies();
  strategy_ = qft::strategy::StrategyRegistry::instance().create("ma_cross");
  if (!strategy_) {
    emit runtimeLog("无法创建模型 ma_cross");
    return;
  }

  const auto params = strategy_->schema().validate(
      {{"fast", std::to_string(fast_)}, {"slow", std::to_string(slow_)},
       {"lots", std::to_string(lots_)}});
  if (!params.has_value()) {
    emit runtimeLog(QString::fromStdString("模型参数校验失败: " + params.error().message));
    return;
  }
  if (fast_ >= slow_) {
    emit runtimeLog("模型参数非法: fast 必须小于 slow");
    return;
  }
  const auto cash = qft::core::Decimal::parse(cash_text_);
  if (!cash.has_value()) {
    emit runtimeLog("初始资金非法: " + QString::fromStdString(cash_text_));
    return;
  }
  const auto min_fee = qft::core::Decimal::parse(min_fee_text_);
  if (!min_fee.has_value()) {
    emit runtimeLog("最小手续费非法: " + QString::fromStdString(min_fee_text_));
    return;
  }

  qft::strategy::RunConfig cfg;
  cfg.initial_cash = qft::core::Money{*cash};
  cfg.assumptions.slippage_bps = slippage_bps_;
  cfg.assumptions.fee_bps = fee_bps_;
  cfg.assumptions.min_fee = qft::core::Money{*min_fee};
  cfg.timeframe = qft::market::Timeframe::m1;

  runner_ = std::make_unique<qft::strategy::SandboxRunner>(cfg, *strategy_, *params);
  runner_->set_decision_running(running_);
  if (auto started = runner_->start(); !started.has_value()) {
    emit runtimeLog(QString::fromStdString("沙盒启动失败: " + started.error().message));
    return;
  }

  meta_ = qft::archive::ExperimentMeta{};
  meta_.model = std::string(strategy_->name());
  meta_.model_version = std::string(strategy_->version());
  for (const auto& spec : strategy_->schema().specs()) {
    if (!params->contains(spec.name)) continue;
    switch (spec.type) {
      case qft::strategy::ParamType::integer:
        meta_.params.emplace(spec.name, std::to_string(params->integer(spec.name)));
        break;
      case qft::strategy::ParamType::decimal:
        meta_.params.emplace(spec.name, params->decimal(spec.name).to_string(8));
        break;
      case qft::strategy::ParamType::boolean:
        meta_.params.emplace(spec.name, params->boolean(spec.name) ? "true" : "false");
        break;
      case qft::strategy::ParamType::text:
        meta_.params.emplace(spec.name, params->text(spec.name));
        break;
    }
  }
  meta_.initial_cash = cfg.initial_cash;
  meta_.assumptions = cfg.assumptions;
  meta_.timeframe = cfg.timeframe;
  for (const auto& sym : symbols_) meta_.symbols.push_back(sym.toStdString());

  dec_seen_ = fill_seen_ = sample_seen_ = rej_seen_ = flag_seen_ = bar_seen_ = 0;
  quotes_.clear();

  emit runtimeLog(QString("决策引擎已启动（虚拟资金 %1，滑点 %2bp，手续费 %3bp，fast=%4 slow=%5 "
                          "lots=%6；不进市场）")
                      .arg(QString::fromStdString(cash_text_))
                      .arg(slippage_bps_)
                      .arg(fee_bps_)
                      .arg(fast_)
                      .arg(slow_)
                      .arg(lots_));
  emit_account();
  emit settingsApplied(QString("初始资金 %1 · 滑点 %2bp · 手续费 %3bp · fast=%4 slow=%5 lots=%6")
                           .arg(QString::fromStdString(cash_text_))
                           .arg(slippage_bps_)
                           .arg(fee_bps_)
                           .arg(fast_)
                           .arg(slow_)
                           .arg(lots_));
}

void SandboxWorker::saveArchive() {
  if (!runner_ || quotes_.empty() || meta_.model.empty()) return;
  qft::archive::ExperimentArchive archive(data_root_.toStdString());
  auto stored = archive.save(meta_, quotes_, runner_->result());
  if (!stored.has_value()) {
    emit runtimeLog(QString::fromStdString("保存实验档案失败: " + stored.error().message));
    return;
  }
  emit runtimeLog(QString("实验档案已保存: experiment=%1 dir=%2")
                      .arg(QString::fromStdString(stored->experiment_id),
                           QString::fromStdString(stored->dir)));
}

void SandboxWorker::shutdown() {
  if (timer_) {
    timer_->stop();
    delete timer_;
    timer_ = nullptr;
  }
  if (runner_) {
    const auto stopped = runner_->stop();
    if (stopped.has_value()) {
      emit runtimeLog("决策引擎已停止");
      saveArchive();
    }
  }
}

void SandboxWorker::setDecisionRunning(bool running) {
  running_ = running;
  if (runner_) runner_->set_decision_running(running);
  emit runtimeLog(running ? "恢复决策：模型继续对新价格分析"
                          : "停止决策：不再产生新决策，行情与持仓盯市照常");
}

void SandboxWorker::applySettings(const QString& cash, int slippageBps, int feeBps,
                                  const QString& minFee, int fast, int slow, int lots) {
  const std::string cash_str = cash.trimmed().toStdString();
  const std::string min_fee_str = minFee.trimmed().toStdString();
  const auto cash_dec = qft::core::Decimal::parse(cash_str);
  const auto fee_dec = qft::core::Decimal::parse(min_fee_str);
  if (!cash_dec.has_value() || cash_dec->raw() <= 0) {
    emit runtimeLog("设置无效：初始资金必须为正的定点数");
    return;
  }
  if (!fee_dec.has_value()) {
    emit runtimeLog("设置无效：最小手续费必须是合法定点数");
    return;
  }
  if (fast < 2 || slow <= fast || lots <= 0) {
    emit runtimeLog("设置无效：需要 fast >= 2、slow > fast、lots > 0");
    return;
  }
  if (slippageBps < 0 || feeBps < 0) {
    emit runtimeLog("设置无效：滑点与手续费基点不能为负");
    return;
  }

  if (runner_) {
    const auto stopped = runner_->stop();
    if (!stopped.has_value()) {
      emit runtimeLog(QString::fromStdString("停止上一轮沙盒失败: " + stopped.error().message));
    }
    runner_->set_decision_running(false);
    saveArchive();
  }
  cash_text_ = cash_str;
  min_fee_text_ = min_fee_str;
  slippage_bps_ = slippageBps;
  fee_bps_ = feeBps;
  fast_ = fast;
  slow_ = slow;
  lots_ = lots;
  emit sessionReset();
  startRunner();
}

void SandboxWorker::requestDecisionDetail(const QString& decisionId) {
  if (!runner_) return;
  const auto& res = runner_->result();
  const std::string id = decisionId.toStdString();
  const qft::engine::Decision* decision = nullptr;
  for (const auto& d : res.decisions) {
    if (d.decision_id == id) {
      decision = &d;
      break;
    }
  }
  if (decision == nullptr) {
    emit decisionDetail(decisionId, "当前会话中未找到决策 " + decisionId);
    return;
  }

  QString text;
  text += QString("决策 %1 · %2 %3 x%4\n")
              .arg(QString::fromStdString(decision->decision_id),
                   QString::fromUtf8(qft::engine::to_string(decision->action).data()),
                   QString::fromStdString(decision->symbol))
              .arg(decision->qty);
  text += "时间: " + fmt_ts(decision->ts) + "\n";
  text += QString("模型: %1 · 版本 %2\n")
              .arg(QString::fromStdString(meta_.model),
                   QString::fromStdString(decision->model_version));
  QString params_line = "参数:";
  for (const auto& [key, value] : meta_.params) {
    params_line += QString(" %1=%2").arg(QString::fromStdString(key), QString::fromStdString(value));
  }
  text += params_line + "\n";
  text += "理由: " + QString::fromStdString(decision->reason) + "\n";
  text += QString("成交假设: 滑点 %1bp · 手续费 %2bp · 最小手续费 %3\n")
              .arg(meta_.assumptions.slippage_bps)
              .arg(meta_.assumptions.fee_bps)
              .arg(QString::fromStdString(meta_.assumptions.min_fee.v.to_string(2)));

  const qft::strategy::DecisionInputSnapshot* snap = nullptr;
  for (const auto& s : res.decision_inputs) {
    if (s.decision_id == id) {
      snap = &s;
      break;
    }
  }
  if (snap != nullptr) {
    const auto& q = snap->quote;
    text += QString("决策时真实价: %1（昨收 %2，开 %3，高 %4，低 %5，量 %6 手，额 %7）\n")
                .arg(QString::fromStdString(q.last.v.to_string(2)),
                     QString::fromStdString(q.prev_close.v.to_string(2)),
                     QString::fromStdString(q.open.v.to_string(2)),
                     QString::fromStdString(q.high.v.to_string(2)),
                     QString::fromStdString(q.low.v.to_string(2)))
                .arg(q.volume_lots)
                .arg(QString::fromStdString(q.turnover.v.to_string(2)));
    text += QString("模型输入窗口: %1 根已封口 Bar").arg(snap->bars.size());
    if (!snap->bars.empty()) {
      const auto& last_bar = snap->bars.back();
      text += QString("（最近一根 %1 收 %2）")
                  .arg(fmt_ts(last_bar.ts), QString::fromStdString(last_bar.close.v.to_string(2)));
    }
    text += "\n";
  }

  for (const auto& f : res.fills) {
    if (f.decision_id != id) continue;
    text += QString("虚拟成交: %1 x%2 @ %3 · 费用 %4 · 已实现 %5\n")
                .arg(QString::fromUtf8(qft::engine::to_string(f.action).data()))
                .arg(f.qty)
                .arg(fmt_raw(f.price.v.raw()), fmt_raw(f.fee.v.raw()),
                     fmt_raw(f.realized_pnl.v.raw()));
    break;
  }
  for (const auto& s : res.samples) {
    if (s.decision_id != id) continue;
    text += QString("抛出样本: %1（已实现 %2）\n")
                .arg(QString::fromStdString(s.sample_id), fmt_raw(s.realized_pnl.v.raw()));
    break;
  }
  for (const auto& r : res.rejections) {
    if (r.decision_id != id) continue;
    text += "结果: 拒绝 · " + QString::fromStdString(r.reason) + "\n";
    break;
  }
  for (const auto& f : res.fills) {
    if (f.decision_id == id) {
      text += "结果: 已成交\n";
      break;
    }
  }
  emit decisionDetail(decisionId, text);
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
    quotes_.push_back(q);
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
