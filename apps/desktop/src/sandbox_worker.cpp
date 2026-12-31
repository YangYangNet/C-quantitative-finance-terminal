#include "sandbox_worker.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimeZone>

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "qft/core/decimal.hpp"
#include "qft/market/history.hpp"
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

bool parse_timeframe(const QString& text, qft::market::Timeframe& out) {
  if (text == "m1") out = qft::market::Timeframe::m1;
  else if (text == "m5") out = qft::market::Timeframe::m5;
  else if (text == "m15") out = qft::market::Timeframe::m15;
  else if (text == "h1") out = qft::market::Timeframe::h1;
  else if (text == "d1") out = qft::market::Timeframe::d1;
  else return false;
  return true;
}

bool parse_pricing(const QString& text, qft::engine::FillPricing& out) {
  if (text == "next_quote") out = qft::engine::FillPricing::next_quote;
  else if (text == "next_bar_open") out = qft::engine::FillPricing::next_bar_open;
  else if (text == "limit") out = qft::engine::FillPricing::limit;
  else return false;
  return true;
}

QString pricing_label(const QString& text) {
  if (text == "next_bar_open") return QStringLiteral("下一根开盘");
  if (text == "limit") return QStringLiteral("限价触发");
  return QStringLiteral("下一笔行情");
}

}  // namespace

SandboxWorker::SandboxWorker(QStringList symbols, QString dataRoot, QObject* parent)
    : QObject(parent), symbols_(std::move(symbols)), data_root_(std::move(dataRoot)) {}

SandboxWorker::~SandboxWorker() = default;

bool SandboxWorker::ensure_instruments() {
  if (instruments_) return true;
  auto reg = qft::market::InstrumentRegistry::load_csv("config/instruments.csv");
  if (!reg.has_value()) {
    emit runtimeLog(QString::fromStdString("合约元数据加载失败: " + reg.error().message));
    return false;
  }
  instruments_ = std::make_unique<qft::market::InstrumentRegistry>(std::move(*reg));
  auto cal = qft::market::TradingCalendar::load_csv("config/holidays.csv");
  if (cal.has_value()) {
    calendar_ = std::make_unique<qft::market::TradingCalendar>(std::move(*cal));
  }
  return true;
}

bool SandboxWorker::is_valid_symbol(const QString& symbol) const {
  return instruments_ && instruments_->find(symbol.toStdString()) != nullptr;
}

bool SandboxWorker::is_tradable_symbol(const QString& symbol) const {
  if (!instruments_) return false;
  const auto* inst = instruments_->find(symbol.toStdString());
  if (inst == nullptr) return false;
  return inst->product != "index";
}

void SandboxWorker::begin() {
  timer_ = new QTimer(this);
  connect(timer_, &QTimer::timeout, this, &SandboxWorker::poll);
  timer_->start(3000);
  startRunner();
  poll();
}

