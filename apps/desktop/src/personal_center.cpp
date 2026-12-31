#include "personal_center.hpp"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QStringList>
#include <QTimer>
#include <QUuid>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "icons.hpp"
#include "qft/archive/archive.hpp"
#include "qft/core/decimal.hpp"
#include "qft/storage/lake.hpp"
#include "qft/strategy/strategy.hpp"

// 存储占用条：按字节比例绘制彩色分段。
class UsageBar : public QWidget {
 public:
  explicit UsageBar(QWidget* parent = nullptr) : QWidget(parent) {
    setFixedHeight(8);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }
  void set_data(const QVector<QPair<qint64, QColor>>& segments) {
    segments_ = segments;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    QColor bg(0x2c, 0x34, 0x42);
    if (dark_) bg = QColor(0x2c, 0x34, 0x42);
    else bg = QColor(0xcb, 0xd3, 0xe0);
    p.setBrush(bg);
    p.drawRoundedRect(rect(), 4.0, 4.0);
    qint64 total = 0;
    for (const auto& seg : segments_) total += std::max<qint64>(0, seg.first);
    if (total <= 0) return;
    p.setClipRect(rect());
    double x = 0.0;
    const double w = static_cast<double>(width());
    for (const auto& seg : segments_) {
      if (seg.first <= 0) continue;
      const double sw = w * static_cast<double>(seg.first) / static_cast<double>(total);
      p.setBrush(seg.second);
      p.drawRect(QRectF(x, 0.0, sw, static_cast<double>(height())));
      x += sw;
    }
  }

 public:
  bool dark_{true};

 private:
  QVector<QPair<qint64, QColor>> segments_;
};

// ---------------------------------------------------------------------------
// 自绘开关（QSS 无法表达滑动 knob，用最小自绘实现，颜色随主题更新）。
class ToggleSwitch : public QAbstractButton {
 public:
  explicit ToggleSwitch(QWidget* parent = nullptr) : QAbstractButton(parent) {
    setCheckable(true);
    setFixedSize(36, 20);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
  }
  void set_colors(const QColor& on, const QColor& off, const QColor& knob) {
    on_ = on;
    off_ = off;
    knob_ = knob;
    update();
  }
  QSize sizeHint() const override { return QSize(36, 20); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor track = isChecked() ? on_ : off_;
    if (!isEnabled()) track.setAlpha(90);
    p.setPen(Qt::NoPen);
    p.setBrush(track);
    p.drawRoundedRect(QRectF(0.0, 2.0, width(), height() - 4.0), 8.0, 8.0);
    QColor knob = knob_;
    if (!isEnabled()) knob.setAlpha(170);
    p.setBrush(knob);
    const qreal d = 12.0;
    const qreal x = isChecked() ? width() - d - 2.0 : 2.0;
    p.drawEllipse(QRectF(x, (height() - d) / 2.0, d, d));
    if (hasFocus()) {
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(on_, 1.2));
      p.drawRoundedRect(QRectF(0.6, 0.6, width() - 1.2, height() - 1.2), 9.0, 9.0);
    }
  }

 private:
  QColor on_{0x4f, 0x8c, 0xff};
  QColor off_{0x2c, 0x34, 0x42};
  QColor knob_{0xff, 0xff, 0xff};
};

namespace {

// 字符串千分位分组：保留符号与小数部分不变。
QString group_number(const QString& text) {
  bool negative = text.startsWith('-');
  const QString body = negative ? text.mid(1) : text;
  const int dot = body.indexOf('.');
  const QString int_part = dot < 0 ? body : body.left(dot);
  const QString frac_part = dot < 0 ? QString() : body.mid(dot);
  QString out;
  for (int i = 0; i < int_part.size(); ++i) {
    if (i > 0 && (int_part.size() - i) % 3 == 0) out += ',';
    out += int_part.at(i);
  }
  return (negative ? QStringLiteral("-") : QString()) + out + frac_part;
}

QString money_text(qint64 raw, bool grouping = true, int decimals = 2) {
  const QString text = QString::fromStdString(qft::core::Decimal::from_raw(raw).to_string(decimals));
  return grouping ? group_number(text) : text;
}

QString format_bytes(qint64 bytes) {
  const double value = static_cast<double>(bytes);
  if (bytes < 1024) return QString("%1 B").arg(bytes);
  if (bytes < 1024LL * 1024LL) return QString("%1 KB").arg(value / 1024.0, 0, 'f', 1);
  if (bytes < 1024LL * 1024LL * 1024LL) {
    return QString("%1 MB").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
  }
  return QString("%1 GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QString pricing_label(const QString& code) {
  if (code == "next_bar_open") return QStringLiteral("下一根 Bar 开盘价");
  if (code == "limit") return QStringLiteral("限价触发");
  if (code == "next_quote") return QStringLiteral("下一笔真实行情");
  return code.isEmpty() ? QStringLiteral("—") : code;
}

QString timeframe_label(const QString& code) {
  if (code == "m1") return QStringLiteral("1 分钟");
  if (code == "m5") return QStringLiteral("5 分钟");
  if (code == "m15") return QStringLiteral("15 分钟");
  if (code == "h1") return QStringLiteral("60 分钟");
  if (code == "d1") return QStringLiteral("日线");
  return code.isEmpty() ? QStringLiteral("—") : code;
}

QString strategy_version(const QString& model) {
  auto strat = qft::strategy::StrategyRegistry::instance().create(model.toStdString());
  if (!strat) return QStringLiteral("—");
  return QString::fromStdString(std::string(strat->version()));
}

QString params_text(const QMap<QString, QString>& params, const QString& sep = QStringLiteral(" · ")) {
  QStringList parts;
  const QStringList preferred{"fast", "slow", "lots"};
  QStringList done;
  for (const QString& key : preferred) {
    if (params.contains(key)) {
      parts << key + "=" + params.value(key);
      done << key;
    }
  }
  for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
    if (!done.contains(it.key())) parts << it.key() + "=" + it.value();
  }
  return parts.join(sep);
}

QMap<QString, QString> schema_default_params(const QString& model) {
  QMap<QString, QString> out;
  auto strat = qft::strategy::StrategyRegistry::instance().create(model.toStdString());
  if (!strat) return out;
  for (const auto& spec : strat->schema().specs()) {
    out.insert(QString::fromStdString(spec.name), QString::fromStdString(spec.default_value));
  }
  return out;
}

QJsonObject read_json(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  return doc.isObject() ? doc.object() : QJsonObject{};
}

std::pair<qint64, int> dir_stats(const QString& path, const QString& suffix = QString()) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path root(path.toStdWString());
  if (!fs::exists(root, ec)) return {0, 0};
  qint64 bytes = 0;
  int files = 0;
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    if (!suffix.isEmpty()) {
      const QString name = QString::fromStdWString(it->path().filename().wstring());
      if (!name.endsWith(suffix, Qt::CaseInsensitive)) continue;
    }
    const auto size = it->file_size(ec);
    if (!ec) bytes += static_cast<qint64>(size);
    ++files;
  }
  return {bytes, files};
}

int count_experiments(const QString& experiments_root) {
  const QDir dir(experiments_root);
  const QStringList dirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  int n = 0;
  for (const QString& name : dirs) {
    if (QFileInfo::exists(dir.filePath(name + "/experiment.json"))) ++n;
  }
  return n;
}

bool copy_tree_files(const std::filesystem::path& src, const std::filesystem::path& dst, int* copied,
                     QString* error) {
  namespace fs = std::filesystem;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    const fs::path rel = fs::relative(it->path(), src, ec);
    if (ec) break;
    const fs::path target = dst / rel;
    if (it->is_directory(ec)) {
      fs::create_directories(target, ec);
      if (ec) {
        *error = QString::fromStdString(ec.message());
        return false;
      }
    } else if (it->is_regular_file(ec)) {
      fs::create_directories(target.parent_path(), ec);
      if (ec) {
        *error = QString::fromStdString(ec.message());
        return false;
      }
      fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        *error = QStringLiteral("%1: %2").arg(QString::fromStdWString(rel.wstring()),
                                              QString::fromStdString(ec.message()));
        return false;
      }
      if (copied) ++(*copied);
    }
  }
  if (ec) {
    *error = QString::fromStdString(ec.message());
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 卡片与行辅助

QFrame* make_rule(QWidget* parent) {
  auto* line = new QFrame(parent);
  line->setObjectName("pcRule");
  line->setFixedHeight(1);
  return line;
}

void add_rule(QVBoxLayout* layout, QWidget* parent) {
  layout->addWidget(make_rule(parent));
}

// 创建一个带标题栏的卡片，并把内部垂直 layout 作为 out 返回。
QFrame* make_card_with_layout(QWidget* parent, const QString& title, const QString& hint,
                              QVBoxLayout** body_out, QHBoxLayout** head_out = nullptr) {
  auto* card = new QFrame(parent);
  card->setObjectName("pcCard");
  auto* lay = new QVBoxLayout(card);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);

  auto* head = new QWidget(card);
  head->setObjectName("pcCardHead");
  auto* hl = new QHBoxLayout(head);
  hl->setContentsMargins(14, 11, 14, 11);
  hl->setSpacing(8);
  auto* title_label = new QLabel(title, head);
  title_label->setObjectName("pcCardTitle");
  hl->addWidget(title_label);
  if (!hint.isEmpty()) {
    auto* hint_label = new QLabel(hint, head);
    hint_label->setObjectName("pcHint");
    hint_label->setWordWrap(true);
    hl->addWidget(hint_label, 1);
  } else {
    hl->addStretch(1);
  }
  lay->addWidget(head);
  if (head_out) *head_out = hl;
  if (body_out) *body_out = lay;
  return card;
}

QFrame* make_setting_row(QWidget* parent, const QString& title, const QString& desc,
                         QWidget* control) {
  auto* row = new QFrame(parent);
  row->setObjectName("pcRow");
  auto* hl = new QHBoxLayout(row);
  hl->setContentsMargins(14, 11, 14, 11);
  hl->setSpacing(16);
  auto* left = new QVBoxLayout();
  left->setContentsMargins(0, 0, 0, 0);
  left->setSpacing(2);
  auto* t = new QLabel(title, row);
  t->setObjectName("pcRowTitle");
  left->addWidget(t);
  if (!desc.isEmpty()) {
    auto* d = new QLabel(desc, row);
    d->setObjectName("pcDesc");
    d->setWordWrap(true);
    left->addWidget(d);
  }
  hl->addLayout(left, 1);
  if (control != nullptr) {
    control->setParent(row);
    hl->addWidget(control, 0, Qt::AlignVCenter | Qt::AlignRight);
  }
  return row;
}

QLabel* add_kv_row(QVBoxLayout* layout, QWidget* parent, const QString& key,
                   const QString& initial, bool mono = true) {
  add_rule(layout, parent);
  auto* row = new QWidget(parent);
  auto* hl = new QHBoxLayout(row);
  hl->setContentsMargins(14, 8, 14, 8);
  hl->setSpacing(16);
  auto* k = new QLabel(key, row);
  k->setObjectName("pcMuted");
  hl->addWidget(k);
  hl->addStretch(1);
  auto* v = new QLabel(initial, row);
  v->setObjectName(mono ? "pcVal" : "pcPlainVal");
  v->setWordWrap(false);
  v->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  hl->addWidget(v);
  layout->addWidget(row);
  return v;
}

QWidget* make_segmented(QWidget* parent, const QStringList& labels, const QStringList& data,
                        QVector<QPushButton*>* out_buttons) {
  auto* frame = new QFrame(parent);
  frame->setObjectName("pcSeg");
  auto* hl = new QHBoxLayout(frame);
  hl->setContentsMargins(2, 2, 2, 2);
  hl->setSpacing(1);
  auto* group = new QButtonGroup(frame);
  group->setExclusive(true);
  for (int i = 0; i < labels.size(); ++i) {
    auto* b = new QPushButton(labels[i], frame);
    b->setObjectName("pcSegBtn");
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setProperty("segData", i < data.size() ? data[i] : labels[i]);
    group->addButton(b, i);
    hl->addWidget(b);
    if (out_buttons) out_buttons->push_back(b);
  }
  return frame;
}

}  // namespace

// ---------------------------------------------------------------------------
// PersonalCenterPage

PersonalCenterPage::PersonalCenterPage(QString data_root, QWidget* parent)
    : QWidget(parent), data_root_(std::move(data_root)) {
  setObjectName("profilePage");
  setAttribute(Qt::WA_StyledBackground, true);
  setFocusPolicy(Qt::StrongFocus);

  toast_timer_ = new QTimer(this);
  toast_timer_->setSingleShot(true);
  connect(toast_timer_, &QTimer::timeout, this, [this] {
    if (pc_toast_) pc_toast_->hide();
  });

  build_ui();
  apply_theme(true, up_color_, down_color_);
  refresh_profile();
  reload_preferences();
  refresh_archive();
}

// ---- 顶栏 ---------------------------------------------------------------

