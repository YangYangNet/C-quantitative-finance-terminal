#include "toast.hpp"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

ToastHost::ToastHost(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_StyledBackground, false);
  setStyleSheet("background:transparent;");
  layout_ = new QVBoxLayout(this);
  layout_->setContentsMargins(0, 0, 0, 0);
  layout_->setSpacing(6);
  layout_->addStretch(1);
  hide();
}

void ToastHost::toast(const QString& text, bool error, int duration_ms) {
  // 最多堆叠 3 条：超出时移除最旧的一条。
  while (layout_->count() > 3) {
    QLayoutItem* item = layout_->takeAt(0);
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  auto* frame = new QFrame(this);
  frame->setObjectName("toastFrame");
  frame->setStyleSheet(
      error ? "QFrame#toastFrame{background:#3a1f1f;border:1px solid #a3423c;border-radius:6px;}"
              "QLabel{color:#ffd7d2;background:transparent;}"
            : "QFrame#toastFrame{background:#1f2a3a;border:1px solid #3b62a0;border-radius:6px;}"
              "QLabel{color:#dbe7ff;background:transparent;}");
  auto* lay = new QHBoxLayout(frame);
  lay->setContentsMargins(10, 7, 10, 7);
  auto* label = new QLabel(text, frame);
  label->setWordWrap(true);
  label->setMaximumWidth(320);
  lay->addWidget(label);
  layout_->insertWidget(layout_->count() - 1, frame);
  show();
  reposition();
  raise();
  QTimer::singleShot(duration_ms, frame, [this, frame] {
    layout_->removeWidget(frame);
    frame->deleteLater();
    if (layout_->count() <= 2) hide();  // 仅剩 stretch
  });
}

void ToastHost::reposition() {
  if (parentWidget() == nullptr) return;
  const int w = 360;
  const int h = std::max(60, layout_->sizeHint().height());
  const int x = parentWidget()->width() - w - 20;
  const int y = parentWidget()->height() - h - 54;
  setGeometry(x, y, w, h);
}

void ToastHost::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  reposition();
}