void SandboxWorker::startRunner() {
  runner_.reset();
  strategy_.reset();
  qft::strategy::register_builtin_strategies();
  const std::string model_name = settings_.model.toStdString();
  strategy_ = qft::strategy::StrategyRegistry::instance().create(model_name);
  if (!strategy_) {
    emit runtimeLog("无法创建模型 " + settings_.model + "（未登记）");
    emit statusEvent("模型未登记，决策未启动", false);
    return;
  }
  if (!ensure_instruments()) {
    emit statusEvent("合约元数据缺失，决策未启动", false);
    return;
  }
  if (!calendar_) {
    emit runtimeLog("交易日历缺失（config/holidays.csv），仅使用周末规则");
  }
  for (const auto& sym : symbols_) {
    if (!is_valid_symbol(sym)) {
      emit runtimeLog("合约元数据缺失: " + sym + "，决策未启动（不猜默认值）");
      emit statusEvent("合约元数据缺失: " + sym, false);
      return;
    }
  }

  std::map<std::string, std::string> raw_params;
  for (auto it = settings_.params.constBegin(); it != settings_.params.constEnd(); ++it) {
    raw_params[it.key().toStdString()] = it.value().trimmed().toStdString();
  }
  const auto params = strategy_->schema().validate(raw_params);
  if (!params.has_value()) {
    emit runtimeLog(QString::fromStdString("模型参数校验失败: " + params.error().message));
    emit statusEvent("模型参数非法，决策未启动", false);
    return;
  }
  if (settings_.params.contains("fast") && settings_.params.contains("slow") &&
      settings_.params.value("fast").toLongLong() >= settings_.params.value("slow").toLongLong()) {
    emit runtimeLog("模型参数非法: fast 必须小于 slow");
    emit statusEvent("fast 必须小于 slow", false);
    return;
  }
  const auto cash = qft::core::Decimal::parse(settings_.cash.trimmed().toStdString());
  if (!cash.has_value() || cash->raw() <= 0) {
    emit runtimeLog("初始资金非法: " + settings_.cash);
    emit statusEvent("初始资金非法", false);
    return;
  }
  const auto min_fee = qft::core::Decimal::parse(settings_.min_fee.trimmed().toStdString());
  if (!min_fee.has_value()) {
    emit runtimeLog("最小手续费非法: " + settings_.min_fee);
    emit statusEvent("最小手续费非法", false);
    return;
  }
  qft::market::Timeframe timeframe{};
  if (!parse_timeframe(settings_.timeframe, timeframe)) {
    emit runtimeLog("周期非法: " + settings_.timeframe);
    return;
  }
  qft::engine::FillPricing pricing{};
  if (!parse_pricing(settings_.pricing, pricing)) {
    emit runtimeLog("成交价规则非法: " + settings_.pricing);
    return;
  }
  if (settings_.slippage_bps < 0 || settings_.fee_bps < 0 ||
      settings_.max_volume_ratio_bps < 0) {
    emit runtimeLog("成交假设非法: 滑点/手续费/成交量上限不能为负");
    return;
  }

  qft::strategy::RunConfig cfg;
  cfg.initial_cash = qft::core::Money{*cash};
  cfg.assumptions.slippage_bps = settings_.slippage_bps;
  cfg.assumptions.fee_bps = settings_.fee_bps;
  cfg.assumptions.min_fee = qft::core::Money{*min_fee};
  cfg.assumptions.max_volume_ratio_bps = settings_.max_volume_ratio_bps;
  cfg.assumptions.pricing = pricing;
  cfg.assumptions.rules.enforce_lot_size = settings_.enforce_lot_size;
  cfg.assumptions.rules.lot_size = 100;
  cfg.assumptions.rules.t_plus_one = settings_.t_plus_one;
  cfg.assumptions.rules.price_limit = settings_.price_limit;
  cfg.timeframe = timeframe;
  for (const auto& sym : symbols_) {
    if (is_tradable_symbol(sym)) cfg.strategy_symbols.insert(sym.toStdString());
  }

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
  for (const auto& sym : symbols_) {
    if (is_valid_symbol(sym)) meta_.symbols.push_back(sym.toStdString());
  }

  dec_seen_ = fill_seen_ = sample_seen_ = rej_seen_ = flag_seen_ = bar_seen_ = 0;
  quotes_.clear();
  last_quality_flags_ = 0;
  last_gaps_ = 0;
  disabled_logged_ = false;
  last_snapshot_sig_.clear();

  QString params_line;
  for (const auto& [k, v] : meta_.params) {
    params_line += QString(" %1=%2").arg(QString::fromStdString(k), QString::fromStdString(v));
  }
  const QString rules_line = QString("整手%1/T+1%2/涨跌停%3")
                                 .arg(settings_.enforce_lot_size ? "开" : "关",
                                      settings_.t_plus_one ? "开" : "关",
                                      settings_.price_limit ? "开" : "关");
  emit runtimeLog(QString("决策引擎已启动（%1 · 周期 %2 · 虚拟资金 %3 · 滑点 %4bp · 手续费 %5bp · "
                          "成交价规则 %6 · 成交量上限 %7bp · 约束 %8 · 参数%9；不进市场）")
                      .arg(settings_.model, settings_.timeframe, settings_.cash)
                      .arg(settings_.slippage_bps)
                      .arg(settings_.fee_bps)
                      .arg(pricing_label(settings_.pricing))
                      .arg(settings_.max_volume_ratio_bps)
                      .arg(rules_line)
                      .arg(params_line));
  emit_account();
  emit settingsApplied(QString("模型 %1%2 · 周期 %3 · 初始资金 %4 · 滑点 %5bp · 手续费 %6bp · "
                               "最小费 %7 · 成交价 %8 · 量占比上限 %9bp · 约束 %10")
                           .arg(settings_.model, params_line, settings_.timeframe, settings_.cash)
                           .arg(settings_.slippage_bps)
                           .arg(settings_.fee_bps)
                           .arg(settings_.min_fee)
                           .arg(pricing_label(settings_.pricing))
                           .arg(settings_.max_volume_ratio_bps)
                           .arg(rules_line));
  // 启动后立即补齐历史 K 线，图表不再从空图开始累积。
  load_history(symbols_);
  emit_stats();
}

