#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

class QLineEdit;
class QListWidget;

struct PaletteItem {
  QString id;
  QString title;
  QString hint;
};

// 命令面板：Ctrl+K 打开，输入即过滤合约/命令/最近决策，上下选择、回车执行、Esc 关闭。
class CommandPalette : public QDialog {
  Q_OBJECT
 public:
  explicit CommandPalette(QWidget* parent = nullptr);
  void set_items(const QVector<PaletteItem>& items);
  void focus_input();

 signals:
  void chosen(const QString& id);

 protected:
  bool eventFilter(QObject* obj, QEvent* event) override;

 private:
  void refilter();

  QLineEdit* input_{nullptr};
  QListWidget* list_{nullptr};
  QVector<PaletteItem> items_;
};