QWidget* PersonalCenterPage::build_top_bar() {
  auto* bar = new QWidget(this);
  bar->setObjectName("pcTopBar");
  bar->setFixedHeight(46);
  auto* hl = new QHBoxLayout(bar);
  hl->setContentsMargins(14, 0, 14, 0);
  hl->setSpacing(10);

  auto* title = new QLabel("QFT 沙盒", bar);
  title->setObjectName("pcAppTitle");
  hl->addWidget(title);
  auto* sub = new QLabel("虚拟资金决策沙盒", bar);
  sub->setObjectName("pcMuted");
  hl->addWidget(sub);

  auto* badge = new QLabel("个人中心", bar);
  badge->setObjectName("pcBadge");
  hl->addWidget(badge);
  hl->addStretch(1);

  auto* back = new QPushButton("返回工作台", bar);
  back->setObjectName("pcBtn");
  back->setIcon(make_line_icon("back", QColor(0x8b, 0x94, 0xa6)));
  back->setIconSize(QSize(14, 14));
  register_icon(back, "back", "muted");
  back->setToolTip("返回五区行情工作台（Esc）");
  connect(back, &QPushButton::clicked, this, &PersonalCenterPage::backRequested);
  hl->addWidget(back);

  auto* tag = new QLabel("虚拟资金 · 不进市场", bar);
  tag->setObjectName("pcTag");
  hl->addWidget(tag);

  live_label_ = new QLabel("真实行情 · 实时接入", bar);
  live_label_->setObjectName("pcLive");
  hl->addWidget(live_label_);

  auto* avatar = new QLabel("Q", bar);
  avatar->setObjectName("pcAvatarMini");
  avatar->setAlignment(Qt::AlignCenter);
  avatar->setFixedSize(28, 28);
  hl->addWidget(avatar);
  return bar;
}

// ---- 左侧档案栏 ---------------------------------------------------------

QWidget* PersonalCenterPage::build_rail() {
  auto* rail = new QWidget(this);
  rail->setObjectName("pcRail");
  rail->setFixedWidth(250);
  auto* lay = new QVBoxLayout(rail);
  lay->setContentsMargins(12, 16, 12, 12);
  lay->setSpacing(0);

  // 档案卡
  auto* profile = new QWidget(rail);
  auto* pfl = new QVBoxLayout(profile);
  pfl->setContentsMargins(6, 4, 6, 14);
  pfl->setSpacing(0);
  auto* ph = new QHBoxLayout();
  ph->setContentsMargins(0, 0, 0, 0);
  ph->setSpacing(12);
  auto* avatar = new QLabel("Q", profile);
  avatar->setObjectName("pcAvatarLarge");
  avatar->setAlignment(Qt::AlignCenter);
  avatar->setFixedSize(52, 52);
  ph->addWidget(avatar, 0, Qt::AlignTop);

  auto* pv = new QVBoxLayout();
  pv->setContentsMargins(0, 0, 0, 0);
  pv->setSpacing(3);
  auto* name_row = new QHBoxLayout();
  name_row->setContentsMargins(0, 0, 0, 0);
  name_row->setSpacing(4);
  name_label_ = new QLabel("本地用户", profile);
  name_label_->setObjectName("pcProfileName");
  name_row->addWidget(name_label_);
  auto* edit_btn = new QPushButton(profile);
  edit_btn->setObjectName("pcIconBtn");
  edit_btn->setFixedSize(24, 24);
  edit_btn->setIcon(make_line_icon("edit", QColor(0x8b, 0x94, 0xa6)));
  edit_btn->setIconSize(QSize(14, 14));
  edit_btn->setToolTip("编辑昵称（仅保存在本机）");
  register_icon(edit_btn, "edit", "muted");
  connect(edit_btn, &QPushButton::clicked, this, &PersonalCenterPage::edit_nickname);
  name_row->addWidget(edit_btn);
  name_row->addStretch(1);
  pv->addLayout(name_row);

  auto* psub = new QLabel("本地档案 · 无需登录 · 无云端同步", profile);
  psub->setObjectName("pcMuted");
  psub->setWordWrap(true);
  pv->addWidget(psub);
  ph->addLayout(pv, 1);
  pfl->addLayout(ph);

  auto* chips = new QHBoxLayout();
  chips->setContentsMargins(0, 9, 0, 0);
  chips->setSpacing(5);
  id_chip_ = new QLabel("ID QFT-LOCAL", profile);
  id_chip_->setObjectName("pcMiniChip");
  chips->addWidget(id_chip_);
  auto* single = new QLabel("单机运行", profile);
  single->setObjectName("pcMiniChipOk");
  chips->addWidget(single);
  chips->addStretch(1);
  pfl->addLayout(chips);
  lay->addWidget(profile);
  auto* sep = make_rule(rail);
  lay->addWidget(sep);

  auto* group_label = new QLabel("个人中心", rail);
  group_label->setObjectName("pcNavGroup");
  group_label->setContentsMargins(8, 14, 8, 6);
  lay->addWidget(group_label);

  struct NavDef {
    const char* label;
    const char* icon;
  };
  const NavDef defs[] = {{"概览", "home"},
                         {"偏好设置", "sliders"},
                         {"交易与模型", "candles"},
                         {"数据与存储", "database"},
                         {"关于与声明", "info"}};
  auto* group = new QButtonGroup(rail);
  group->setExclusive(true);
  for (int i = 0; i < 5; ++i) {
    auto* b = new QPushButton(QString::fromUtf8(defs[i].label), rail);
    b->setObjectName("pcNav");
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setIcon(make_line_icon(defs[i].icon, QColor(0x8b, 0x94, 0xa6)));
    b->setIconSize(QSize(16, 16));
    register_icon(b, defs[i].icon, "muted");
    group->addButton(b, i);
    lay->addWidget(b);
    nav_buttons_.push_back(b);
  }
  lay->addStretch(1);

  auto* safe = new QFrame(rail);
  safe->setObjectName("pcSafeCard");
  auto* sl = new QVBoxLayout(safe);
  sl->setContentsMargins(10, 10, 10, 9);
  sl->setSpacing(4);
  auto* st = new QLabel("虚拟资金 · 不进市场", safe);
  st->setObjectName("pcSafeTitle");
  sl->addWidget(st);
  auto* sd = new QLabel("不连接券商、不发送真实委托、不涉及真实资金。所有盈亏均为虚拟模拟结果。",
                        safe);
  sd->setObjectName("pcSafeDesc");
  sd->setWordWrap(true);
  sl->addWidget(sd);
  lay->addWidget(safe);

  auto* foot = new QLabel("QFT 沙盒 v1.0.0 · 本地单机", rail);
  foot->setObjectName("pcFaint");
  foot->setAlignment(Qt::AlignCenter);
  foot->setContentsMargins(0, 10, 0, 2);
  lay->addWidget(foot);

  connect(group, &QButtonGroup::idClicked, this, [this](int id) {
    if (id < 0 || id >= nav_buttons_.size()) return;
    if (id == 0 || id == 3) refresh_archive();
    if (stack_) stack_->setCurrentIndex(id);
  });
  return rail;
}

// ---- 页面：概览 ---------------------------------------------------------

QWidget* PersonalCenterPage::build_overview() {
  auto* page = new QWidget(this);
  auto* root = new QVBoxLayout(page);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(14);

  // 标题行
  auto* head = new QHBoxLayout();
  auto* ht = new QVBoxLayout();
  ht->setContentsMargins(0, 0, 0, 0);
  ht->setSpacing(2);
  auto* h1 = new QLabel("概览", page);
  h1->setObjectName("pcH1");
  ht->addWidget(h1);
  auto* hs = new QLabel("本地档案、实验摘要与当前默认配置。", page);
  hs->setObjectName("pcMuted");
  ht->addWidget(hs);
  head->addLayout(ht, 1);
  auto* pref_btn = new QPushButton("偏好设置", page);
  pref_btn->setObjectName("pcBtn");
  connect(pref_btn, &QPushButton::clicked, this, [this] { show_tab("preferences"); });
  head->addWidget(pref_btn, 0, Qt::AlignBottom);
  auto* work_btn = new QPushButton("进入工作台", page);
  work_btn->setObjectName("pcBtnPrimary");
  primary_buttons_.push_back(work_btn);
  work_btn->setIcon(make_line_icon("candles", QColor(0xff, 0xff, 0xff)));
  work_btn->setIconSize(QSize(14, 14));
  register_icon(work_btn, "candles", "white");
  connect(work_btn, &QPushButton::clicked, this, &PersonalCenterPage::backRequested);
  head->addWidget(work_btn, 0, Qt::AlignBottom);
  root->addLayout(head);

  // 四张统计卡
  auto* stats = new QHBoxLayout();
  stats->setContentsMargins(0, 0, 0, 0);
  stats->setSpacing(10);
  auto make_stat = [&](const QString& label, QLabel*& value_out, QLabel*& sub_out,
                       const QString& initial_sub) {
    auto* card = new QFrame(page);
    card->setObjectName("pcCard");
    auto* vl = new QVBoxLayout(card);
    vl->setContentsMargins(14, 12, 14, 11);
    vl->setSpacing(4);
    auto* l = new QLabel(label, card);
    l->setObjectName("pcMuted");
    vl->addWidget(l);
    value_out = new QLabel("—", card);
    value_out->setObjectName("pcStatValue");
    vl->addWidget(value_out);
    sub_out = new QLabel(initial_sub, card);
    sub_out->setObjectName("pcFaint");
    sub_out->setWordWrap(true);
    vl->addWidget(sub_out);
    stats->addWidget(card, 1);
  };
  QLabel* dummy_sub = nullptr;
  QLabel* sub_rounds = nullptr;
  QLabel* sub_samples = nullptr;
  make_stat("累计实验", stat_rounds_, sub_rounds, "本机归档，含已完成与已归档会话");
  make_stat("累计决策", stat_decisions_, stat_decisions_sub_, "成交 — 笔 · 拒绝 — 笔");
  make_stat("抛出样本", stat_samples_, sub_samples, "每笔 SELL / EXIT 成交对应一条");
  make_stat("累计已实现盈亏", stat_pnl_, dummy_sub, "虚拟资金口径 · 不含未实现");
  root->addLayout(stats);

  // 两列：最近实验 + 默认实验配置
  auto* cols = new QHBoxLayout();
  cols->setContentsMargins(0, 0, 0, 0);
  cols->setSpacing(14);

  QVBoxLayout* recent_body = nullptr;
  QHBoxLayout* recent_head = nullptr;
  auto* recent_card =
      make_card_with_layout(page, "最近实验", "仅展示档案记录，不按收益排名", &recent_body, &recent_head);
  auto* all_btn = new QPushButton("全部档案", recent_card);
  all_btn->setObjectName("pcLink");
  connect(all_btn, &QPushButton::clicked, this, &PersonalCenterPage::openExperimentsRequested);
  recent_head->addWidget(all_btn);
  add_rule(recent_body, recent_card);
  recent_layout_ = new QVBoxLayout();
  recent_layout_->setContentsMargins(0, 0, 0, 0);
  recent_layout_->setSpacing(0);
  recent_body->addLayout(recent_layout_);
  auto* recent_foot = new QLabel(
      "未运行研究层的实验显示「未评估」；走完留出段检验的实验显式给出结论。", recent_card);
  recent_foot->setObjectName("pcHint");
  recent_foot->setWordWrap(true);
  recent_foot->setContentsMargins(14, 9, 14, 9);
  add_rule(recent_body, recent_card);
  recent_body->addWidget(recent_foot);
  recent_body->addStretch(1);
  cols->addWidget(recent_card, 106);

  QVBoxLayout* sum_body = nullptr;
  QHBoxLayout* sum_head = nullptr;
  auto* sum_card = make_card_with_layout(page, "默认实验配置", QString(), &sum_body, &sum_head);
  auto* edit_btn = new QPushButton("编辑", sum_card);
  edit_btn->setObjectName("pcLink");
  connect(edit_btn, &QPushButton::clicked, this, [this] { show_tab("trading"); });
  sum_head->addWidget(edit_btn);
  sum_cash_ = add_kv_row(sum_body, sum_card, "初始虚拟资金", "—");
  sum_model_ = add_kv_row(sum_body, sum_card, "默认模型 / 参数", "—");
  sum_assumptions_ = add_kv_row(sum_body, sum_card, "成交假设", "—");
  sum_pricing_ = add_kv_row(sum_body, sum_card, "成交价规则", "—", false);
  sum_timeframe_ = add_kv_row(sum_body, sum_card, "周期 / 复权", "—", false);
  sum_body->addStretch(1);
  cols->addWidget(sum_card, 94);
  root->addLayout(cols);

  // 数据与存储摘要
  QVBoxLayout* store_body = nullptr;
  QHBoxLayout* store_head = nullptr;
  auto* store_card = make_card_with_layout(page, "数据与存储", QString(), &store_body, &store_head);
  auto* open_btn = new QPushButton("打开数据目录", store_card);
  open_btn->setObjectName("pcBtn");
  open_btn->setIcon(make_line_icon("folder", QColor(0x8b, 0x94, 0xa6)));
  open_btn->setIconSize(QSize(14, 14));
  register_icon(open_btn, "folder", "muted");
  connect(open_btn, &QPushButton::clicked, this, &PersonalCenterPage::action_open_data);
  store_head->addWidget(open_btn);
  add_rule(store_body, store_card);

  auto* cells = new QWidget(store_card);
  auto* ch = new QHBoxLayout(cells);
  ch->setContentsMargins(0, 0, 0, 0);
  ch->setSpacing(0);
  auto make_cell = [&](const QString& label, QLabel*& value_out, QLabel*& sub_out) {
    auto* cell = new QWidget(cells);
    auto* vl = new QVBoxLayout(cell);
    vl->setContentsMargins(14, 12, 14, 12);
    vl->setSpacing(4);
    auto* l = new QLabel(label, cell);
    l->setObjectName("pcHint");
    vl->addWidget(l);
    value_out = new QLabel("—", cell);
    value_out->setObjectName("pcPathValue");
    value_out->setWordWrap(true);
    vl->addWidget(value_out);
    sub_out = new QLabel(QString(), cell);
    sub_out->setObjectName("pcMuted");
    sub_out->setWordWrap(true);
    vl->addWidget(sub_out);
    ch->addWidget(cell, 1);
  };
  QLabel* ov_path_sub = nullptr;
  QLabel* ov_exp_sub = nullptr;
  QLabel* ov_lake_sub = nullptr;
  make_cell("数据根目录", ov_data_path_, ov_path_sub);
  make_cell("实验档案", ov_store_exp_, ov_exp_sub);
  make_cell("行情数据湖 / 日志", ov_store_lake_, ov_lake_sub);
  ov_path_sub->setText("本机数据目录");
  ov_exp_sub->setText("—");
  ov_lake_sub->setText("—");
  store_body->addWidget(cells);
  root->addWidget(store_card);
  root->addStretch(1);
  return page;
}

