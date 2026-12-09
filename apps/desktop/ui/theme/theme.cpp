#include "theme.hpp"

#include <QApplication>
#include <QFont>
#include <QPalette>
#include <QStyleFactory>

ThemeTokens darkTheme() {
    ThemeTokens t;
    t.bg = QColor("#0B0E13");
    t.canvas = QColor("#0E1117");
    t.chrome = QColor("#0F141B");
    t.panel = QColor("#0E131B");
    t.raised = QColor("#171E27");
    t.hover = QColor("#1A2430");
    t.border = QColor("#1B222C");
    t.border2 = QColor("#232C38");
    t.grid = QColor("#1A2029");
    t.text = QColor("#E6EDF3");
    t.text2 = QColor("#A7B4C2");
    t.muted = QColor("#7D8B9A");
    t.accent = QColor("#4C8DFF");
    t.onAccent = QColor("#FFFFFF");
    t.up = QColor("#E5484D");
    t.down = QColor("#2E9E5B");
    t.upHover = QColor("#F05A5F");
    t.downHover = QColor("#35AE68");
    t.handle = QColor("#2E3A4A");
    t.warn = QColor("#D29922");
    t.danger = QColor("#F85149");
    t.ma5 = QColor("#F3C45E");
    t.ma10 = QColor("#7EB0F6");
    t.ma20 = QColor("#CB8AE2");
    return t;
}

QString styleSheet(const ThemeTokens& t) {
    static const char* kTemplate = R"QSS(
QWidget {
    color: @text@;
    font-family: "Segoe UI", "Microsoft YaHei", sans-serif;
    font-size: 12px;
}
QMainWindow, QWidget#root { background: @bg@; }
QWidget#topBar { background: @chrome@; border-bottom: 1px solid @border@; }
QWidget#panel { background: @panel@; }
QWidget#chrome { background: @chrome@; }
QWidget#watchPanel { background: @panel@; border-right: 1px solid @border@; }
QWidget#ticketPanel { background: @panel@; border-left: 1px solid @border@; }
QWidget#dock { background: @panel@; border-top: 1px solid @border@; }
QWidget#statusBar { background: @chrome@; border-top: 1px solid @border@; }
QDockWidget { background: @panel@; }
QDockWidget::title { background: @chrome@; color: @text2@; padding: 4px 8px; border-bottom: 1px solid @border@; }
QLabel { background: transparent; }
QLabel[role="muted"] { color: @muted@; }
QLabel[role="text2"] { color: @text2@; }
QLabel[role="hint"] { color: @muted@; font-size: 9px; }
QLabel[role="section"] { color: @muted@; font-size: 11px; }
QLabel[role="key"] { color: @muted@; font-size: 9px; }
QLabel[role="big"] { color: @text@; font-family: "Cascadia Mono", Consolas, monospace; font-size: 12px; }
QLabel[role="mono"] { color: @text2@; font-family: "Cascadia Mono", Consolas, monospace; font-size: 11px; }
QLabel[role="mono-strong"] { color: @text@; font-family: "Cascadia Mono", Consolas, monospace; font-size: 12px; }
QLabel[role="up"] { color: @up@; font-family: "Cascadia Mono", Consolas, monospace; font-size: 11px; }
QLabel[role="down"] { color: @down@; font-family: "Cascadia Mono", Consolas, monospace; font-size: 11px; }
QLabel#pill { background: @raised@; border: 1px solid @border2@; border-radius: 11px; padding: 0 10px; color: @text2@; font-size: 11px; }
QLabel#feedStatus { color: @muted@; font-size: 11px; }
QLabel#feedStatus[state="warn"] { color: @warn@; }
QLabel#feedStatus[state="bad"] { color: @danger@; }
QLabel#tag { color: @text2@; background: @raised@; border: 1px solid @border2@; border-radius: 3px; padding: 0 5px; font-size: 9px; }
QLabel#logo { background: @accent@; color: @onAccent@; border-radius: 4px; font-weight: 700; }

QLineEdit {
    background: @raised@;
    border: 1px solid @border2@;
    border-radius: 4px;
    padding: 0 8px;
    color: @text@;
    selection-background-color: @accent@;
    selection-color: @onAccent@;
}
QLineEdit:focus { border: 1px solid @accent@; }
QLineEdit#search { background: @raised@; color: @text2@; }

QPushButton {
    background: @raised@;
    border: 1px solid @border2@;
    border-radius: 4px;
    padding: 0 12px;
    color: @text2@;
}
QPushButton:hover { background: @hover@; color: @text@; }
QPushButton:pressed { background: @border@; }
QPushButton:disabled { color: @border2@; }
QPushButton[seg="true"][active="true"] { background: @hover@; color: @text@; border: 1px solid @border2@; }
QPushButton[seg="true"][active="false"] { background: transparent; color: @muted@; border: 1px solid transparent; }
QPushButton[seg="true"][active="false"]:hover { color: @text2@; }
QPushButton#buy[active="true"] { background: @up@; color: @onAccent@; border: none; font-weight: 600; }
QPushButton#buy[active="false"] { background: @raised@; color: @text2@; border: 1px solid @border2@; }
QPushButton#sell[active="true"] { background: @down@; color: @onAccent@; border: none; font-weight: 600; }
QPushButton#sell[active="false"] { background: @raised@; color: @text2@; border: 1px solid @border2@; }
QPushButton#primary { border: none; border-radius: 4px; color: @onAccent@; font-size: 13px; font-weight: 600; }
QPushButton#primary[dir="buy"] { background: @up@; }
QPushButton#primary[dir="sell"] { background: @down@; }
QPushButton#primary:hover { background: @upHover@; }
QPushButton#primary[dir="sell"]:hover { background: @downHover@; }
QPushButton#ghostDanger { background: transparent; border: 1px solid @danger@; color: @danger@; }
QPushButton#ghostDanger:hover { background: @hover@; }
QPushButton#buy:disabled, QPushButton#sell:disabled {
    background: @raised@;
    color: @muted@;
    border: 1px solid @border2@;
    font-weight: 400;
}
QPushButton#primary:disabled {
    background: @raised@;
    color: @muted@;
    border: 1px solid @border2@;
    font-weight: 500;
}
QPushButton[seg="true"]:disabled { background: @panel@; color: @muted@; }
QPushButton#ghostDanger:disabled { border: 1px solid @border2@; color: @muted@; }
QPushButton#flat { background: transparent; border: none; color: @text2@; padding: 0 6px; }
QPushButton#flat:hover { color: @text@; background: @hover@; }
QPushButton[chip="true"] { background: @raised@; border: 1px solid @border2@; border-radius: 3px; padding: 0; color: @muted@; font-size: 10px; }
QPushButton[chip="true"]:hover { background: @hover@; color: @text@; }
QToolButton[flat="true"] { background: transparent; border: none; color: @muted@; padding: 0; }
QToolButton[flat="true"]:hover { background: @hover@; color: @text@; }