void SandboxWorker::load_history(const QStringList& symbols) {
  if (symbols.isEmpty()) return;
  qft::market::Timeframe tf = qft::market::Timeframe::m1;
  if (!parse_timeframe(settings_.timeframe, tf)) return;
  for (const auto& sym : symbols) {
    auto history = qft::market::fetch_tencent_history(sym.toStdString(), tf, 320);
    if (!history.has_value()) {
      emit runtimeLog(QString("历史 K 线加载失败 %1: %2（不影响实时行情）")
                          .arg(sym, QString::fromStdString(history.error().message)));
      continue;
    }
    HistoryEvent ev;
    ev.symbol = sym;
    ev.bars.reserve(static_cast<int>(history->size()));
    for (const auto& b : *history) {
      BarEvent be;
      be.symbol = sym;
      be.ts = b.ts;
      be.open_raw = b.open.v.raw();
      be.high_raw = b.high.v.raw();
      be.low_raw = b.low.v.raw();
      be.close_raw = b.close.v.raw();
      be.volume_lots = b.volume_lots;
      be.quality = static_cast<int>(b.quality);
      ev.bars.push_back(be);
    }
    if (runner_ && is_tradable_symbol(sym)) runner_->warmup_history(*history);
    emit historyEvent(ev);
    if (history->empty()) {
      emit runtimeLog(QString("历史预热 %1 · 周期 %2 · 暂无历史 Bar").arg(sym, settings_.timeframe));
    } else {
      emit runtimeLog(QString("历史预热 %1 · 周期 %2 · %3 根真实已封口 Bar（%4 ~ %5）")
                          .arg(sym, settings_.timeframe)
                          .arg(history->size())
                          .arg(fmt_ts(history->front().ts), fmt_ts(history->back().ts)));
    }
  }
}

bool SandboxWorker::saveArchive() {
  if (!runner_ || quotes_.empty() || meta_.model.empty()) return false;
  qft::archive::ExperimentArchive archive(data_root_.toStdString());
  auto stored = archive.save(meta_, quotes_, runner_->result());
  if (!stored.has_value()) {
    emit runtimeLog(QString::fromStdString("保存实验档案失败: " + stored.error().message));
    return false;
  }
  emit runtimeLog(QString("实验档案已保存: experiment=%1 dir=%2")
                      .arg(QString::fromStdString(stored->experiment_id),
                           QString::fromStdString(stored->dir)));
  emit experimentArchived(QString::fromStdString(stored->experiment_id),
                          QString::fromStdString(stored->dir));
  return true;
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
  recorder_.reset();
  recording_ = false;
}

void SandboxWorker::setDecisionRunning(bool running) {
  running_ = running;
  if (runner_) runner_->set_decision_running(running);
  emit runtimeLog(running ? "恢复决策：模型继续对新价格分析"
                          : "停止决策：不再产生新决策，行情与持仓盯市照常");
  emit_stats();
}