// ---- 页面：偏好设置 -----------------------------------------------------

QWidget* PersonalCenterPage::build_preferences() {
  auto* page = new QWidget(this);
  auto* root = new QVBoxLayout(page);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(14);

  auto* head = new QHBoxLayout();
  auto* ht = new QVBoxLayout();
  ht->setContentsMargins(0, 0, 0, 0);
  ht->setSpacing(2);
  auto* h1 = new QLabel("偏好设置", page);
  h1->setObjectName("pcH1");
  ht->addWidget(h1);
  auto* hs = new QLabel("外观、工作区与界面行为；修改只影响本机，不涉及任何真实账户。", page);
  hs->setObjectName("pcMuted");
  ht->addWidget(hs);
  head->addLayout(ht, 1);
  auto* save = new QPushButton("保存设置", page);
  save->setObjectName("pcBtnPrimary");
  primary_buttons_.push_back(save);
  save->setIcon(make_line_icon("save", QColor(0xff, 0xff, 0xff)));
  save->setIconSize(QSize(14, 14));
  register_icon(save, "save", "white");
  connect(save, &QPushButton::clicked, this, [this] {
    reload_preferences();
    toast("偏好已保存在本机设置");
  });
  head->addWidget(save, 0, Qt::AlignBottom);
  root->addLayout(head);

  // 外观
  QVBoxLayout* body = nullptr;
  auto* card = make_card_with_layout(page, "外观", QString(), &body);
  add_rule(body, card);

  QVector<QPushButton*> theme_btns;
  auto* theme_seg = make_segmented(card, {"深色", "浅色", "跟随系统"}, {"dark", "light", "system"},
                                   &theme_btns);
  theme_dark_btn_ = theme_btns.value(0);
  theme_light_btn_ = theme_btns.value(1);
  theme_system_btn_ = theme_btns.value(2);
  for (QPushButton* b : theme_btns) {
    connect(b, &QPushButton::clicked, this, [this, b] {
      emit themeModeChanged(b->property("segData").toString());
    });
  }
  body->addWidget(make_setting_row(card, "主题", "深浅双主题；选择「跟随系统」将随系统外观自动切换。",
                                   theme_seg));

  QVector<QPushButton*> updown_btns;
  auto* updown_seg = make_segmented(card, {"红涨绿跌", "绿涨红跌"}, {"cn", "us"}, &updown_btns);
  up_cn_btn_ = updown_btns.value(0);
  up_us_btn_ = updown_btns.value(1);
  for (QPushButton* b : updown_btns) {
    connect(b, &QPushButton::clicked, this, [this, b] {
      const bool red_up = b->property("segData").toString() == "cn";
      emit colorSchemeChanged(red_up);
      toast(red_up ? "涨跌色已切换为：红涨绿跌" : "涨跌色已切换为：绿涨红跌");
    });
  }
  body->addWidget(make_setting_row(card, "涨跌颜色", "图表、自选与盈亏数字统一生效；默认红涨绿跌。",
                                   updown_seg));

  flash_switch_ = new ToggleSwitch(card);
  switches_.push_back(flash_switch_);
  flash_switch_->setToolTip("自选价格变动时短暂闪烁行背景");
  connect(flash_switch_, &QAbstractButton::toggled, this, [this](bool on) {
    QSettings s;
    s.setValue("ui/flash", on);
    emit flashChanged(on);
  });
  body->addWidget(make_setting_row(card, "价格变动闪烁",
                                   "自选列表价格跳动时短暂闪烁行背景；默认关闭，减少盯盘干扰。",
                                   flash_switch_));

  thousands_switch_ = new ToggleSwitch(card);
  switches_.push_back(thousands_switch_);
  connect(thousands_switch_, &QAbstractButton::toggled, this, [this](bool on) {
    QSettings s;
    s.setValue("ui/thousands", on);
    emit thousandsChanged(on);
  });
  body->addWidget(make_setting_row(card, "数字千分位分组",
                                   "金额与卡片中的大数字显示千分位（如 10,000,000.00）。",
                                   thousands_switch_));
  root->addWidget(card);

  // 工作区与启动
  QVBoxLayout* wbody = nullptr;
  auto* wcard = make_card_with_layout(page, "工作区与启动", QString(), &wbody);
  add_rule(wbody, wcard);
  start_combo_ = new QComboBox(wcard);
  start_combo_->addItem("工作台（日内）", "work_day");
  start_combo_->addItem("工作台（研究）", "work_research");
  start_combo_->addItem("工作台（回放）", "work_replay");
  start_combo_->addItem("个人中心", "profile");
  start_combo_->setMinimumWidth(170);
  connect(start_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    QSettings s;
    s.setValue("ui/startPlace", start_combo_->currentData().toString());
  });
  wbody->addWidget(make_setting_row(wcard, "启动时打开",
                                    "决定程序启动后停留在哪个界面；工作台为默认的五区行情界面。",
                                    start_combo_));

  restore_switch_ = new ToggleSwitch(wcard);
  switches_.push_back(restore_switch_);
  connect(restore_switch_, &QAbstractButton::toggled, this, [this](bool on) {
    QSettings s;
    s.setValue("ui/restoreLayout", on);
  });
  wbody->addWidget(make_setting_row(wcard, "恢复上次布局与窗口尺寸",
                                    "关闭后每次启动都使用所选预置布局的默认面板比例。",
                                    restore_switch_));

  auto* fixed_off = new ToggleSwitch(wcard);
  switches_.push_back(fixed_off);
  fixed_off->setChecked(false);
  fixed_off->setEnabled(false);
  wbody->addWidget(make_setting_row(
      wcard, "启动后自动开始决策（固定关闭）",
      "安全设计：启动只接入行情并展示历史 K 线，默认不产生决策与虚拟成交；需在工作台手动点击「开始决策」。",
      fixed_off));

  auto* fixed_on = new ToggleSwitch(wcard);
  switches_.push_back(fixed_on);
  fixed_on->setChecked(true);
  fixed_on->setEnabled(false);
  wbody->addWidget(make_setting_row(
      wcard, "停止决策后持仓继续盯市（固定开启）",
      "停止只停止新决策（挂起未成交单作废），真实行情与已有虚拟持仓的估值照常更新。",
      fixed_on));
  root->addWidget(wcard);

  // 提示与反馈
  QVBoxLayout* nbody = nullptr;
  auto* ncard = make_card_with_layout(page, "提示与反馈", QString(), &nbody);
  add_rule(nbody, ncard);
  auto* toast_fixed = new ToggleSwitch(ncard);
  switches_.push_back(toast_fixed);
  toast_fixed->setChecked(true);
  toast_fixed->setEnabled(false);
  nbody->addWidget(make_setting_row(
      ncard, "失败时 Toast 提示（固定开启）",
      "仅用于失败与需确认事项（3 秒消失、最多堆叠 3 条）；正常操作不弹 Toast。", toast_fixed));

  gap_switch_ = new ToggleSwitch(ncard);
  switches_.push_back(gap_switch_);
  connect(gap_switch_, &QAbstractButton::toggled, this, [this](bool on) {
    QSettings s;
    s.setValue("ui/gapMarker", on);
    emit gapMarkerChanged(on);
  });
  nbody->addWidget(make_setting_row(
      ncard, "显示图表缺口标记",
      "行情被质量门判定为缺口时在图上画竖线；缺口处均线断开，不补价、不合成示例数据。",
      gap_switch_));
  root->addWidget(ncard);
  root->addStretch(1);
  return page;
}

// ---- 页面：交易与模型 ---------------------------------------------------