QComboBox {
    background: @raised@;
    border: 1px solid @border2@;
    border-radius: 4px;
    padding: 0 8px;
    color: @text2@;
}
QComboBox:hover { color: @text@; }
QPushButton#ws { background: @raised@; border: 1px solid @border2@; border-radius: 4px; color: @text2@; padding: 0 10px; text-align: left; }
QPushButton#ws:hover { background: @hover@; color: @text@; }
QMenu { background: @raised@; border: 1px solid @border2@; padding: 4px; color: @text2@; }
QMenu::item { padding: 6px 20px 6px 12px; border-radius: 3px; }
QMenu::item:selected { background: @hover@; color: @text@; }
QComboBox::drop-down { background: transparent; border: none; width: 18px; }

QComboBox QAbstractItemView {
    background: @panel@;
    border: 1px solid @border@;
    color: @text@;
    selection-background-color: @hover@;
    outline: none;
}

QTableView {
    background: @panel@;
    border: none;
    gridline-color: transparent;
    selection-background-color: @hover@;
    selection-color: @text@;
    outline: none;
}
QTableView::item { border: none; border-bottom: 1px solid @border@; padding: 0 6px; }
QTableView::item:selected { background: @hover@; }
QHeaderView::section {
    background: @panel@;
    color: @muted@;
    border: none;
    border-bottom: 1px solid @border@;
    padding: 0 8px;
    font-size: 10px;
}
QTableCornerButton::section { background: @panel@; border: none; }

QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent;
    color: @muted@;
    border: none;
    border-bottom: 2px solid transparent;
    padding: 0 14px;
    height: 30px;
    font-size: 12px;
}
QTabBar::tab:hover { color: @text2@; }
QTabBar::tab:selected { color: @text@; border-bottom: 2px solid @accent@; }