void SandboxWorker::applySettings(const SettingsRequest& req) {
  if (req.cash.trimmed().isEmpty() || req.min_fee.trimmed().isEmpty()) {
    emit runtimeLog("设置无效：初始资金/最小手续费不能为空");
    return;
  }
  if (req.slippage_bps < 0 || req.fee_bps < 0 || req.max_volume_ratio_bps < 0) {
    emit runtimeLog("设置无效：滑点/手续费/成交量上限不能为负");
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
  settings_ = req;
  emit sessionReset();
  startRunner();
}

void SandboxWorker::setSymbols(const QStringList& symbols) {
  if (!ensure_instruments()) return;
  QStringList accepted;
  for (const auto& raw : symbols) {
    const QString sym = QString::fromStdString(
        qft::market::normalize_symbol(raw.trimmed().toStdString()));
    if (sym.isEmpty() || !is_valid_symbol(sym)) {
      emit runtimeLog("自选忽略未登记合约: " + raw + "（合约元数据缺失）");
      continue;
    }
    if (!accepted.contains(sym)) accepted.push_back(sym);
  }
  if (accepted.isEmpty()) {
    emit runtimeLog("自选不能为空：至少保留一个已登记合约");
    return;
  }
  QStringList newly;
  for (const auto& sym : accepted) {
    if (!symbols_.contains(sym)) newly.push_back(sym);
  }
  symbols_ = accepted;
  emit runtimeLog("自选已更新: " + symbols_.join(", "));
  if (!newly.isEmpty()) load_history(newly);
}

void SandboxWorker::setRecording(bool on) {
  if (on) {
    if (!recorder_) {
      recorder_ = std::make_unique<qft::storage::ParquetLake>(
          (std::filesystem::path(data_root_.toStdString()) / "lake").string());
    }
    const auto pruned = recorder_->prune_incomplete();
    if (pruned > 0) {
      emit runtimeLog(QString("录制湖清理中断临时分片: %1").arg(pruned));
    }
    recording_ = true;
    emit runtimeLog("录制已开启：实时行情按批次写入 Parquet 湖 " +
                    QString::fromStdString(recorder_->root()));
  } else {
    recording_ = false;
    emit runtimeLog("录制已关闭");
  }
  emit_stats();
}

void SandboxWorker::retryNow() {
  backoff_.on_success();
  emit runtimeLog("手动重试行情拉取");
  poll();
}

void SandboxWorker::requestDecisionDetail(const QString& decisionId) {
  const std::string id = decisionId.toStdString();
  if (runner_) {
    const auto& res = runner_->result();
    const qft::engine::Decision* decision = nullptr;
    for (const auto& d : res.decisions) {
      if (d.decision_id == id) {
        decision = &d;
        break;
      }
    }
    if (decision != nullptr) {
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
        params_line += QString(" %1=%2").arg(QString::fromStdString(key),
                                             QString::fromStdString(value));
      }
      text += params_line + "\n";
      text += "理由: " + QString::fromStdString(decision->reason) + "\n";
      text += QString("成交假设: 滑点 %1bp · 手续费 %2bp · 最小手续费 %3 · 成交量占比上限 %4bp · "
                      "成交价规则 %5 · 约束 整手%6/T+1%7/涨跌停%8\n")
                  .arg(meta_.assumptions.slippage_bps)
                  .arg(meta_.assumptions.fee_bps)
                  .arg(QString::fromStdString(meta_.assumptions.min_fee.v.to_string(2)))
                  .arg(meta_.assumptions.max_volume_ratio_bps)
                  .arg(QString::fromUtf8(
                      qft::engine::to_string(meta_.assumptions.pricing).data()))
                  .arg(meta_.assumptions.rules.enforce_lot_size ? "开" : "关",
                       meta_.assumptions.rules.t_plus_one ? "开" : "关",
                       meta_.assumptions.rules.price_limit ? "开" : "关");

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
                      .arg(fmt_ts(last_bar.ts),
                           QString::fromStdString(last_bar.close.v.to_string(2)));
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
      return;
    }
  }

  // 当前会话未找到：在已归档实验中按 decision_id 检索。
  const QString base = QDir(data_root_).filePath("experiments");
  const QStringList exps =
      QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QString& exp : exps) {
    const QString file = QDir(base).filePath(exp + "/decisions/" + decisionId + ".json");
    QFile f(file);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) continue;
    const QString raw = QString::fromUtf8(f.readAll());
    emit decisionDetail(decisionId,
                        QString("（来自已归档实验 %1；当前会话中无此决策）\n\n%2").arg(exp, raw));
    return;
  }
  emit decisionDetail(decisionId,
                      "当前会话与已归档实验中均未找到决策 " + decisionId +
                          "\n请确认 decision_id 是否正确，或切换到底部「实验对比」查看已归档实验。");
}