QWidget* PersonalCenterPage::build_trading() {
  auto* page = new QWidget(this);
  auto* root = new QVBoxLayout(page);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(14);

  auto* head = new QHBoxLayout();
  auto* ht = new QVBoxLayout();
  ht->setContentsMargins(0, 0, 0, 0);
  ht->setSpacing(2);
  auto* h1 = new QLabel("交易与模型", page);
  h1->setObjectName("pcH1");
  ht->addWidget(h1);
  auto* hs = new QLabel("新实验的默认资金、成交假设、模型参数与图表周期。不会追溯修改已归档实验。",
                        page);
  hs->setObjectName("pcMuted");
  ht->addWidget(hs);
  head->addLayout(ht, 1);
  auto* reset = new QPushButton("恢复默认", page);
  reset->setObjectName("pcBtn");
  connect(reset, &QPushButton::clicked, this, &PersonalCenterPage::reset_trading_form);
  head->addWidget(reset, 0, Qt::AlignBottom);
  auto* save = new QPushButton("保存配置", page);
  save->setObjectName("pcBtnPrimary");
  primary_buttons_.push_back(save);
  save->setIcon(make_line_icon("save", QColor(0xff, 0xff, 0xff)));
  save->setIconSize(QSize(14, 14));
  register_icon(save, "save", "white");
  connect(save, &QPushButton::clicked, this, &PersonalCenterPage::save_trading_defaults);
  head->addWidget(save, 0, Qt::AlignBottom);
  root->addLayout(head);

  auto make_field = [](QWidget* parent, const QString& label, QWidget* editor,
                       const QString& hint = QString()) {
    auto* cell = new QWidget(parent);
    auto* vl = new QVBoxLayout(cell);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(4);
    auto* l = new QLabel(label, cell);
    l->setObjectName("pcMuted");
    vl->addWidget(l);
    editor->setParent(cell);
    vl->addWidget(editor);
    if (!hint.isEmpty()) {
      auto* h = new QLabel(hint, cell);
      h->setObjectName("pcHint");
      h->setWordWrap(true);
      vl->addWidget(h);
    }
    return cell;
  };

  // 资金与成交假设
  QVBoxLayout* abody = nullptr;
  auto* acard = make_card_with_layout(page, "资金与成交假设", "每一轮实验都会把实际使用的假设写入档案",
                                      &abody);
  add_rule(abody, acard);
  auto* agrid_host = new QWidget(acard);
  auto* agrid = new QGridLayout(agrid_host);
  agrid->setContentsMargins(14, 13, 14, 13);
  agrid->setHorizontalSpacing(16);
  agrid->setVerticalSpacing(12);

  f_cash_ = new QLineEdit(acard);
  f_cash_->setObjectName("pcInput");
  f_slip_ = new QLineEdit(acard);
  f_slip_->setObjectName("pcInput");
  f_fee_ = new QLineEdit(acard);
  f_fee_->setObjectName("pcInput");
  f_minfee_ = new QLineEdit(acard);
  f_minfee_->setObjectName("pcInput");
  f_vol_ = new QLineEdit(acard);
  f_vol_->setObjectName("pcInput");
  f_pricing_ = new QComboBox(acard);
  f_pricing_->addItem("下一笔真实行情", "next_quote");
  f_pricing_->addItem("下一根 Bar 开盘价", "next_bar_open");
  f_pricing_->addItem("限价触发", "limit");

  agrid->addWidget(make_field(acard, "初始虚拟资金（元）", f_cash_,
                              "仅虚拟记账，不涉及真实资金。"), 0, 0);
  agrid->addWidget(make_field(acard, "滑点（基点 bp）", f_slip_,
                              "1bp = 0.01%；买入上滑、卖出下滑。"), 0, 1);
  agrid->addWidget(make_field(acard, "手续费（基点 bp）", f_fee_,
                              "按成交金额计算，买入与卖出各收一次。"), 0, 2);
  agrid->addWidget(make_field(acard, "最低手续费（元）", f_minfee_,
                              "不足最低值时按最低值收。"), 1, 0);
  agrid->addWidget(make_field(acard, "最大成交量占比（bp，0 表示不限制）", f_vol_,
                              "按当前行情成交量折算可成交上限；超限时按上限部分成交。"), 1, 1);
  agrid->addWidget(make_field(acard, "成交价规则", f_pricing_,
                              "严格用决策之后到达的真实价格，防未来函数。"), 1, 2);
  agrid->setColumnStretch(0, 1);
  agrid->setColumnStretch(1, 1);
  agrid->setColumnStretch(2, 1);
  abody->addWidget(agrid_host);

  auto* comp = new QLabel(
      "可比性：成交假设（滑点、手续费、最低手续费、成交量上限、成交价规则）不同，实验的 "
      "comparability_key 也会不同；实验对比页会把它们标注为「不可直接比较」，不会直接按收益排名。",
      acard);
  comp->setObjectName("pcNoteBlock");
  comp->setWordWrap(true);
  comp->setContentsMargins(14, 10, 14, 10);
  add_rule(abody, acard);
  abody->addWidget(comp);
  root->addWidget(acard);

  // 交易约束（A 股现实规则）：默认开启，写入每轮实验的成交假设与可比性键。
  QVBoxLayout* rbody = nullptr;
  auto* rcard = make_card_with_layout(page, "交易约束（A 股规则）",
                                      "默认开启；关闭后会写进成交假设，并与开启的实验不可直接比较",
                                      &rbody);
  add_rule(rbody, rcard);
  auto make_rule_switch = [this, rcard](ToggleSwitch*& sw, const QString& tip) {
    sw = new ToggleSwitch(rcard);
    sw->setToolTip(tip);
    switches_.push_back(sw);
    return sw;
  };
  lot_switch_ = make_rule_switch(lot_switch_, "买入数量必须为 100 股整数倍");
  rbody->addWidget(make_setting_row(
      rcard, "整手约束（100 股）",
      "买入数量必须是 100 股的整数倍，零股卖出不受限；避免回测买出真实市场无法下单的数量。",
      lot_switch_));
  add_rule(rbody, rcard);
  t1_switch_ = make_rule_switch(t1_switch_, "当日买入的股份当日不可卖出");
  rbody->addWidget(make_setting_row(
      rcard, "T+1 约束",
      "当日买入的股份当日不可卖出（按北京时间自然日判定）；高抛低吸类策略会因此少掉不真实的日内成交。",
      t1_switch_));
  add_rule(rbody, rcard);
  limit_switch_ = make_rule_switch(limit_switch_, "涨停不可买、跌停不可卖");
  rbody->addWidget(make_setting_row(
      rcard, "涨跌停约束",
      "按昨收与板块涨跌幅（主板 10%、创业板/科创板 20%、北交所 30%）计算，涨停不可买、跌停不可卖。",
      limit_switch_));
  root->addWidget(rcard);

  // 默认模型与参数
  QVBoxLayout* mbody = nullptr;
  auto* mcard = make_card_with_layout(page, "默认模型与参数", "参数表单由模型 Schema 校验", &mbody);
  add_rule(mbody, mcard);
  auto* mgrid_host = new QWidget(mcard);
  auto* mgrid = new QGridLayout(mgrid_host);
  mgrid->setContentsMargins(14, 13, 14, 13);
  mgrid->setHorizontalSpacing(16);
  mgrid->setVerticalSpacing(12);

  f_model_ = new QComboBox(mcard);
  for (const auto& name : qft::strategy::StrategyRegistry::instance().names()) {
    f_model_->addItem(QString::fromStdString(name), QString::fromStdString(name));
  }
  f_version_ = new QLabel("—", mcard);
  f_version_->setObjectName("pcReadOnly");
  f_timeframe_ = new QComboBox(mcard);
  f_timeframe_->addItem("1 分钟", "m1");
  f_timeframe_->addItem("5 分钟", "m5");
  f_timeframe_->addItem("15 分钟", "m15");
  f_timeframe_->addItem("60 分钟", "h1");
  f_timeframe_->addItem("日线", "d1");
  f_adjust_ = new QComboBox(mcard);
  f_adjust_->addItem("不复权");
  f_adjust_->addItem("前复权");
  f_adjust_->addItem("后复权");
  auto* manual = new QLineEdit("手动开始（默认未开始）", mcard);
  manual->setObjectName("pcInput");
  manual->setReadOnly(true);

  mgrid->addWidget(make_field(mcard, "默认模型", f_model_,
                              "新模型只要实现 Strategy 接口并登记，就会出现在此列表。"), 0, 0);
  mgrid->addWidget(make_field(mcard, "模型版本（只读）", f_version_, QString()), 0, 1, 1, 2);
  mgrid->addWidget(make_field(mcard, "默认图表周期", f_timeframe_, QString()), 1, 0);
  mgrid->addWidget(make_field(mcard, "默认复权方式", f_adjust_, QString()), 1, 1);
  mgrid->addWidget(make_field(mcard, "决策启动方式", manual, QString()), 1, 2);
  mgrid->setColumnStretch(0, 1);
  mgrid->setColumnStretch(1, 1);
  mgrid->setColumnStretch(2, 1);
  mbody->addWidget(mgrid_host);

  // 模型参数表单：由所选模型的 ParamSchema 动态生成，不写死任何模型字段。
  auto* params_title = new QLabel("模型参数（来自参数 Schema）", mcard);
  params_title->setObjectName("pcMuted");
  params_title->setContentsMargins(14, 0, 14, 6);
  mbody->addWidget(params_title);
  param_host_ = new QWidget(mcard);
  param_grid_ = new QGridLayout(param_host_);
  param_grid_->setContentsMargins(14, 0, 14, 12);
  param_grid_->setHorizontalSpacing(16);
  param_grid_->setVerticalSpacing(12);
  mbody->addWidget(param_host_);

  connect(f_model_, &QComboBox::currentTextChanged, this, [this](const QString& model) {
    f_version_->setText(strategy_version(model));
    if (f_model_->signalsBlocked()) return;
    rebuild_param_fields(model, schema_default_params(model));
  });

  auto* mfoot = new QWidget(mcard);
  auto* mfl = new QHBoxLayout(mfoot);
  mfl->setContentsMargins(14, 10, 14, 10);
  mfl->setSpacing(10);
  auto* mnote = new QLabel(
      "修改后在下次「应用设置并重开」或新实验中生效，不会追溯修改已归档记录；历史预热与实时 Bar "
      "仍按所设周期对齐。",
      mfoot);
  mnote->setObjectName("pcHint");
  mnote->setWordWrap(true);
  mfl->addWidget(mnote, 1);
  auto* save2 = new QPushButton("保存配置", mfoot);
  save2->setObjectName("pcBtnPrimary");
  primary_buttons_.push_back(save2);
  save2->setIcon(make_line_icon("save", QColor(0xff, 0xff, 0xff)));
  save2->setIconSize(QSize(14, 14));
  register_icon(save2, "save", "white");
  connect(save2, &QPushButton::clicked, this, &PersonalCenterPage::save_trading_defaults);
  mfl->addWidget(save2);
  add_rule(mbody, mcard);
  mbody->addWidget(mfoot);
  root->addWidget(mcard);
  root->addStretch(1);
  return page;
}

// ---- 页面：数据与存储 ---------------------------------------------------

QWidget* PersonalCenterPage::build_storage() {
  auto* page = new QWidget(this);
  auto* root = new QVBoxLayout(page);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(14);

  auto* head = new QHBoxLayout();
  auto* ht = new QVBoxLayout();
  ht->setContentsMargins(0, 0, 0, 0);
  ht->setSpacing(2);
  auto* h1 = new QLabel("数据与存储", page);
  h1->setObjectName("pcH1");
  ht->addWidget(h1);
  auto* hs = new QLabel("本机档案、行情数据湖与日志的位置、占用和备份。所有数据只保存在这台电脑上。",
                        page);
  hs->setObjectName("pcMuted");
  ht->addWidget(hs);
  head->addLayout(ht, 1);
  auto* open = new QPushButton("打开数据目录", page);
  open->setObjectName("pcBtn");
  open->setIcon(make_line_icon("folder", QColor(0x8b, 0x94, 0xa6)));
  open->setIconSize(QSize(14, 14));
  register_icon(open, "folder", "muted");
  connect(open, &QPushButton::clicked, this, &PersonalCenterPage::action_open_data);
  head->addWidget(open, 0, Qt::AlignBottom);
  root->addLayout(head);

  // 存储位置与占用
  QVBoxLayout* body = nullptr;
  auto* card = make_card_with_layout(page, "存储位置与占用", "本机数据自动统计", &body);
  add_rule(body, card);
  auto* usage_host = new QWidget(card);
  auto* uvl = new QVBoxLayout(usage_host);
  uvl->setContentsMargins(14, 12, 14, 10);
  uvl->setSpacing(8);
  usage_bar_ = new UsageBar(usage_host);
  usage_bar_->setObjectName("pcUsageBar");
  uvl->addWidget(usage_bar_);
  auto* legend = new QHBoxLayout();
  legend->setContentsMargins(0, 0, 0, 0);
  legend->setSpacing(14);
  st_exp_ = new QLabel("实验档案 —", usage_host);
  st_exp_->setObjectName("pcMuted");
  st_lake_ = new QLabel("行情数据湖 —", usage_host);
  st_lake_->setObjectName("pcMuted");
  st_log_ = new QLabel("运行日志 —", usage_host);
  st_log_->setObjectName("pcMuted");
  legend->addWidget(st_exp_);
  legend->addWidget(st_lake_);
  legend->addWidget(st_log_);
  legend->addStretch(1);
  st_total_ = new QLabel("—", usage_host);
  st_total_->setObjectName("pcMuted");
  legend->addWidget(st_total_);
  uvl->addLayout(legend);
  body->addWidget(usage_host);

  st_data_path_ = add_kv_row(body, card, "数据根目录", "—");
  st_exp_path_ = add_kv_row(body, card, "实验档案", "—");
  st_lake_path_ = add_kv_row(body, card, "行情数据湖", "—");
  st_log_path_ = add_kv_row(body, card, "运行日志", "—");
  root->addWidget(card);

  // 备份与导出
  QVBoxLayout* bbody = nullptr;
  QHBoxLayout* bhead = nullptr;
  auto* bcard = make_card_with_layout(page, "备份与导出", QString(), &bbody, &bhead);
  st_backup_ = new QLabel("上次手动备份：尚未备份", bcard);
  st_backup_->setObjectName("pcHint");
  bhead->addWidget(st_backup_);
  add_rule(bbody, bcard);
  auto* actions_host = new QWidget(bcard);
  auto* ahl = new QHBoxLayout(actions_host);
  ahl->setContentsMargins(14, 12, 14, 12);
  ahl->setSpacing(8);
  auto make_btn = [&](const QString& text, const QString& icon, auto slot) {
    auto* b = new QPushButton(text, actions_host);
    b->setObjectName("pcBtn");
    b->setIcon(make_line_icon(icon, QColor(0x8b, 0x94, 0xa6)));
    b->setIconSize(QSize(14, 14));
    register_icon(b, icon, "muted");
    connect(b, &QPushButton::clicked, this, slot);
    ahl->addWidget(b);
    return b;
  };
  make_btn("导出全部实验档案", "download", &PersonalCenterPage::action_export_all);
  make_btn("备份数据目录", "save", &PersonalCenterPage::action_backup);
  make_btn("从备份恢复…", "upload", &PersonalCenterPage::action_restore);
  ahl->addStretch(1);
  bbody->addWidget(actions_host);
  auto* bfoot = new QLabel(
      "备份仅包含本机档案与配置，不涉及任何真实账户信息。恢复时会校验档案关键字段与指纹，校验不通过"
      "会明确拒绝而不是静默合并。",
      bcard);
  bfoot->setObjectName("pcHint");
  bfoot->setWordWrap(true);
  bfoot->setContentsMargins(14, 9, 14, 9);
  add_rule(bbody, bcard);
  bbody->addWidget(bfoot);
  root->addWidget(bcard);

  // 维护
  QVBoxLayout* mbody = nullptr;
  auto* mcard = make_card_with_layout(page, "维护", QString(), &mbody);
  add_rule(mbody, mcard);
  auto* prune = new QPushButton("清理", mcard);
  prune->setObjectName("pcBtn");
  connect(prune, &QPushButton::clicked, this, &PersonalCenterPage::action_prune_lake);
  mbody->addWidget(make_setting_row(
      mcard, "清理崩溃残留临时分片",
      "清理 data\\lake 下未完成写入的 *.tmp* 文件；不影响已封口分片与实验档案，可重复执行。", prune));
  auto* verify = new QPushButton("校验", mcard);
  verify->setObjectName("pcBtn");
  connect(verify, &QPushButton::clicked, this, &PersonalCenterPage::action_verify);
  mbody->addWidget(make_setting_row(
      mcard, "核对实验档案指纹",
      "核对每轮实验的 experiment_id、run_fingerprint 与 data_fingerprint 及关键文件，异常时列出具体"
      "实验，不修改任何文件。",
      verify));
  root->addWidget(mcard);

  // 危险操作
  QVBoxLayout* dbody = nullptr;
  auto* dcard = make_card_with_layout(page, "危险操作", "不可撤销，需输入确认", &dbody);
  dcard->setProperty("danger", "true");
  add_rule(dbody, dcard);
  auto* del = new QPushButton("删除全部档案", dcard);
  del->setObjectName("pcBtnDanger");
  del->setIcon(make_line_icon("trash", QColor(0xef, 0x44, 0x44)));
  del->setIconSize(QSize(14, 14));
  register_icon(del, "trash", "danger");
  connect(del, &QPushButton::clicked, this, &PersonalCenterPage::action_delete_all);
  dbody->addWidget(make_setting_row(
      dcard, "删除全部实验档案与训练样本",
      "将删除 data\\experiments 下全部实验档案、决策记录与抛出样本。自选、偏好与行情数据湖不受"
      "影响。此操作不可恢复。",
      del));
  root->addWidget(dcard);
  root->addStretch(1);
  return page;
}

// ---- 页面：关于与声明 ---------------------------------------------------