QPlainTextEdit#log {
    background: @panel@;
    border: none;
    color: @text2@;
    font-family: "Cascadia Mono", Consolas, monospace;
    font-size: 11px;
    selection-background-color: @accent@;
}

QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: @border2@; border-radius: 5px; min-height: 24px; }
QScrollBar::handle:vertical:hover { background: @handle@; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: @border2@; border-radius: 5px; min-width: 24px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

QSplitter::handle { background: @border@; }
QToolTip { background: @raised@; color: @text@; border: 1px solid @border2@; padding: 4px 6px; }

QWidget#chartPanel { background: @canvas@; }
QWidget#chartHeader { background: @canvas@; border-bottom: 1px solid @border@; }
QWidget#chartToolbar { background: @canvas@; border-bottom: 1px solid @border@; }
QLabel#chartSymbol {
    color: @text@;
    font-family: "Cascadia Mono", Consolas, monospace;
    font-size: 13px;
    font-weight: 600;
}
QWidget#panelHeader { background: @panel@; border-bottom: 1px solid @border@; }
QWidget#divider { background: @border2@; border: none; }
QWidget#searchWrap { background: @raised@; border: 1px solid @border2@; border-radius: 4px; }
QWidget#searchWrap QLineEdit { background: transparent; border: none; padding: 0; }
QPushButton[chip="true"][active="true"] {
    background: @accent@;
    border-color: @accent@;
    color: @onAccent@;
}
QPushButton:disabled { color: @muted@; }
QLineEdit:disabled { background: @panel@; color: @muted@; }
QTableView#watchTable { background: @panel@; alternate-background-color: @panel@; }
QTableView#watchTable::item:selected { background: @hover@; color: @text@; }
QTabBar#watchGroups::tab { height: 24px; padding: 0 8px; font-size: 11px; }
QTabBar#dockTabs::tab { height: 28px; padding: 0 10px; }
)QSS";

    QString css = QString::fromUtf8(kTemplate);
    struct Sub {
        const char* key;
        QColor ThemeTokens::*field;
    };
    const Sub subs[] = {
        {"@bg@", &ThemeTokens::bg},         {"@canvas@", &ThemeTokens::canvas},
        {"@chrome@", &ThemeTokens::chrome}, {"@panel@", &ThemeTokens::panel},
        {"@raised@", &ThemeTokens::raised}, {"@hover@", &ThemeTokens::hover},
        {"@border@", &ThemeTokens::border}, {"@border2@", &ThemeTokens::border2},
        {"@grid@", &ThemeTokens::grid},     {"@text@", &ThemeTokens::text},
        {"@text2@", &ThemeTokens::text2},   {"@muted@", &ThemeTokens::muted},
        {"@accent@", &ThemeTokens::accent}, {"@up@", &ThemeTokens::up},
        {"@down@", &ThemeTokens::down},     {"@warn@", &ThemeTokens::warn},
        {"@danger@", &ThemeTokens::danger},   {"@onAccent@", &ThemeTokens::onAccent},
        {"@ma5@", &ThemeTokens::ma5},         {"@ma10@", &ThemeTokens::ma10},
        {"@ma20@", &ThemeTokens::ma20},       {"@handle@", &ThemeTokens::handle},
        {"@upHover@", &ThemeTokens::upHover}, {"@downHover@", &ThemeTokens::downHover},
    };
    for (const Sub& s : subs) {
        css.replace(QString::fromUtf8(s.key), (t.*(s.field)).name());
    }
    return css;
}

void applyTheme(QApplication& app, const ThemeTokens& t) {
    app.setStyle(QStyleFactory::create("Fusion"));

    QPalette p;
    p.setColor(QPalette::Window, t.bg);
    p.setColor(QPalette::WindowText, t.text);
    p.setColor(QPalette::Base, t.panel);
    p.setColor(QPalette::AlternateBase, t.raised);
    p.setColor(QPalette::Text, t.text);
    p.setColor(QPalette::Button, t.raised);
    p.setColor(QPalette::ButtonText, t.text);
    p.setColor(QPalette::Highlight, t.accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, t.raised);
    p.setColor(QPalette::ToolTipText, t.text);
    p.setColor(QPalette::PlaceholderText, t.muted);
    app.setPalette(p);

    QFont f(QStringLiteral("Segoe UI"));
    f.setPixelSize(12);
    app.setFont(f);

    app.setStyleSheet(styleSheet(t));
}
