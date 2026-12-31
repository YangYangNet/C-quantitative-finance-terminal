#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstddef>
#include <memory>

#include "events.hpp"
#include "qft/market/http_feed.hpp"
#include "qft/strategy/sandbox.hpp"
#include "qft/strategy/strategy.hpp"

// 行情与决策引擎都在工作线程：UI 只接收事件与账户快照，不直接做行情或模型计算。
class SandboxWorker : public QObject {
  Q_OBJECT
 public:
  explicit SandboxWorker(QStringList symbols, QObject* parent = nullptr);
  ~SandboxWorker() override;

 public slots:
  void begin();
  void shutdown();
  void setDecisionRunning(bool running);

 signals:
  void quoteEvent(const QuoteEvent& ev);
  void barEvent(const BarEvent& ev);
  void decisionEvent(const QString& id, qint64 ts, const QString& symbol, const QString& action,
                     qint64 qty, const QString& model, const QString& reason);
  void fillEvent(const QString& decisionId, qint64 ts, const QString& symbol, const QString& action,
                 qint64 qty, qint64 priceRaw, qint64 feeRaw, qint64 pnlRaw);
  void sampleEvent(const QString& sampleId, qint64 ts, const QString& symbol, qint64 qty,
                   const QString& reason, qint64 pnlRaw);
  void accountEvent(qint64 cashRaw, qint64 realizedRaw, qint64 unrealizedRaw, qint64 equityRaw,
                    int sampleCount);
  void positionsEvent(const QStringList& rows);
  void statusEvent(const QString& message, bool liveOk);
  void runtimeLog(const QString& message);

 private slots:
  void poll();

 private:
  void flush_events();
  void emit_account();

  QStringList symbols_;
  QTimer* timer_{nullptr};
  std::unique_ptr<qft::strategy::Strategy> strategy_;
  std::unique_ptr<qft::strategy::SandboxRunner> runner_;
  qft::market::Backoff backoff_{1000, 30000};
  bool running_{true};
  std::size_t dec_seen_{0};
  std::size_t fill_seen_{0};
  std::size_t sample_seen_{0};
  std::size_t rej_seen_{0};
  std::size_t flag_seen_{0};
  std::size_t bar_seen_{0};
};