QWidget* PersonalCenterPage::build_about() {
  auto* page = new QWidget(this);
  auto* root = new QVBoxLayout(page);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(14);

  auto* ht = new QVBoxLayout();
  ht->setContentsMargins(0, 0, 0, 0);
  ht->setSpacing(2);
  auto* h1 = new QLabel("关于与声明", page);
  h1->setObjectName("pcH1");
  ht->addWidget(h1);
  auto* hs = new QLabel("产品版本、技术构成与风险声明。", page);
  hs->setObjectName("pcMuted");
  ht->addWidget(hs);
  root->addLayout(ht);

  QVBoxLayout* body = nullptr;
  auto* card = make_card_with_layout(page, "QFT 沙盒", "虚拟资金决策沙盒", &body);
  add_rule(body, card);
  auto* hero = new QWidget(card);
  auto* hhl = new QHBoxLayout(hero);
  hhl->setContentsMargins(14, 14, 14, 14);
  hhl->setSpacing(14);
  auto* logo = new QLabel("Q", hero);
  logo->setObjectName("pcLogo");
  about_logo_ = logo;
  logo->setAlignment(Qt::AlignCenter);
  logo->setFixedSize(48, 48);
  hhl->addWidget(logo);
  auto* hv = new QVBoxLayout();
  hv->setContentsMargins(0, 0, 0, 0);
  hv->setSpacing(3);
  auto* hname = new QLabel("QFT 沙盒  虚拟资金决策沙盒", hero);
  hname->setObjectName("pcAboutName");
  hv->addWidget(hname);
  auto* hsub = new QLabel("真实实时行情 · 虚拟资金记账 · 不进市场 · 训练样本沉淀", hero);
  hsub->setObjectName("pcMuted");
  hv->addWidget(hsub);
  auto* chips = new QHBoxLayout();
  chips->setSpacing(5);
  for (const QString& c : {QStringLiteral("v1.0.0"), QStringLiteral("本地单机运行"),
                           QStringLiteral("无账号体系")}) {
    auto* chip = new QLabel(c, hero);
    chip->setObjectName(c == "v1.0.0" ? "pcMiniChip" : "pcMiniChipOk");
    chips->addWidget(chip);
  }
  chips->addStretch(1);
  hv->addLayout(chips);
  hhl->addLayout(hv, 1);
  body->addWidget(hero);

  add_kv_row(body, card, "版本", "QFT 沙盒 1.0.0");
  add_kv_row(body, card, "构建",
             QString("C++23 · Qt %1 Widgets · MSVC 2022 · CMake").arg(QString::fromLatin1(qVersion())));
  add_kv_row(body, card, "数据与存储", "DuckDB · Parquet 数据湖 · 本地 JSON / CSV 档案");
  about_model_ = add_kv_row(body, card, "当前模型版本", "—");
  add_kv_row(body, card, "行情来源", "腾讯公开实时行情快照与历史 K 线（只读）");
  add_kv_row(body, card, "研究层", "Python 标准库参考实现 · 留出段守卫 · 多重检验校正");
  root->addWidget(card);

  QVBoxLayout* nbody = nullptr;
  auto* ncard = make_card_with_layout(page, "风险与合规声明", QString(), &nbody);
  add_rule(nbody, ncard);
  const QPair<QString, QString> notices[] = {
      {"纯虚拟沙盒：", "本软件不接入任何券商柜台，不提供真实报单、撤单或资金划转功能，所有持仓、成交"
                      "与盈亏均为虚拟模拟结果。"},
      {"不构成投资建议：", "内置模型仅为技术演示与研究基线，历史回测或样本外评估不预示未来表现，"
                         "据此做出的任何真实投资决策与本软件无关。"},
      {"行情延迟与误差：", "行情来自第三方公开接口，可能存在延迟、缺失或错误；质量门只做标记与披露，"
                         "不保证数据完整性，也不会补价或合成数据。"},
      {"数据仅在本机：", "应用不登录账号、不上传档案到云端；删除本地数据目录前请自行备份。"},
      {"数据源条款：", "使用公开行情数据时请遵守数据提供方的使用条款与相关法律法规，不得将数据用于"
                     "商业转售。"}};
  for (const auto& item : notices) {
    auto* row = new QWidget(ncard);
    auto* hl = new QHBoxLayout(row);
    hl->setContentsMargins(14, 9, 14, 9);
    hl->setSpacing(8);
    auto* dot = new QLabel("•", row);
    dot->setObjectName("pcAccent");
    hl->addWidget(dot, 0, Qt::AlignTop);
    auto* text = new QLabel(QString("<b>%1</b>%2").arg(item.first.toHtmlEscaped(),
                                                         item.second.toHtmlEscaped()),
                            row);
    text->setObjectName("pcDesc");
    text->setWordWrap(true);
    hl->addWidget(text, 1);
    add_rule(nbody, ncard);
    nbody->addWidget(row);
  }
  root->addWidget(ncard);

  QVBoxLayout* vbody = nullptr;
  auto* vcard = make_card_with_layout(page, "版本记录", QString(), &vbody);
  add_rule(vbody, vcard);
  auto* vrow = new QLabel(
      "v1.0.0   首个完整版本：实时行情与历史预热、虚拟账本与决策沙盒、实验档案与数据湖、研究层样本外"
      "检验、个人中心。",
      vcard);
  vrow->setObjectName("pcMuted");
  vrow->setWordWrap(true);
  vrow->setContentsMargins(14, 12, 14, 12);
  vbody->addWidget(vrow);
  root->addWidget(vcard);
  root->addStretch(1);
  return page;
}

// ---- 总装 ---------------------------------------------------------------

void PersonalCenterPage::build_ui() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  root->addWidget(build_top_bar());

  auto* body = new QWidget(this);
  body->setObjectName("pcBody");
  auto* bl = new QHBoxLayout(body);
  bl->setContentsMargins(0, 0, 0, 0);
  bl->setSpacing(0);
  bl->addWidget(build_rail());

  auto* scroll = new QScrollArea(body);
  scroll->setObjectName("pcScroll");
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->viewport()->setStyleSheet("background: transparent;");

  auto* content = new QWidget(scroll);
  content->setObjectName("pcContent");
  auto* cl = new QVBoxLayout(content);
  cl->setContentsMargins(24, 20, 28, 34);
  cl->setSpacing(0);

  stack_ = new QStackedWidget(content);
  stack_->setObjectName("pcStack");
  stack_->addWidget(build_overview());
  stack_->addWidget(build_preferences());
  stack_->addWidget(build_trading());
  stack_->addWidget(build_storage());
  stack_->addWidget(build_about());
  cl->addWidget(stack_);

  scroll->setWidget(content);
  bl->addWidget(scroll, 1);
  root->addWidget(body, 1);

  if (!nav_buttons_.isEmpty()) nav_buttons_.first()->setChecked(true);
  stack_->setCurrentIndex(0);

  // 页内轻提示层
  pc_toast_ = new QLabel(this);
  pc_toast_->setObjectName("pcToast");
  pc_toast_->setAlignment(Qt::AlignCenter);
  pc_toast_->hide();

  auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
  esc->setContext(Qt::WidgetWithChildrenShortcut);
  connect(esc, &QShortcut::activated, this, &PersonalCenterPage::backRequested);
}

void PersonalCenterPage::register_icon(QPushButton* button, const QString& name,
                                       const QString& colorKey) {
  if (button == nullptr) return;
  icon_bindings_.push_back({button, name, colorKey});
}

void PersonalCenterPage::refresh_icons() {
  const auto color_for = [&](const QString& key) {
    if (key == "white") return QColor(0xff, 0xff, 0xff);
    if (key == "danger") return QColor(0xef, 0x44, 0x44);
    if (key == "accent") return dark_ ? QColor(0x4f, 0x8c, 0xff) : QColor(0x2b, 0x5f, 0xbf);
    if (key == "text") return dark_ ? QColor(0xd7, 0xdc, 0xe5) : QColor(0x1f, 0x24, 0x30);
    return dark_ ? QColor(0x8b, 0x94, 0xa6) : QColor(0x65, 0x70, 0x85);
  };
  for (const auto& b : icon_bindings_) {
    if (b.button == nullptr) continue;
    b.button->setIcon(make_line_icon(b.name, color_for(b.colorKey)));
  }
}

// ---- 主题与样式 ---------------------------------------------------------

