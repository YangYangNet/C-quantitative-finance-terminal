#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "events.hpp"
#include "qft/archive/archive.hpp"
#include "qft/market/http_feed.hpp"
#include "qft/market/instrument.hpp"
#include "qft/market/types.hpp"
#include "qft/storage/lake.hpp"
#include "qft/strategy/sandbox.hpp"
#include "qft/strategy/strategy.hpp"

// 行情与决策引擎都在工作线程：UI 只接收事件与账户快照，不直接做行情或模型计算。
class SandboxWorker : public QObject {
  Q_OBJECT
 public:
  explicit SandboxWorker(QStringList symbols, QString dataRoot = QStringLiteral("data"),
                         QObject* parent = nullptr);
  ~SandboxWorker() override;

  // 启动前注入已保存的默认设置（在 moveToThread 之前直接调用）。
  void setStartupSettings(const SettingsRequest& req) { settings_ = req; }

 public slots:
  void begin();
  void shutdown();
  void setDecisionRunning(bool running);
  // 应用新的模型/参数/初始资金/成交假设/周期：归档旧实验后按新设置重启沙盒。
  void applySettings(const SettingsRequest& req);
  void setSymbols(const QStringList& symbols);
  void setRecording(bool on);
  void retryNow();
  // 返回单笔决策完整记录（当前会话或已归档实验，按 decision_id 检索）。
  void requestDecisionDetail(const QString& decisionId);

 signals:
  void quoteEvent(const QuoteEvent& ev);
  void barEvent(const BarEvent& ev);
  void historyEvent(const HistoryEvent& ev);
  void decisionEvent(const QString& id, qint64 ts, const QString& symbol, const QString& action,
                     qint64 qty, const QString& model, const QString& reason);
  void fillEvent(const QString& decisionId, qint64 ts, const QString& symbol, const QString& action,
                 qint64 qty, qint64 priceRaw, qint64 feeRaw, qint64 pnlRaw);
  void sampleEvent(const QString& sampleId, const QString& decisionId, qint64 ts,
                   const QString& symbol, qint64 qty, qint64 priceRaw, const QString& reason,
                   qint64 pnlRaw);
  void accountEvent(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw, qint64 equityRaw,
                    int sampleCount);
  void positionsEvent(const QStringList& rows);
  void statusEvent(const QString& message, bool liveOk);
  void runtimeLog(const QString& message);
  void settingsApplied(const QString& summary);
  void sessionReset();
  void decisionDetail(const QString& decisionId, const QString& text);
  void statsEvent(int qualityFlags, int gaps, bool recording, int pending, qint64 latencyMs);
  void experimentArchived(const QString& experimentId, const QString& dir);

 private slots:
  void poll();

 private:
  void startRunner();
  // 拉取已封口历史 K 线：发给图表立即绘制，并预热模型输入窗口。
  void load_history(const QStringList& symbols);
  bool saveArchive();
  void flush_events();
  void emit_account();
  void emit_stats();
  bool ensure_instruments();
  [[nodiscard]] bool is_valid_symbol(const QString& symbol) const;
  // 可交易标的：指数仅用于行情展示与图表，不进入决策引擎与虚拟成交。
  [[nodiscard]] bool is_tradable_symbol(const QString& symbol) const;

  QStringList symbols_;
  QString data_root_;
  QTimer* timer_{nullptr};
  std::unique_ptr<qft::market::InstrumentRegistry> instruments_;
  std::unique_ptr<qft::market::TradingCalendar> calendar_;
  std::unique_ptr<qft::storage::ParquetLake> recorder_;
  bool recording_{false};
  std::unique_ptr<qft::strategy::Strategy> strategy_;
  std::unique_ptr<qft::strategy::SandboxRunner> runner_;
  qft::market::Backoff backoff_{1000, 30000};
  bool running_{false};
  std::size_t dec_seen_{0};
  std::size_t fill_seen_{0};
  std::size_t sample_seen_{0};
  std::size_t rej_seen_{0};
  std::size_t flag_seen_{0};
  std::size_t bar_seen_{0};

  SettingsRequest settings_;
  qft::archive::ExperimentMeta meta_;
  std::vector<qft::market::Quote> quotes_;
  int last_quality_flags_{0};
  int last_gaps_{0};
  qint64 last_latency_ms_{0};
  bool disabled_logged_{false};
  // 轮询去重：同一快照（时间/最新价/量/额全同）不重复送入引擎，避免自然重复轮询刷屏。
  QHash<QString, QString> last_snapshot_sig_;
};
