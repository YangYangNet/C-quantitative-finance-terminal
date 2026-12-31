#pragma once

#include <QMap>
#include <QMetaType>
#include <QString>
#include <QVector>
#include <QtGlobal>

// 工作线程 → UI 线程的只读事件；价格与金额一律传 1e-8 定点原始值，不在信号里丢精度。
struct QuoteEvent {
  QString symbol;
  qint64 ts{0};
  qint64 last_raw{0};
  qint64 prev_close_raw{0};
  qint64 high_raw{0};
  qint64 low_raw{0};
  qint64 turnover_raw{0};
  qint64 volume_lots{0};
  int quality{0};
};

struct BarEvent {
  QString symbol;
  qint64 ts{0};
  qint64 open_raw{0};
  qint64 high_raw{0};
  qint64 low_raw{0};
  qint64 close_raw{0};
  qint64 volume_lots{0};
  int quality{0};
};

// 历史预热：启动/重启/切换周期时一次性补齐的已封口 Bar（按时间升序）。
struct HistoryEvent {
  QString symbol;
  QVector<BarEvent> bars;
};

// 实验设置请求：UI → 工作线程；重启沙盒前归档上一轮。
struct SettingsRequest {
  QString model{QStringLiteral("ma_cross")};
  QString cash{QStringLiteral("10000000.00")};
  QString min_fee{QStringLiteral("0.00")};
  qint64 slippage_bps{2};
  qint64 fee_bps{3};
  qint64 max_volume_ratio_bps{0};
  QString pricing{QStringLiteral("next_quote")};
  QString timeframe{QStringLiteral("m1")};
  QMap<QString, QString> params;
  // A 股现实约束：默认全部开启；可在个人中心关闭后在「应用设置并重开」生效。
  bool enforce_lot_size{true};
  bool t_plus_one{true};
  bool price_limit{true};
};

Q_DECLARE_METATYPE(QuoteEvent)
Q_DECLARE_METATYPE(BarEvent)
Q_DECLARE_METATYPE(HistoryEvent)
Q_DECLARE_METATYPE(SettingsRequest)