void PersonalCenterPage::apply_theme(bool dark, const QColor& up, const QColor& down) {
  dark_ = dark;
  up_color_ = up;
  down_color_ = down;

  const QString bg = dark ? "#12151b" : "#f4f6fa";
  const QString surface = dark ? "#161a22" : "#ffffff";
  const QString surface2 = dark ? "#1b2029" : "#f7f9fc";
  const QString surface3 = dark ? "#1c212b" : "#e9edf4";
  const QString border = dark ? "#222731" : "#d8dee9";
  const QString border_strong = dark ? "#2c3442" : "#cbd3e0";
  const QString border_soft = dark ? "#1d222c" : "#e6ebf2";
  const QString text = dark ? "#d7dce5" : "#1f2430";
  const QString title = dark ? "#e8edf5" : "#12151b";
  const QString muted = dark ? "#8b94a6" : "#657085";
  const QString faint = dark ? "#5c6678" : "#98a2b3";
  const QString accent = dark ? "#4f8cff" : "#2b5fbf";
  const QString accent_soft = dark ? "#26324a" : "#dbe6fb";
  const QString primary = dark ? "#2b4a7a" : "#2b5fbf";
  const QString primary_border = dark ? "#3b62a0" : "#2b5fbf";
  const QString primary_hover = dark ? "#345a94" : "#2452a6";
  const QString input = dark ? "#12151b" : "#ffffff";
  const QString hover = dark ? "#2b3442" : "#e2e8f1";
  const QString tag_bg = dark ? "#3a2420" : "#fff0e8";
  const QString tag_fg = dark ? "#ff9f7a" : "#b5471f";
  const QString tag_border = dark ? "#7a3a2a" : "#f0c0a8";
  const QString danger = dark ? "#ef4444" : "#d93636";
  const QString live = dark ? "#8fb6ff" : "#1f5fbf";

  QString qss = R"QSS(
#profilePage { background:@bg@; color:@text@; font-family:"Microsoft YaHei UI","Segoe UI"; font-size:12px; }
#profilePage QLabel { color:@text@; background:transparent; }
#profilePage QWidget#pcBody { background:@bg@; }
#profilePage QWidget#pcTopBar { background:@surface@; border-bottom:1px solid @border@; }
#profilePage QLabel#pcAppTitle { font-size:15px; font-weight:600; color:@title@; }
#profilePage QLabel#pcBadge { font-size:10px; color:@warn@; border:1px solid @border_strong@; border-radius:9px; padding:2px 9px; background:@surface2@; }
#profilePage QLabel#pcMuted { color:@muted@; font-size:11px; }
#profilePage QLabel#pcHint { color:@faint@; font-size:11px; }
#profilePage QLabel#pcFaint { color:@faint@; font-size:10px; }
#profilePage QLabel#pcTag { font-size:11px; padding:2px 8px; border-radius:4px; background:@tag_bg@; color:@tag_fg@; border:1px solid @tag_border@; }
#profilePage QLabel#pcLive { color:@live@; font-size:11px; }
#profilePage QLabel#pcAvatarMini { border-radius:14px; background:@accent_soft@; border:1px solid @accent@; color:@accent@; font:600 12px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcAvatarLarge { border-radius:14px; background:@surface3@; border:1px solid @border_strong@; color:@accent@; font:700 22px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcLogo { border-radius:11px; background:@accent@; color:#ffffff; font-size:24px; font-weight:700; }
#profilePage QWidget#pcRail { background:@surface@; border-right:1px solid @border@; }
#profilePage QLabel#pcProfileName { font-size:15px; font-weight:600; color:@title@; }
#profilePage QLabel#pcNavGroup { color:@faint@; font-size:10px; }
#profilePage QLabel#pcMiniChip { color:@muted@; background:@surface2@; border:1px solid @border@; border-radius:3px; padding:1px 6px; font:10px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcMiniChipOk { color:@down@; background:@surface2@; border:1px solid @border_strong@; border-radius:3px; padding:1px 6px; font:10px "Cascadia Mono",Consolas; }
#profilePage QFrame#pcSafeCard { background:@surface2@; border:1px solid @border@; border-radius:6px; }
#profilePage QLabel#pcSafeTitle { color:@tag_fg@; font-size:11px; font-weight:600; }
#profilePage QLabel#pcSafeDesc { color:@muted@; font-size:11px; }
#profilePage QFrame#pcRule { background:@border_soft@; border:none; }
#profilePage QScrollArea#pcScroll { background:transparent; border:none; }
#profilePage QWidget#pcContent { background:transparent; }
#profilePage QStackedWidget#pcStack { background:transparent; }
#profilePage QFrame#pcCard { background:@surface@; border:1px solid @border@; border-radius:7px; }
#profilePage QFrame#pcCard[danger="true"] { border-color:@danger_border@; }
#profilePage QWidget#pcCardHead { background:transparent; }
#profilePage QLabel#pcCardTitle { color:@title@; font-size:12px; font-weight:600; }
#profilePage QLabel#pcH1 { color:@title@; font-size:19px; font-weight:600; }
#profilePage QLabel#pcStatValue { color:@title@; font:600 22px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcRowTitle { color:@title@; font-size:12px; }
#profilePage QLabel#pcDesc { color:@muted@; font-size:11px; }
#profilePage QLabel#pcVal { color:@title@; font:11px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcPlainVal { color:@text@; font-size:11px; }
#profilePage QLabel#pcPathValue { color:@title@; font:11px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcReadOnly { color:@text@; background:@surface2@; border:1px solid @border_strong@; border-radius:4px; padding:5px 9px; font:11px "Cascadia Mono",Consolas; }
#profilePage QLabel#pcNoteBlock { color:@muted@; font-size:11px; background:@surface2@; }
#profilePage QLabel#pcAccent { color:@accent@; font-weight:700; }
#profilePage QLabel#pcAboutName { color:@title@; font-size:16px; font-weight:600; }
#profilePage QLabel#pcChip { border:1px solid @border_strong@; border-radius:9px; padding:1px 8px; background:@surface2@; color:@muted@; font-size:10px; }
#profilePage QLabel#pcChip[tone="warn"] { color:@warn@; border-color:@warn@; background:@surface2@; }
#profilePage QLabel#pcChip[tone="ok"] { color:@down@; border-color:@down@; background:@surface2@; }
#profilePage QLabel#pcChip[tone="info"] { color:@accent@; border-color:@accent@; background:@surface2@; }
#profilePage QPushButton { background:@surface2@; border:1px solid @border_strong@; border-radius:4px; color:@text@; padding:4px 11px; min-height:22px; }
#profilePage QPushButton:hover { background:@hover@; }
#profilePage QPushButton:disabled { color:@faint@; }
#profilePage QPushButton#pcBtn { min-height:20px; }
#profilePage QPushButton#pcBtnPrimary { background:@primary@; border:1px solid @primary_border@; color:#ffffff; font-weight:600; }
#profilePage QPushButton#pcBtnPrimary:hover { background:@primary_hover@; }
#profilePage QPushButton#pcBtnDanger { background:transparent; border-color:@danger@; color:@danger@; }
#profilePage QPushButton#pcBtnDanger:hover { background:@surface2@; }
#profilePage QPushButton#pcLink { background:transparent; border:none; color:@accent@; padding:0 2px; }
#profilePage QPushButton#pcIconBtn { background:transparent; border:none; padding:0; }
#profilePage QPushButton#pcIconBtn:hover { background:@hover@; }
#profilePage QPushButton#pcNav { text-align:left; background:transparent; border:1px solid transparent; border-radius:5px; color:@muted@; padding:8px 10px; min-height:0; font-weight:400; }
#profilePage QPushButton#pcNav:hover { background:@surface2@; color:@title@; }
#profilePage QPushButton#pcNav:checked { background:@surface3@; color:@title@; font-weight:600; border-color:@border@; border-left:2px solid @accent@; }
#profilePage QFrame#pcSeg { background:@input@; border:1px solid @border_strong@; border-radius:5px; }
#profilePage QPushButton#pcSegBtn { background:transparent; border:1px solid transparent; border-radius:3px; color:@muted@; padding:3px 10px; min-height:16px; font-size:11px; }
#profilePage QPushButton#pcSegBtn:hover { color:@title@; background:transparent; }
#profilePage QPushButton#pcSegBtn:checked { background:@surface3@; color:@title@; font-weight:600; }
#profilePage QLineEdit, #profilePage QComboBox { background:@input@; border:1px solid @border_strong@; border-radius:4px; color:@text@; padding:4px 8px; min-height:22px; selection-background-color:@accent_soft@; }
#profilePage QLineEdit:focus, #profilePage QComboBox:focus { border-color:@accent@; }
#profilePage QComboBox QAbstractItemView { background:@surface@; color:@text@; border:1px solid @border_strong@; selection-background-color:@surface3@; }
#profilePage QLabel#pcToast { background:@surface3@; border:1px solid @border_strong@; border-radius:5px; color:@title@; padding:8px 14px; font-size:12px; }
#profilePage QScrollBar:vertical { background:transparent; width:10px; margin:0; }
#profilePage QScrollBar::handle:vertical { background:@border_strong@; border-radius:4px; min-height:28px; }
#profilePage QScrollBar::add-line:vertical, #profilePage QScrollBar::sub-line:vertical { height:0; }
)QSS";
  qss.replace("@bg@", bg)
      .replace("@surface@", surface)
      .replace("@surface2@", surface2)
      .replace("@surface3@", surface3)
      .replace("@border_strong@", border_strong)
      .replace("@border@", border)
      .replace("@border_soft@", border_soft)
      .replace("@text@", text)
      .replace("@title@", title)
      .replace("@muted@", muted)
      .replace("@faint@", faint)
      .replace("@accent@", accent)
      .replace("@accent_soft@", accent_soft)
      .replace("@primary@", primary)
      .replace("@primary_border@", primary_border)
      .replace("@primary_hover@", primary_hover)
      .replace("@input@", input)
      .replace("@hover@", hover)
      .replace("@tag_bg@", tag_bg)
      .replace("@tag_fg@", tag_fg)
      .replace("@tag_border@", tag_border)
      .replace("@danger@", danger)
      .replace("@danger_border@", dark ? "#7a3232" : "#e5b4b4")
      .replace("@live@", live)
      .replace("@warn@", dark ? "#f5a524" : "#c97a00")
      .replace("@down@", dark ? "#26c281" : "#149b63");
  setStyleSheet(qss);
  for (QPushButton* b : primary_buttons_) {
    if (!b) continue;
    b->setStyleSheet(
        QString("QPushButton{background-color:%1;border:1px solid %2;color:#ffffff;font-weight:600;"
                "border-radius:4px;padding:4px 11px;min-height:22px;}"
                "QPushButton:hover{background-color:%3;}")
            .arg(primary, primary_border, primary_hover));
  }
  if (about_logo_) {
    about_logo_->setStyleSheet(
        QString("QLabel{background-color:%1;color:#ffffff;border-radius:11px;font-size:24px;"
                "font-weight:700;}")
            .arg(accent));
  }
  const QColor switch_on = dark ? QColor(0x4f, 0x8c, 0xff) : QColor(0x2b, 0x5f, 0xbf);
  const QColor switch_off = dark ? QColor(0x2c, 0x34, 0x42) : QColor(0xcb, 0xd3, 0xe0);
  const QColor knob = QColor(0xff, 0xff, 0xff);
  for (ToggleSwitch* sw : switches_) {
    if (sw) sw->set_colors(switch_on, switch_off, knob);
  }
  refresh_icons();
  set_live_status(live_text_, live_ok_);
  if (usage_bar_) {
    usage_bar_->dark_ = dark_;
    refresh_storage();
  }
  apply_pnl_style();
  if (pc_toast_ && pc_toast_->isVisible()) pc_toast_->raise();
}

// ---- 刷新数据 -----------------------------------------------------------

void PersonalCenterPage::refresh_profile() {
  QSettings s;
  QString nickname = s.value("profile/nickname", "本地用户").toString().trimmed();
  if (nickname.isEmpty()) nickname = "本地用户";
  if (name_label_) name_label_->setText(nickname);
  QString id = s.value("profile/id", QString()).toString();
  if (id.isEmpty()) {
    const QString raw = QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-').toUpper();
    id = "QFT-LOCAL-" + raw.left(8);
    s.setValue("profile/id", id);
  }
  if (id_chip_) id_chip_->setText("ID " + id);
}

void PersonalCenterPage::edit_nickname() {
  QSettings s;
  const QString current = s.value("profile/nickname", "本地用户").toString();
  bool ok = false;
  const QString text = QInputDialog::getText(this, "编辑昵称", "昵称（仅保存在本机）：",
                                             QLineEdit::Normal, current, &ok)
                           .trimmed();
  if (!ok || text.isEmpty()) return;
  s.setValue("profile/nickname", text.left(16));
  refresh_profile();
  toast("昵称已更新（仅保存在本机）");
}

void PersonalCenterPage::reload_preferences() {
  QSettings s;
  thousands_ = s.value("ui/thousands", true).toBool();

  const QString mode =
      s.value("ui/themeMode", s.value("ui/dark", true).toBool() ? "dark" : "light").toString();
  if (theme_dark_btn_) theme_dark_btn_->setChecked(mode == "dark");
  if (theme_light_btn_) theme_light_btn_->setChecked(mode == "light");
  if (theme_system_btn_) theme_system_btn_->setChecked(mode == "system");
  if (!theme_dark_btn_->isChecked() && !theme_light_btn_->isChecked() &&
      !theme_system_btn_->isChecked()) {
    theme_dark_btn_->setChecked(true);
  }

  const QColor up(s.value("ui/up", "#e5484d").toString());
  const QColor down(s.value("ui/down", "#30a46c").toString());
  const bool red_up = up.red() > up.green() && up.red() >= down.red();
  if (up_cn_btn_) up_cn_btn_->setChecked(red_up);
  if (up_us_btn_) up_us_btn_->setChecked(!red_up);

  if (flash_switch_) {
    const QSignalBlocker b(flash_switch_);
    flash_switch_->setChecked(s.value("ui/flash", false).toBool());
  }
  if (thousands_switch_) {
    const QSignalBlocker b(thousands_switch_);
    thousands_switch_->setChecked(thousands_);
  }
  if (gap_switch_) {
    const QSignalBlocker b(gap_switch_);
    gap_switch_->setChecked(s.value("ui/gapMarker", true).toBool());
  }
  if (restore_switch_) {
    const QSignalBlocker b(restore_switch_);
    restore_switch_->setChecked(s.value("ui/restoreLayout", true).toBool());
  }
  if (start_combo_) {
    const QSignalBlocker b(start_combo_);
    const int idx = start_combo_->findData(s.value("ui/startPlace", "work_day").toString());
    start_combo_->setCurrentIndex(idx >= 0 ? idx : 0);
  }
}

void PersonalCenterPage::fill_trading_form(const SettingsRequest& req, const QString& adjust) {
  const QSignalBlocker b_model(f_model_);
  const QSignalBlocker b_price(f_pricing_);
  const QSignalBlocker b_tf(f_timeframe_);
  const QSignalBlocker b_adj(f_adjust_);

  const int midx = f_model_->findData(req.model);
  f_model_->setCurrentIndex(midx >= 0 ? midx : 0);
  if (f_version_) f_version_->setText(strategy_version(req.model));

  f_cash_->setText(req.cash);
  f_minfee_->setText(req.min_fee);
  f_slip_->setText(QString::number(req.slippage_bps));
  f_fee_->setText(QString::number(req.fee_bps));
  f_vol_->setText(QString::number(req.max_volume_ratio_bps));

  const int pidx = f_pricing_->findData(req.pricing);
  f_pricing_->setCurrentIndex(pidx >= 0 ? pidx : 0);
  const int tidx = f_timeframe_->findData(req.timeframe);
  f_timeframe_->setCurrentIndex(tidx >= 0 ? tidx : 0);
  const int aidx = f_adjust_->findText(adjust);
  f_adjust_->setCurrentIndex(aidx >= 0 ? aidx : 0);

  if (lot_switch_) lot_switch_->setChecked(req.enforce_lot_size);
  if (t1_switch_) t1_switch_->setChecked(req.t_plus_one);
  if (limit_switch_) limit_switch_->setChecked(req.price_limit);
  rebuild_param_fields(req.model, req.params);
}

