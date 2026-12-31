#include "command_palette.hpp"

#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>

#include <algorithm>

CommandPalette::CommandPalette(QWidget* parent) : QDialog(parent) {
  setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
  setModal(true);
  setFixedWidth(560);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  input_ = new QLineEdit(this);
  input_->setObjectName("paletteInput");
  input_->setPlaceholderText("输入命令、合约代码或 decision_id…  ↑↓ 选择 · Enter 执行 · Esc 关闭");
  input_->installEventFilter(this);
  lay->addWidget(input_);

  list_ = new QListWidget(this);
  list_->setObjectName("paletteList");
  list_->setMaximumHeight(320);
  lay->addWidget(list_);

  connect(input_, &QLineEdit::textChanged, this, [this](const QString&) { refilter(); });
  connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
    if (!item) return;
    const QString id = item->data(Qt::UserRole).toString();
    accept();
    emit chosen(id);
  });
  setStyleSheet(
      "QDialog{background:#161a22;border:1px solid #323b4a;}"
      "QLineEdit{background:#0f1218;border:1px solid #3b62a0;border-radius:4px;color:#e8edf5;"
      "padding:7px 9px;font-size:13px;}"
      "QListWidget{background:#12151b;border:1px solid #222731;color:#d7dce5;outline:0;}"
      "QListWidget::item{padding:6px 8px;}"
      "QListWidget::item:selected{background:#26324a;}");
}

void CommandPalette::set_items(const QVector<PaletteItem>& items) {
  items_ = items;
  refilter();
}

void CommandPalette::focus_input() {
  input_->clear();
  refilter();
  input_->setFocus();
}

bool CommandPalette::eventFilter(QObject* obj, QEvent* event) {
  if (obj == input_ && event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Down) {
      const int next = std::min(list_->currentRow() + 1, list_->count() - 1);
      list_->setCurrentRow(next);
      return true;
    }
    if (key->key() == Qt::Key_Up) {
      list_->setCurrentRow(std::max(0, list_->currentRow() - 1));
      return true;
    }
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      if (auto* item = list_->currentItem()) {
        const QString id = item->data(Qt::UserRole).toString();
        accept();
        emit chosen(id);
      }
      return true;
    }
    if (key->key() == Qt::Key_Escape) {
      reject();
      return true;
    }
  }
  return QDialog::eventFilter(obj, event);
}

void CommandPalette::refilter() {
  list_->clear();
  const QString query = input_->text().trimmed().toLower();
  for (const auto& item : items_) {
    const QString haystack = (item.title + " " + item.hint + " " + item.id).toLower();
    if (!query.isEmpty() && !haystack.contains(query)) continue;
    auto* row = new QListWidgetItem(QString("%1    %2").arg(item.title, item.hint), list_);
    row->setData(Qt::UserRole, item.id);
  }
  if (list_->count() > 0) list_->setCurrentRow(0);
}
