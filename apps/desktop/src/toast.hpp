#pragma once

#include <QWidget>

class QVBoxLayout;

// 轻量 Toast：仅用于失败与需决策事项；3 秒消失、最多堆叠 3 条；成功操作不弹。
class ToastHost : public QWidget {
  Q_OBJECT
 public:
  explicit ToastHost(QWidget* parent = nullptr);
  void toast(const QString& text, bool error = true, int duration_ms = 3000);
  void reposition();

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  QVBoxLayout* layout_{nullptr};
};