void PersonalCenterPage::rebuild_param_fields(const QString& model,
                                              const QMap<QString, QString>& values) {
  if (param_grid_ == nullptr || param_host_ == nullptr) return;
  while (QLayoutItem* item = param_grid_->takeAt(0)) {
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  param_edits_.clear();
  auto strat = qft::strategy::StrategyRegistry::instance().create(model.toStdString());
  if (!strat) return;
  int idx = 0;
  for (const auto& spec : strat->schema().specs()) {
    const QString key = QString::fromStdString(spec.name);
    auto* cell = new QWidget(param_host_);
    auto* vl = new QVBoxLayout(cell);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(4);
    const QString desc = QString::fromStdString(spec.description);
    auto* label = new QLabel(desc.isEmpty() ? key : QString("%1 · %2").arg(key, desc), cell);
    label->setObjectName("pcMuted");
    auto* edit =
        new QLineEdit(values.value(key, QString::fromStdString(spec.default_value)), cell);
    edit->setObjectName("pcInput");
    edit->setToolTip(desc);
    vl->addWidget(label);
    vl->addWidget(edit);
    param_grid_->addWidget(cell, idx / 3, idx % 3);
    param_edits_.insert(key, edit);
    ++idx;
  }
  for (int c = 0; c < 3; ++c) param_grid_->setColumnStretch(c, 1);
}

void PersonalCenterPage::refresh_trading_form() {
  QSettings s;
  fill_trading_form(defaults_, s.value("chart/adjust", "不复权").toString());
}

void PersonalCenterPage::refresh_summary() {
  if (sum_cash_) {
    const auto parsed = qft::core::Decimal::parse(defaults_.cash.trimmed().toStdString());
    sum_cash_->setText(parsed.has_value()
                           ? money_text(parsed->raw(), thousands_)
                           : defaults_.cash);
  }
  if (sum_model_) {
    QStringList parts;
    const QString p = params_text(defaults_.params);
    parts << strategy_version(defaults_.model);
    if (!p.isEmpty()) parts << p;
    sum_model_->setText(parts.join(" · "));
  }
  if (sum_assumptions_) {
    const auto fee = qft::core::Decimal::parse(defaults_.min_fee.trimmed().toStdString());
    const QString min_fee = fee.has_value() ? money_text(fee->raw(), false) : defaults_.min_fee;
    sum_assumptions_->setText(QString("滑点 %1bp · 手续费 %2bp · 最低 %3 · 约束 %4")
                                  .arg(defaults_.slippage_bps)
                                  .arg(defaults_.fee_bps)
                                  .arg(min_fee)
                                  .arg(QString("整手%1/T+1%2/涨跌停%3")
                                           .arg(defaults_.enforce_lot_size ? "开" : "关",
                                                defaults_.t_plus_one ? "开" : "关",
                                                defaults_.price_limit ? "开" : "关")));
  }
  if (sum_pricing_) sum_pricing_->setText(pricing_label(defaults_.pricing));
  if (sum_timeframe_) {
    QSettings s;
    sum_timeframe_->setText(
        QString("%1 · %2").arg(timeframe_label(defaults_.timeframe),
                               s.value("chart/adjust", "不复权").toString()));
  }
  if (about_model_) {
    about_model_->setText(QString("%1 · %2")
                              .arg(defaults_.model, strategy_version(defaults_.model)));
  }
}

void PersonalCenterPage::apply_pnl_style() {
  if (!stat_pnl_) return;
  if (total_realized_raw_ == 0) {
    stat_pnl_->setStyleSheet(
        QString("color:%1;").arg(dark_ ? "#e8edf5" : "#12151b"));
  } else {
    const QColor color = total_realized_raw_ > 0 ? up_color_ : down_color_;
    stat_pnl_->setStyleSheet(QString("color:%1;").arg(color.name()));
  }
}

void PersonalCenterPage::refresh_archive() {
  Totals totals;
  QVector<ExpSummary> exps;
  const QDir root(experiments_abs());
  const QStringList dirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QString& dirName : dirs) {
    const QDir expDir(root.filePath(dirName));
    const QString expPath = expDir.filePath("experiment.json");
    const QJsonObject exp = read_json(expPath);
    if (exp.isEmpty()) continue;
    const QJsonObject metrics = read_json(expDir.filePath("metrics.json"));

    ExpSummary e;
    e.id = exp.value("experiment_id").toString(dirName);
    e.model = exp.value("model").toString();
    QStringList paramParts;
    const QJsonObject params = exp.value("params").toObject();
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
      paramParts << it.key() + "=" + it.value().toString();
    }
    e.params = paramParts.join(" ");
    e.decisions = metrics.value("decisions").toInt();
    e.fills = metrics.value("trades").toInt();
    e.samples = metrics.value("samples").toInt();
    const QFileInfo fi(expPath);
    e.modifiedMs = fi.lastModified().toMSecsSinceEpoch();
    e.modified = fi.lastModified().toString("MM-dd HH:mm");

    QJsonObject study = read_json(expDir.filePath("study.json"));
    if (study.isEmpty()) {
      const QDir studiesDir(QDir(data_root_).filePath("studies"));
      const QStringList files = studiesDir.entryList({"*.json"}, QDir::Files, QDir::Name);
      for (const QString& f : files) {
        const QJsonObject candidate = read_json(studiesDir.filePath(f));
        if (candidate.value("input").toObject().value("experiment_id").toString() == e.id) {
          study = candidate;
          break;
        }
      }
    }
    if (!study.isEmpty()) {
      e.verdict = study.value("holdout").toObject().value("verdict").toString("未评估");
    } else {
      e.verdict = QStringLiteral("未评估");
    }

    ++totals.rounds;
    totals.decisions += e.decisions;
    totals.fills += e.fills;
    totals.samples += e.samples;
    totals.rejections += metrics.value("rejections").toInt();
    const auto pnl = qft::core::Decimal::parse(metrics.value("realized_pnl").toString().toStdString());
    if (pnl.has_value()) {
      totals.realizedRaw = qft::core::saturated_add(totals.realizedRaw, pnl->raw());
    }
    exps.push_back(e);
  }
  total_realized_raw_ = totals.realizedRaw;

  std::stable_sort(exps.begin(), exps.end(),
                   [](const ExpSummary& a, const ExpSummary& b) {
                     return a.modifiedMs > b.modifiedMs;
                   });

  if (stat_rounds_) stat_rounds_->setText(QString::number(totals.rounds));
  if (stat_decisions_) stat_decisions_->setText(QString::number(totals.decisions));
  if (stat_decisions_sub_) {
    stat_decisions_sub_->setText(
        QString("成交 %1 笔 · 拒绝 %2 笔").arg(totals.fills).arg(totals.rejections));
  }
  if (stat_samples_) stat_samples_->setText(QString::number(totals.samples));
  if (stat_pnl_) {
    const QString sign = totals.realizedRaw > 0 ? QStringLiteral("+") : QString();
    stat_pnl_->setText(sign + money_text(totals.realizedRaw, thousands_));
  }
  apply_pnl_style();

  // 最近实验列表
  if (recent_layout_) {
    while (QLayoutItem* item = recent_layout_->takeAt(0)) {
      if (item->widget()) item->widget()->deleteLater();
      delete item;
    }
    const int limit = std::min(3, static_cast<int>(exps.size()));
    if (limit == 0) {
      auto* empty = new QLabel("暂无实验档案。开始并归档一轮实验后会显示在这里。", this);
      empty->setObjectName("pcMuted");
      empty->setContentsMargins(14, 12, 14, 12);
      recent_layout_->addWidget(empty);
    }
    for (int i = 0; i < limit; ++i) {
      const auto& e = exps[i];
      auto* row = new QWidget(this);
      auto* hl = new QHBoxLayout(row);
      hl->setContentsMargins(14, 9, 14, 9);
      hl->setSpacing(10);

      auto* left = new QVBoxLayout();
      left->setContentsMargins(0, 0, 0, 0);
      left->setSpacing(1);
      auto* id_label = new QLabel(e.id, row);
      id_label->setObjectName("pcVal");
      left->addWidget(id_label);
      auto* sub = new QLabel(QString("%1 · %2").arg(e.model, e.params), row);
      sub->setObjectName("pcHint");
      sub->setWordWrap(false);
      left->addWidget(sub);
      hl->addLayout(left, 1);

      QString tone;
      if (e.verdict.startsWith("未评估")) {
        tone = "info";
      } else if (e.verdict.contains("无有效") || e.verdict.contains("样本不足")) {
        tone = "warn";
      } else if (e.verdict.contains("有效")) {
        tone = "ok";
      }
      auto* chip = new QLabel(e.verdict, row);
      chip->setObjectName("pcChip");
      chip->setProperty("tone", tone);
      chip->style()->unpolish(chip);
      chip->style()->polish(chip);
      hl->addWidget(chip, 0, Qt::AlignVCenter);

      auto* time = new QLabel(e.modified, row);
      time->setObjectName("pcFaint");
      time->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      time->setMinimumWidth(72);
      hl->addWidget(time);

      auto* cnt = new QLabel(QString("%1 笔决策").arg(e.decisions), row);
      cnt->setObjectName("pcHint");
      cnt->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      cnt->setMinimumWidth(64);
      hl->addWidget(cnt);

      add_rule(recent_layout_, this);
      recent_layout_->addWidget(row);
    }
  }
  refresh_summary();
  refresh_storage();
}

void PersonalCenterPage::refresh_storage() {
  const auto exp = dir_stats(experiments_abs(), "experiment.json");
  const auto lake = dir_stats(lake_abs(), ".parquet");
  const auto logs = dir_stats(logs_abs());
  const qint64 exp_bytes = exp.first;
  const qint64 lake_bytes = lake.first;
  const qint64 log_bytes = logs.first;
  const qint64 total = exp_bytes + lake_bytes + log_bytes;
  const int exp_count = count_experiments(experiments_abs());

  if (st_total_) st_total_->setText(QString("合计 %1").arg(format_bytes(total)));
  if (st_exp_) {
    st_exp_->setText(QString("实验档案 %1 轮 · %2").arg(exp_count).arg(format_bytes(exp_bytes)));
  }
  if (st_lake_) {
    st_lake_->setText(QString("行情数据湖 %1 个分片 · %2")
                          .arg(lake.second)
                          .arg(format_bytes(lake_bytes)));
  }
  if (st_log_) st_log_->setText(QString("运行日志 %1 个文件 · %2").arg(logs.second).arg(format_bytes(log_bytes)));
  if (st_data_path_) st_data_path_->setText(QDir::toNativeSeparators(data_abs()));
  if (st_exp_path_) st_exp_path_->setText(QDir::toNativeSeparators(experiments_abs()));
  if (st_lake_path_) st_lake_path_->setText(QDir::toNativeSeparators(lake_abs()));
  if (st_log_path_) st_log_path_->setText(QDir::toNativeSeparators(logs_abs()));
  if (st_backup_) {
    const QString last = QSettings().value("storage/lastBackup", QString()).toString();
    st_backup_->setText(last.isEmpty() ? QStringLiteral("上次手动备份：尚未备份")
                                       : QString("上次手动备份：%1").arg(last));
  }
  if (ov_data_path_) ov_data_path_->setText(QDir::toNativeSeparators(data_abs()));
  if (ov_store_exp_) ov_store_exp_->setText(QString("experiments\\ · %1 轮").arg(exp_count));
  if (ov_store_lake_) {
    ov_store_lake_->setText(QString("lake\\ %1 个分片 · 日志 %2 个文件")
                                .arg(lake.second)
                                .arg(logs.second));
  }
  // 概览卡片里那些 sub 标签没有单独存指针，用 findChildren 太重；此处只更新上面可见值。
  Q_UNUSED(total);

  // 存储占用条：按字节比例自行绘制分段。
  if (usage_bar_) {
    usage_bar_->dark_ = dark_;
    const QColor c_exp = dark_ ? QColor(0x4f, 0x8c, 0xff) : QColor(0x2b, 0x5f, 0xbf);
    const QColor c_lake = dark_ ? QColor(0x7a, 0xa7, 0xff) : QColor(0x6f, 0x96, 0xf0);
    const QColor c_log = dark_ ? QColor(0xf5, 0xa5, 0x24) : QColor(0xc9, 0x7a, 0x00);
    usage_bar_->set_data({{exp_bytes, c_exp}, {lake_bytes, c_lake}, {log_bytes, c_log}});
  }
}

void PersonalCenterPage::refresh_all() {
  refresh_profile();
  reload_preferences();
  refresh_trading_form();
  refresh_archive();
}

// ---- 交易与模型保存 -----------------------------------------------------

void PersonalCenterPage::save_trading_defaults() {
  const QString model = f_model_->currentData().toString();
  auto strat = qft::strategy::StrategyRegistry::instance().create(model.toStdString());
  if (!strat) {
    toast("无法创建模型：" + model);
    return;
  }
  bool ok_cash = false, ok_min = false, ok_slip = false, ok_fee = false, ok_vol = false;
  const QString cash = f_cash_->text().trimmed();
  const QString min_fee = f_minfee_->text().trimmed();
  const auto cash_dec = qft::core::Decimal::parse(cash.toStdString());
  const auto min_dec = qft::core::Decimal::parse(min_fee.toStdString());
  ok_cash = cash_dec.has_value() && cash_dec->raw() > 0;
  ok_min = min_dec.has_value() && min_dec->raw() >= 0;
  const qint64 slip = f_slip_->text().trimmed().toLongLong(&ok_slip);
  const qint64 fee = f_fee_->text().trimmed().toLongLong(&ok_fee);
  const qint64 vol = f_vol_->text().trimmed().toLongLong(&ok_vol);
  if (!ok_cash) {
    toast("初始虚拟资金非法：需为大于 0 的定点数");
    return;
  }
  if (!ok_min) {
    toast("最低手续费非法：需为非负定点数");
    return;
  }
  if (!ok_slip || !ok_fee || !ok_vol || slip < 0 || fee < 0 || vol < 0 || vol > 10000) {
    toast("滑点 / 手续费 / 成交量上限非法：需为非负整数，成交量上限不超过 10000bp");
    return;
  }

  // 模型参数全部来自当前模型的 Schema 动态表单，未展示的参数沿用 Schema 默认值。
  QMap<QString, QString> params = schema_default_params(model);
  for (auto it = param_edits_.constBegin(); it != param_edits_.constEnd(); ++it) {
    if (it.value() != nullptr) params.insert(it.key(), it.value()->text().trimmed());
  }
  std::map<std::string, std::string> raw_params;
  for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
    raw_params[it.key().toStdString()] = it.value().trimmed().toStdString();
  }
  const auto validated = strat->schema().validate(raw_params);
  if (!validated.has_value()) {
    toast(QString::fromStdString("模型参数校验失败：" + validated.error().message));
    return;
  }
  if (params.contains("fast") && params.contains("slow")) {
    bool ok_f = false, ok_s = false;
    const qint64 f = params.value("fast").toLongLong(&ok_f);
    const qint64 s = params.value("slow").toLongLong(&ok_s);
    if (ok_f && ok_s && f >= s) {
      toast("模型参数非法：fast 必须小于 slow");
      return;
    }
  }

  SettingsRequest req;
  req.model = model;
  req.cash = cash;
  req.min_fee = min_fee;
  req.slippage_bps = slip;
  req.fee_bps = fee;
  req.max_volume_ratio_bps = vol;
  req.pricing = f_pricing_->currentData().toString();
  req.timeframe = f_timeframe_->currentData().toString();
  req.params = params;
  req.enforce_lot_size = lot_switch_ == nullptr || lot_switch_->isChecked();
  req.t_plus_one = t1_switch_ == nullptr || t1_switch_->isChecked();
  req.price_limit = limit_switch_ == nullptr || limit_switch_->isChecked();
  if (req.pricing.isEmpty() || req.timeframe.isEmpty()) {
    toast("成交价规则或周期非法");
    return;
  }

  QSettings s;
  s.setValue("chart/adjust", f_adjust_->currentText());
  defaults_ = req;
  refresh_summary();
  emit defaultsSaved(req);
  emit logMessage(QString("默认实验配置已保存：%1 %2").arg(req.model, params_text(req.params)));
  toast("已保存默认配置：仅对之后启动的实验生效");
}

void PersonalCenterPage::reset_trading_form() {
  SettingsRequest fresh;
  fresh.params = schema_default_params(fresh.model);
  QSettings s;
  fill_trading_form(fresh, s.value("chart/adjust", "不复权").toString());
  toast("已填入默认值，点击「保存配置」后生效");
}

