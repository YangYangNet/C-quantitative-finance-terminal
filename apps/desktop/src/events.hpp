#pragma once

#include <QMetaType>
#include <QString>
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

Q_DECLARE_METATYPE(QuoteEvent)
Q_DECLARE_METATYPE(BarEvent)