void SandboxWorker::poll() {
  if (!runner_) return;
  std::vector<std::string> requested;
  requested.reserve(static_cast<std::size_t>(symbols_.size()));
  for (const auto& s : symbols_) requested.push_back(s.toStdString());

  auto fetched = qft::market::fetch_tencent_quotes(requested);
  if (!fetched.has_value()) {
    const auto wait = backoff_.on_failure();
    emit statusEvent(QString("行情拉取失败，退避 %1 ms").arg(wait), false);
    emit runtimeLog(QString::fromStdString("拉取失败: " + fetched.error().message));
    emit_stats();
    return;
  }
  backoff_.on_success();
  last_latency_ms_ = fetched->latency_ms;
  emit statusEvent(QString("真实行情 · 延迟 %1 ms").arg(fetched->latency_ms), true);

  if (recording_ && recorder_) {
    auto written = recorder_->write_quotes(fetched->quotes);
    if (!written.has_value()) {
      emit runtimeLog(QString::fromStdString("录制写入失败: " + written.error().message));
      recording_ = false;
    }
  }

  for (const auto& q : fetched->quotes) {
    const QString sym = QString::fromStdString(q.symbol);
    const QString sig = QString("%1|%2|%3|%4")
                            .arg(q.ts)
                            .arg(q.last.v.raw())
                            .arg(q.volume_lots)
                            .arg(q.turnover.v.raw());
    if (last_snapshot_sig_.value(sym) == sig) continue;  // 同一快照未变化，不重复送入
    last_snapshot_sig_.insert(sym, sig);
    quotes_.push_back(q);
    QuoteEvent ev;
    ev.symbol = sym;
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
  emit_stats();
}

void SandboxWorker::flush_events() {
  if (!runner_) return;
  const auto& res = runner_->result();

  for (; flag_seen_ < res.flagged_quotes.size(); ++flag_seen_) {
    const auto& q = res.flagged_quotes[flag_seen_];
    emit runtimeLog(QString::fromStdString("质量标记 " + q.symbol + " flags=" +
                                           std::to_string(q.quality) +
                                           "（披露，不交易不聚合，不补价）"));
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
    emit decisionEvent(QString::fromStdString(d.decision_id), d.ts,
                       QString::fromStdString(d.symbol),
                       QString::fromUtf8(qft::engine::to_string(d.action).data()), d.qty,
                       QString::fromStdString(d.model_version),
                       QString::fromStdString(d.reason));
  }
  for (; fill_seen_ < res.fills.size(); ++fill_seen_) {
    const auto& f = res.fills[fill_seen_];
    emit fillEvent(QString::fromStdString(f.decision_id), f.ts,
                   QString::fromStdString(f.symbol),
                   QString::fromUtf8(qft::engine::to_string(f.action).data()), f.qty,
                   f.price.v.raw(), f.fee.v.raw(), f.realized_pnl.v.raw());
  }
  for (; sample_seen_ < res.samples.size(); ++sample_seen_) {
    const auto& s = res.samples[sample_seen_];
    emit sampleEvent(QString::fromStdString(s.sample_id),
                     QString::fromStdString(s.decision_id), s.ts,
                     QString::fromStdString(s.symbol), s.qty, s.fill_price.v.raw(),
                     QString::fromStdString(s.reason), s.realized_pnl.v.raw());
  }
  for (; rej_seen_ < res.rejections.size(); ++rej_seen_) {
    const auto& r = res.rejections[rej_seen_];
    emit runtimeLog(QString::fromStdString("拒绝 " + r.decision_id + ": " + r.reason));
  }
  if (res.model_disabled && !disabled_logged_) {
    disabled_logged_ = true;
    emit runtimeLog(QString::fromStdString("模型已隔离禁用: " + res.disabled_reason));
  }
}

void SandboxWorker::emit_account() {
  if (!runner_) return;
  const auto& ledger = runner_->ledger();
  emit accountEvent(ledger.cash().v.raw(), ledger.realized().v.raw(), ledger.unrealized().v.raw(),
                    ledger.equity().v.raw(),
                    static_cast<int>(runner_->result().samples.size()));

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

void SandboxWorker::emit_stats() {
  if (runner_) {
    const auto& res = runner_->result();
    last_quality_flags_ = static_cast<int>(res.flagged_quotes.size());
    int gaps = 0;
    for (const auto& q : res.flagged_quotes) {
      if (qft::market::has_flag(q.quality, qft::market::QualityFlag::gap)) ++gaps;
    }
    last_gaps_ = gaps;
    emit statsEvent(last_quality_flags_, last_gaps_, recording_,
                    static_cast<int>(runner_->pending_orders()), last_latency_ms_);
  } else {
    emit statsEvent(last_quality_flags_, last_gaps_, recording_, 0, last_latency_ms_);
  }
}
