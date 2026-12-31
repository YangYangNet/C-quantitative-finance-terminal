#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "events.hpp"
#include "qft/archive/archive.hpp"
#include "qft/market/http_feed.hpp"
#include "qft/market/types.hpp"
#include "qft/strategy/sandbox.hpp"
#include "qft/strategy/strategy.hpp"

// 行情与决策引擎都在工作线程：UI 只接收事件与账户快照，不直接做行情或模型计算。
class SandboxWorker : public QObject {
  Q_OBJECT
 public:
  explicit SandboxWorker(QStringList symbols, QString dataRoot = QStringLiteral("data"),
                         QObject* parent = nullptr);
  ~SandboxWorker() override;

 public slots:
  void begin();
  void shutdown();
  void setDecisionRunning(bool running);
  // 应用新的初始资金/成交假设/模型参数：归档旧实验后按新设置重启沙盒。
  void applySettings(const QString& cash, int slippageBps, int feeBps, const QString& minFee,
                     int fast, int slow, int lots);
  // 返回单笔决策完整记录（真实价格证据 + 模型输入窗口 + 假设 + 结果）。
  void requestDecisionDetail(const QString& decisionId);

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
  void settingsApplied(const QString& summary);
  void sessionReset();
  void decisionDetail(const QString& decisionId, const QString& text);

 private slots:
  void poll();

 private:
  void startRunner();
  void saveArchive();
  void flush_events();
  void emit_account();

  QStringList symbols_;
  QString data_root_;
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

  // 当前实验设置（默认 1000 万、滑点 2bp、手续费 3bp、MA5/20、每次 100 股）。
  std::string cash_text_{"10000000.00"};
  std::string min_fee_text_{"0.00"};
  std::int64_t slippage_bps_{2};
  std::int64_t fee_bps_{3};
  std::int64_t fast_{5};
  std::int64_t slow_{20};
  std::int64_t lots_{100};
  qft::archive::ExperimentMeta meta_;
  std::vector<qft::market::Quote> quotes_;
};