// ---- 交互动作 -----------------------------------------------------------

QString PersonalCenterPage::data_abs() const { return QDir(data_root_).absolutePath(); }
QString PersonalCenterPage::experiments_abs() const { return QDir(data_abs()).filePath("experiments"); }
QString PersonalCenterPage::lake_abs() const { return QDir(data_abs()).filePath("lake"); }
QString PersonalCenterPage::logs_abs() const { return QDir(QDir::currentPath()).filePath("logs"); }

void PersonalCenterPage::set_defaults(const SettingsRequest& defaults) {
  defaults_ = defaults;
  refresh_trading_form();
  refresh_summary();
}

void PersonalCenterPage::show_tab(const QString& tab) {
  int idx = 0;
  if (tab == "preferences") idx = 1;
  else if (tab == "trading") idx = 2;
  else if (tab == "storage") idx = 3;
  else if (tab == "about") idx = 4;
  if (stack_) stack_->setCurrentIndex(idx);
  if (idx >= 0 && idx < nav_buttons_.size() && nav_buttons_[idx]) {
    nav_buttons_[idx]->setChecked(true);
  }
  if (idx == 0 || idx == 3) refresh_archive();
}

void PersonalCenterPage::set_live_status(const QString& text, bool ok) {
  live_text_ = text;
  live_ok_ = ok;
  if (!live_label_) return;
  live_label_->setText(text);
  live_label_->setStyleSheet(
      QString("color:%1;").arg(ok ? (dark_ ? "#8fb6ff" : "#1f5fbf") : "#f5a524"));
}

void PersonalCenterPage::toast(const QString& text) {
  if (!pc_toast_) return;
  pc_toast_->setText(text);
  pc_toast_->adjustSize();
  const int x = std::max(12, (width() - pc_toast_->width()) / 2);
  const int y = std::max(12, height() - pc_toast_->height() - 28);
  pc_toast_->move(x, y);
  pc_toast_->show();
  pc_toast_->raise();
  toast_timer_->start(2400);
}

void PersonalCenterPage::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (pc_toast_ && pc_toast_->isVisible()) {
    const int x = std::max(12, (width() - pc_toast_->width()) / 2);
    const int y = std::max(12, height() - pc_toast_->height() - 28);
    pc_toast_->move(x, y);
  }
}

void PersonalCenterPage::action_open_data() {
  const QString path = data_abs();
  QDir().mkpath(path);
  if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
    toast("无法打开数据目录：" + QDir::toNativeSeparators(path));
  }
}

void PersonalCenterPage::action_export_all() {
  if (count_experiments(experiments_abs()) == 0) {
    toast("没有可导出的实验档案");
    return;
  }
  const QString out = QFileDialog::getExistingDirectory(this, "选择导出目录");
  if (out.isEmpty()) return;
  qft::archive::ExperimentArchive archive(data_abs().toStdString());
  const auto res = archive.backup(out.toStdString());
  if (!res.has_value()) {
    QMessageBox::warning(this, "导出失败", QString::fromStdString(res.error().message));
    return;
  }
  const QString msg = QString("已导出全部实验档案到 %1（新增复制 %2 个文件）")
                          .arg(QDir::toNativeSeparators(QDir(out).filePath("experiments")))
                          .arg(*res);
  emit logMessage(msg);
  toast("导出完成：复制 " + QString::number(*res) + " 个文件");
  QMessageBox::information(this, "导出完成", msg);
}

void PersonalCenterPage::action_backup() {
  const QString parent = QFileDialog::getExistingDirectory(this, "选择备份保存位置");
  if (parent.isEmpty()) return;
  const QString stamp = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
  const QString dest = QDir(parent).filePath("qft-backup-" + stamp);
  const QString dest_abs = QDir(dest).absolutePath();
  if (dest_abs.compare(data_abs(), Qt::CaseSensitive) == 0 ||
      dest_abs.startsWith(data_abs() + QDir::separator(), Qt::CaseSensitive)) {
    QMessageBox::warning(this, "备份位置非法", "备份目录不能放在数据目录内部。");
    return;
  }
  int copied = 0;
  QString err;
  const std::filesystem::path dest_root(dest.toStdWString());
  const bool ok_data = copy_tree_files(std::filesystem::path(data_abs().toStdWString()),
                                       dest_root / "data", &copied, &err);
  if (!ok_data) {
    QMessageBox::warning(this, "备份失败", "复制 data 目录失败：" + err);
    return;
  }
  const QString cfg = QDir(QDir::currentPath()).filePath("config");
  if (QFileInfo::exists(cfg)) {
    if (!copy_tree_files(std::filesystem::path(cfg.toStdWString()), dest_root / "config", &copied,
                         &err)) {
      QMessageBox::warning(this, "备份失败", "复制 config 目录失败：" + err);
      return;
    }
  }
  QSettings s;
  s.setValue("storage/lastBackup", QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm"));
  refresh_storage();
  const QString msg = QString("已备份 data 与 config 到 %1（%2 个文件）")
                          .arg(QDir::toNativeSeparators(dest))
                          .arg(copied);
  emit logMessage(msg);
  toast("备份完成：" + QString::number(copied) + " 个文件");
  QMessageBox::information(this, "备份完成", msg);
}

void PersonalCenterPage::action_restore() {
  const QString dir = QFileDialog::getExistingDirectory(this, "选择备份目录（包含 experiments 或 data\\experiments）");
  if (dir.isEmpty()) return;
  const QDir d(dir);
  QString src_root;
  if (QFileInfo::exists(d.filePath("experiments"))) {
    src_root = d.filePath("experiments");
  } else if (QFileInfo::exists(d.filePath("data/experiments"))) {
    src_root = d.filePath("data/experiments");
  } else {
    QMessageBox::warning(this, "无法恢复",
                         "所选目录下未找到 experiments 或 data\\experiments 目录。");
    return;
  }
  const QDir er(src_root);
  QStringList ids = er.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  QStringList valid;
  QStringList invalid;
  for (const QString& id : ids) {
    const QString exp_path = er.filePath(id + "/experiment.json");
    const QJsonObject obj = read_json(exp_path);
    if (obj.isEmpty() || obj.value("experiment_id").toString() != id ||
        obj.value("run_fingerprint").toString().isEmpty() ||
        obj.value("data_fingerprint").toString().isEmpty()) {
      invalid << id;
    } else if (QFileInfo::exists(er.filePath(id + "/metrics.json"))) {
      valid << id;
    } else {
      invalid << id;
    }
  }
  if (valid.isEmpty()) {
    QMessageBox::warning(this, "无法恢复", "备份目录中没有校验通过的实验档案。");
    return;
  }
  if (!invalid.isEmpty()) {
    QMessageBox::warning(this, "校验失败",
                         "以下实验档案缺少关键字段或 metrics.json，已中止恢复（不合并）：\n" +
                             invalid.join(", "));
    return;
  }
  if (QMessageBox::question(this, "确认恢复备份",
                            QString("将把 %1 轮实验档案恢复到 data\\experiments；已存在的同 ID 档案会跳过，"
                                    "不会覆盖当前档案。是否继续？")
                                .arg(valid.size())) != QMessageBox::Yes) {
    return;
  }
  QDir().mkpath(experiments_abs());
  int restored = 0;
  int skipped = 0;
  QString err;
  for (const QString& id : valid) {
    const QString target = QDir(experiments_abs()).filePath(id);
    if (QFileInfo::exists(target)) {
      ++skipped;
      continue;
    }
    int copied = 0;
    if (!copy_tree_files(std::filesystem::path(QDir(src_root).filePath(id).toStdWString()),
                         std::filesystem::path(target.toStdWString()), &copied, &err)) {
      QMessageBox::warning(this, "恢复失败", "恢复 " + id + " 失败：" + err);
      refresh_all();
      emit experimentsChanged();
      return;
    }
    ++restored;
  }
  refresh_all();
  emit experimentsChanged();
  const QString msg = QString("已恢复 %1 轮实验档案（跳过已存在 %2 轮）").arg(restored).arg(skipped);
  emit logMessage(msg);
  toast(msg);
  QMessageBox::information(this, "恢复完成", msg);
}

void PersonalCenterPage::action_prune_lake() {
  qft::storage::ParquetLake lake(lake_abs().toStdString());
  const std::size_t removed = lake.prune_incomplete();
  refresh_archive();
  const QString msg = QString("清理完成：移除 %1 个残留临时分片").arg(removed);
  emit logMessage(msg);
  toast(msg);
}

void PersonalCenterPage::action_verify() {
  const QDir root(experiments_abs());
  const QStringList dirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  int checked = 0;
  QStringList problems;
  for (const QString& id : dirs) {
    const QDir exp_dir(root.filePath(id));
    if (!QFileInfo::exists(exp_dir.filePath("experiment.json"))) continue;
    ++checked;
    const QJsonObject exp = read_json(exp_dir.filePath("experiment.json"));
    const QJsonObject metrics = read_json(exp_dir.filePath("metrics.json"));
    if (exp.isEmpty()) {
      problems << id + "（experiment.json 无法解析）";
      continue;
    }
    if (exp.value("experiment_id").toString() != id) {
      problems << id + "（experiment_id 与目录名不一致）";
      continue;
    }
    const QString run_fp = exp.value("run_fingerprint").toString();
    const QString data_fp = exp.value("data_fingerprint").toString();
    if (run_fp.isEmpty() || data_fp.isEmpty()) {
      problems << id + "（缺少 run_fingerprint / data_fingerprint）";
      continue;
    }
    if (metrics.isEmpty()) {
      problems << id + "（缺少 metrics.json）";
      continue;
    }
    if (metrics.value("run_fingerprint").toString() != run_fp ||
        metrics.value("data_fingerprint").toString() != data_fp) {
      problems << id + "（experiment.json 与 metrics.json 指纹不一致）";
      continue;
    }
    for (const QString& name : {QStringLiteral("decisions.jsonl"), QStringLiteral("fills.jsonl"),
                                QStringLiteral("samples.jsonl"), QStringLiteral("trades.csv")}) {
      if (!QFileInfo::exists(exp_dir.filePath(name))) {
        problems << id + QString("（缺少 %1）").arg(name);
        break;
      }
    }
  }
  if (checked == 0) {
    toast("没有可校验的实验档案");
    return;
  }
  if (problems.isEmpty()) {
    const QString msg = QString("校验通过：%1 轮实验的指纹字段与关键文件一致").arg(checked);
    emit logMessage(msg);
    toast(msg);
    QMessageBox::information(this, "校验通过", msg);
  } else {
    const QString shown = problems.mid(0, 12).join("\n") +
                          (problems.size() > 12 ? QString("\n…另有 %1 项").arg(problems.size() - 12)
                                                : QString());
    emit logMessage(QString("档案校验发现 %1 个问题").arg(problems.size()));
    QMessageBox::warning(this, "校验发现问题",
                         QString("共检查 %1 轮，发现 %2 个问题：\n%3")
                             .arg(checked)
                             .arg(problems.size())
                             .arg(shown));
  }
}

void PersonalCenterPage::action_delete_all() {
  QDialog dlg(this);
  dlg.setWindowTitle("删除全部实验档案");
  dlg.setMinimumWidth(430);
  auto* lay = new QVBoxLayout(&dlg);
  lay->setContentsMargins(16, 16, 16, 12);
  lay->setSpacing(10);
  auto* title = new QLabel("⚠ 此操作不可撤销", &dlg);
  title->setStyleSheet("color:#ef4444;font-weight:600;");
  lay->addWidget(title);
  auto* desc = new QLabel(
      QString("将永久删除 data\\experiments 下的全部 %1 轮实验档案、决策记录与抛出样本，无法恢复。\n"
              "自选、偏好设置与行情数据湖不受影响。请输入 DELETE 确认：")
          .arg(count_experiments(experiments_abs())),
      &dlg);
  desc->setWordWrap(true);
  lay->addWidget(desc);
  auto* edit = new QLineEdit(&dlg);
  edit->setPlaceholderText("输入 DELETE");
  lay->addWidget(edit);
  auto* buttons = new QHBoxLayout();
  buttons->addStretch(1);
  auto* cancel = new QPushButton("取消", &dlg);
  auto* confirm = new QPushButton("确认删除", &dlg);
  confirm->setEnabled(false);
  buttons->addWidget(cancel);
  buttons->addWidget(confirm);
  lay->addLayout(buttons);
  connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
  connect(edit, &QLineEdit::textChanged, &dlg, [confirm](const QString& text) {
    confirm->setEnabled(text.trimmed() == "DELETE");
  });
  connect(confirm, &QPushButton::clicked, &dlg, &QDialog::accept);
  if (dlg.exec() != QDialog::Accepted) return;

  const QString target = experiments_abs();
  const QString data_path = data_abs();
  if (target.isEmpty() || QDir(target).dirName() != "experiments" ||
      !target.startsWith(data_path)) {
    QMessageBox::warning(this, "删除中止", "目标路径不是预期的 data\\experiments 目录。");
    return;
  }
  std::error_code ec;
  std::filesystem::remove_all(std::filesystem::path(target.toStdWString()), ec);
  if (ec) {
    QMessageBox::warning(this, "删除失败", QString::fromStdString(ec.message()));
    return;
  }
  QDir().mkpath(target);
  refresh_all();
  emit experimentsChanged();
  emit logMessage("已删除全部实验档案与训练样本");
  toast("已删除全部实验档案");
}
