// qfterm UI 原型（P0 视觉地基的可运行验证）。
//
// 目标：用真实 Qt 控件验证 docs/subsystems/ui.md v1.0 的令牌、布局与控件规格，
// 而不是一张静态图。数据全部本地合成，不连行情、不连 CTP、不写数据库。
//
// 用法：
//   qfterm_proto                正常启动
//   qfterm_proto --shot out.png 离屏渲染一张窗口截图后退出（评审/回归用）
#include "theme.hpp"
#include "../ui/icons.hpp"

#include <QApplication>
#include <QAction>
#include <QMenu>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <QDir>
#include <QImage>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace {

constexpr int kWatchWidth = 248;
constexpr int kTicketWidth = 300;
constexpr int kDockHeight = 172;
constexpr int kAxisWidth = 72;
constexpr int kTimeAxisHeight = 26;
constexpr int kRowHeight = 28;

void repolish(QWidget* w) {
    if (w == nullptr) {
        return;
    }
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

QLabel* makeLabel(const QString& text, const char* role, QWidget* parent = nullptr) {
    auto* label = new QLabel(text, parent);
    label->setProperty("role", role);
    return label;
}

QTableWidget* makeTable(int columns, QWidget* parent = nullptr) {
    auto* table = new QTableWidget(0, columns, parent);
    table->setShowGrid(false);
    table->setFrameShape(QFrame::NoFrame);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setFocusPolicy(Qt::NoFocus);
    table->setAlternatingRowColors(false);
    table->setWordWrap(false);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(kRowHeight);
    table->horizontalHeader()->setFixedHeight(26);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QFont bodyFont = table->font();
    bodyFont.setPixelSize(11);
    table->setFont(bodyFont);
    return table;
}

QFont monoFont(int pixelSize) {
    QFont font(QStringLiteral("Cascadia Mono"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(pixelSize);
    return font;
}

QTableWidgetItem* makeItem(const QString& text, const QColor& color, bool rightAligned,
                           bool mono) {
    auto* item = new QTableWidgetItem(text);
    item->setForeground(color);
    item->setTextAlignment(rightAligned ? (Qt::AlignRight | Qt::AlignVCenter)
                                        : (Qt::AlignLeft | Qt::AlignVCenter));
    if (mono) {
        item->setFont(monoFont(11));
    }
    return item;
}

QTableWidgetItem* headerItem(const QString& text, bool rightAligned) {
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(rightAligned ? (Qt::AlignRight | Qt::AlignVCenter)
                                        : (Qt::AlignLeft | Qt::AlignVCenter));
    return item;
}

// ---------------------------------------------------------------- 数据

struct Bar {
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double volume = 0.0;
};

struct Instrument {
    QString code;
    QString name;
    QString exchange;
    double price = 0.0;
    double change = 0.0;
    int multiplier = 10;
    QString contract;
};

QVector<Instrument> instruments() {
    return {
        {QStringLiteral("rb2610"), QStringLiteral("螺纹钢"), QStringLiteral("SHFE"), 3496.0, 0.32, 10, QStringLiteral("螺纹钢2610")},
        {QStringLiteral("i2605"), QStringLiteral("铁矿石"), QStringLiteral("DCE"), 812.5, -0.86, 100, QStringLiteral("铁矿石2605")},
        {QStringLiteral("au2602"), QStringLiteral("沪金"), QStringLiteral("SHFE"), 618.42, 0.51, 1000, QStringLiteral("沪金2602")},
        {QStringLiteral("ag2602"), QStringLiteral("沪银"), QStringLiteral("SHFE"), 7428.0, -0.21, 15, QStringLiteral("沪银2602")},
        {QStringLiteral("cu2601"), QStringLiteral("沪铜"), QStringLiteral("SHFE"), 74820.0, 0.94, 5, QStringLiteral("沪铜2601")},
        {QStringLiteral("sc2601"), QStringLiteral("原油"), QStringLiteral("INE"), 528.7, -1.12, 1000, QStringLiteral("原油2601")},
        {QStringLiteral("IF2512"), QStringLiteral("沪深300"), QStringLiteral("CFFEX"), 3986.4, 0.18, 300, QStringLiteral("沪深300 2512")},
        {QStringLiteral("BTCUSDT"), QStringLiteral("BTC"), QStringLiteral("BINANCE"), 96420.5, 1.24, 1, QStringLiteral("BTCUSDT")},
        {QStringLiteral("ETHUSDT"), QStringLiteral("ETH"), QStringLiteral("BINANCE"), 3382.1, -0.44, 1, QStringLiteral("ETHUSDT")},
        {QStringLiteral("ru2605"), QStringLiteral("橡胶"), QStringLiteral("SHFE"), 14280.0, 0.72, 10, QStringLiteral("橡胶2605")},
    };
}

QString formatPrice(double price) {
    return QString::number(price, 'f', price >= 1000.0 ? 1 : 2);
}

QString formatSigned(double value, int decimals) {
    return QStringLiteral("%1%2").arg(value >= 0.0 ? QStringLiteral("+") : QString()).arg(
        value, 0, 'f', decimals);
}

// 保证金占用条：轨道 + 填充，两段颜色都由令牌给。
class RiskBar : public QWidget {
public:
    RiskBar(const ThemeTokens& tokens, double ratio, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens), m_ratio(ratio) {
        setFixedHeight(4);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(m_t.bg);
        p.drawRoundedRect(rect(), 2, 2);
        QRect fill = rect();
        fill.setWidth(static_cast<int>(std::lround(width() * m_ratio)));
        p.setBrush(m_t.warn);
        p.drawRoundedRect(fill, 2, 2);
    }

private:
    ThemeTokens m_t;
    double m_ratio = 0.0;
};

// ---------------------------------------------------------------- 图表

class ChartWidget : public QWidget {
public:
    explicit ChartWidget(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens) {
        setMouseTracking(true);
        setMinimumHeight(320);
        m_bars = buildSeries(0);
        computeMovingAverages();
    }

    QString instrumentCode() const { return m_inst.code; }

    void setInstrument(const Instrument& inst) {
        m_inst = inst;
        m_bars = buildSeries(0);
        computeMovingAverages();
        update();
    }

    void setPeriod(int index) {
        m_period = index;
        m_bars = buildSeries(index);
        computeMovingAverages();
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), m_t.canvas);
        if (m_bars.isEmpty()) {
            return;
        }

        const int w = width();
        const int h = height();
        const int plotRight = w - kAxisWidth;
        const int headerH = 72;
        const int timeTop = h - kTimeAxisHeight;
        const int volH = static_cast<int>(static_cast<double>(timeTop - headerH) * 0.22);
        const int priceTop = headerH;
        const int priceBottom = timeTop - volH - 8;

        double lo = m_bars.first().low;
        double hi = m_bars.first().high;
        double maxVol = 1.0;
        for (const Bar& bar : m_bars) {
            lo = std::min(lo, bar.low);
            hi = std::max(hi, bar.high);
            maxVol = std::max(maxVol, bar.volume);
        }
        const double pad = (hi - lo) * 0.06 + 1e-9;
        lo -= pad;
        hi += pad;
        const auto priceY = [&](double price) {
            const double ratio = (price - lo) / (hi - lo);
            return priceBottom -
                   static_cast<int>(std::lround(ratio * static_cast<double>(priceBottom - priceTop)));
        };

        const int count = m_bars.size();
        const double step = static_cast<double>(plotRight) / static_cast<double>(count);
        const auto barX = [&](int index) {
            return static_cast<int>(std::lround((static_cast<double>(index) + 0.5) * step));
        };

        drawHeader(p, plotRight);

        QFont axisFont = monoFont(10);
        p.setFont(axisFont);
        for (int i = 0; i <= 4; ++i) {
            const int y = priceTop + (priceBottom - priceTop) * i / 4;
            p.setPen(QPen(m_t.grid, 1));
            p.drawLine(0, y, plotRight, y);
            const double price = hi - (hi - lo) * static_cast<double>(i) / 4.0;
            p.setPen(m_t.muted);
            // 现价标签会盖住同高的刻度文字，留出 12px 让位。
            if (std::abs(y - priceY(m_bars.last().close)) > 12) {
                p.drawText(QRect(plotRight + 8, y - 9, kAxisWidth - 12, 18),
                           Qt::AlignLeft | Qt::AlignVCenter,
                           formatPrice(price));
            }
        }
        p.setPen(QPen(m_t.border, 1));
        p.drawLine(plotRight, headerH, plotRight, timeTop);

        const int body = std::max(1, static_cast<int>(std::lround(step * 0.66)));
        for (int i = 0; i < count; ++i) {
            const Bar& bar = m_bars.at(i);
            const QColor color = bar.close >= bar.open ? m_t.up : m_t.down;
            const int x = barX(i);
            p.setPen(QPen(color, 1));
            p.drawLine(x, priceY(bar.high), x, priceY(bar.low));
            const int yOpen = priceY(bar.open);
            const int yClose = priceY(bar.close);
            const int top = std::min(yOpen, yClose);
            const int height = std::max(1, std::abs(yClose - yOpen));
            p.fillRect(QRect(x - body / 2, top, body, height), color);
        }

        const double lastClose = m_bars.last().close;
        const int lastY = priceY(lastClose);
        QPen lastPen(m_t.muted, 1, Qt::DashLine);
        lastPen.setDashPattern({4.0, 4.0});
        p.setPen(lastPen);
        p.drawLine(0, lastY, plotRight, lastY);
        const QRect lastTag(plotRight + 2, lastY - 9, kAxisWidth - 4, 18);
        p.setPen(Qt::NoPen);
        p.setBrush(m_t.raised);
        p.drawRect(lastTag);
        p.setPen(m_t.text);
        p.drawText(lastTag, Qt::AlignCenter, formatPrice(lastClose));

        drawMovingAverage(p, priceY, barX, m_ma5, QColor("#F3C45E"));
        drawMovingAverage(p, priceY, barX, m_ma10, QColor("#7EB0F6"));
        drawMovingAverage(p, priceY, barX, m_ma20, QColor("#CB8AE2"));

        p.setPen(QPen(m_t.border, 1));
        p.drawLine(0, priceBottom + 4, plotRight, priceBottom + 4);
        p.setFont(axisFont);
        p.setPen(m_t.muted);
        p.drawText(QRect(14, priceBottom + 6, 200, 16), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("VOL %1k").arg(maxVol / 1000.0, 0, 'f', 1));
        const int volTop = priceBottom + 26;
        const int volBottom = timeTop - 6;
        for (int i = 0; i < count; ++i) {
            const Bar& bar = m_bars.at(i);
            const int x = barX(i);
            const int height = static_cast<int>(
                std::lround(bar.volume / maxVol * static_cast<double>(volBottom - volTop)));
            QColor color = bar.close >= bar.open ? m_t.up : m_t.down;
            color.setAlpha(140);
            p.fillRect(QRect(x - body / 2, volBottom - height, body, height), color);
        }

        p.setPen(QPen(m_t.border, 1));
        p.drawLine(0, timeTop, w, timeTop);
        p.setFont(axisFont);
        p.setPen(m_t.muted);
        const QStringList stamps = {QStringLiteral("09:30"), QStringLiteral("10:30"),
                                    QStringLiteral("11:30"), QStringLiteral("13:30"),
                                    QStringLiteral("14:30")};
        for (int i = 0; i < stamps.size(); ++i) {
            const double ratio = static_cast<double>(i) / static_cast<double>(stamps.size() - 1);
            const int x = static_cast<int>(std::lround(ratio * plotRight));
            if (i == 0) {
                p.drawText(QRect(x + 2, timeTop + 4, 60, 18), Qt::AlignLeft | Qt::AlignVCenter,
                           stamps.at(i));
            } else if (i == stamps.size() - 1) {
                p.drawText(QRect(x - 62, timeTop + 4, 60, 18), Qt::AlignRight | Qt::AlignVCenter,
                           stamps.at(i));
            } else {
                p.drawText(QRect(x - 30, timeTop + 4, 60, 18), Qt::AlignCenter, stamps.at(i));
            }
        }

        if (m_hasCursor && m_cursor.x() < plotRight && m_cursor.y() > headerH &&
            m_cursor.y() < timeTop) {
            p.setPen(QPen(QColor("#C4CCDA"), 1, Qt::DashLine));
            p.drawLine(m_cursor.x(), headerH, m_cursor.x(), timeTop);
            p.drawLine(0, m_cursor.y(), plotRight, m_cursor.y());

            const double ratio = static_cast<double>(priceBottom - m_cursor.y()) /
                                 static_cast<double>(priceBottom - priceTop);
            const double price = lo + ratio * (hi - lo);
            const QRect priceBox(plotRight + 2, m_cursor.y() - 9, kAxisWidth - 4, 18);
            p.setPen(Qt::NoPen);
            p.setBrush(m_t.raised);
            p.drawRect(priceBox);
            p.setPen(m_t.text);
            p.drawText(priceBox, Qt::AlignCenter, formatPrice(price));

            const int index = std::clamp(static_cast<int>(m_cursor.x() / step), 0, count - 1);
            const QString stamp = QStringLiteral("%1:%2")
                                      .arg(9 + index / 20)
                                      .arg((30 + (index * 3) % 30), 2, 10, QLatin1Char('0'));
            const QRect timeBox(m_cursor.x() - 32, timeTop + 2, 64, 18);
            p.setPen(Qt::NoPen);
            p.setBrush(m_t.raised);
            p.drawRect(timeBox);
            p.setPen(m_t.text);
            p.drawText(timeBox, Qt::AlignCenter, stamp);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        m_cursor = event->pos();
        m_hasCursor = true;
        setCursor(Qt::CrossCursor);
        update();
    }

    void leaveEvent(QEvent* event) override {
        Q_UNUSED(event);
        m_hasCursor = false;
        update();
    }

private:
    QVector<Bar> buildSeries(int period) const {
        const int count = 170;
        quint32 seed = static_cast<quint32>(qHash(m_inst.code)) + static_cast<quint32>(period) * 977u;
        QRandomGenerator rng(seed);
        QVector<Bar> bars;
        bars.reserve(count);
        double price = m_inst.price;
        double trend = 0.0;
        double amplitude = 0.0022 + static_cast<double>(period) * 0.0004;
        for (int i = 0; i < count; ++i) {
            trend = trend * 0.92 + (rng.generateDouble() - 0.5) * 0.35;
            const double open = price;
            const double close = open * (1.0 + trend * amplitude);
            Bar bar;
            bar.open = open;
            bar.close = close;
            bar.high = std::max(open, close) * (1.0 + rng.generateDouble() * 0.0016);
            bar.low = std::min(open, close) * (1.0 - rng.generateDouble() * 0.0016);
            bar.volume = 400.0 + rng.generateDouble() * 900.0;
            bars.append(bar);
            price = close;
        }
        return bars;
    }

    void computeMovingAverages() {
        const auto average = [this](int window) {
            QVector<double> out(m_bars.size(), 0.0);
            double sum = 0.0;
            for (int i = 0; i < m_bars.size(); ++i) {
                sum += m_bars.at(i).close;
                if (i >= window) {
                    sum -= m_bars.at(i - window).close;
                }
                if (i >= window - 1) {
                    out[i] = sum / static_cast<double>(window);
                }
            }
            return out;
        };
        m_ma5 = average(5);
        m_ma10 = average(10);
        m_ma20 = average(20);
    }

    void drawHeader(QPainter& p, int plotRight) const {
        const Bar& last = m_bars.last();
        const double change = last.close - m_bars.first().open;
        const double changePct = change / m_bars.first().open * 100.0;
        const QColor tone = change >= 0.0 ? m_t.up : m_t.down;

        QFont titleFont(QStringLiteral("Segoe UI"));
        titleFont.setPixelSize(13);
        titleFont.setWeight(QFont::DemiBold);
        p.setFont(titleFont);
        p.setPen(m_t.text);
        const QString title = m_inst.code + QStringLiteral(" · ") + m_inst.contract;
        p.drawText(QRect(14, 4, plotRight - 110, 22), Qt::AlignLeft | Qt::AlignVCenter, title);

        const int titleWidth = QFontMetrics(titleFont).horizontalAdvance(title);
        QFont tagFont(QStringLiteral("Segoe UI"));
        tagFont.setPixelSize(9);
        p.setFont(tagFont);
        const QRect tagRect(20 + titleWidth, 9, 44, 15);
        p.setPen(Qt::NoPen);
        p.setBrush(m_t.raised);
        p.drawRoundedRect(tagRect, 3, 3);
        p.setPen(m_t.text2);
        p.drawText(tagRect, Qt::AlignCenter, m_inst.exchange);

        p.setFont(monoFont(10));
        p.setPen(m_t.text2);
        p.drawText(QRect(14, 26, 340, 18), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("O %1   H %2   L %3   C %4")
                       .arg(formatPrice(last.open), formatPrice(last.high),
                            formatPrice(last.low), formatPrice(last.close)));
        p.setPen(tone);
        p.drawText(QRect(14, 44, 240, 18), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("%1   %2%").arg(formatSigned(change, 1), formatSigned(changePct, 2)));

        int legendX = 300;
        const auto legend = [&](const QString& name, const QVector<double>& series,
                                const QColor& color) {
            const double value = series.isEmpty() ? 0.0 : series.last();
            p.setPen(color);
            p.drawText(QRect(legendX, 44, 110, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("%1 %2").arg(name, QString::number(value, 'f', 1)));
            legendX += 96;
        };
        legend(QStringLiteral("MA5"), m_ma5, QColor("#F3C45E"));
        legend(QStringLiteral("MA10"), m_ma10, QColor("#7EB0F6"));
        legend(QStringLiteral("MA20"), m_ma20, QColor("#CB8AE2"));
    }

    static void drawMovingAverage(QPainter& p, const std::function<int(double)>& priceY,
                                  const std::function<int(int)>& barX,
                                  const QVector<double>& series, const QColor& color) {
        if (series.size() != barX(series.size() - 1) && series.isEmpty()) {
            return;
        }
        QPainterPath path;
        bool started = false;
        for (int i = 0; i < series.size(); ++i) {
            const double value = series.at(i);
            if (value <= 0.0) {
                continue;
            }
            const QPointF point(barX(i), priceY(value));
            if (!started) {
                path.moveTo(point);
                started = true;
            } else {
                path.lineTo(point);
            }
        }
        p.setPen(QPen(color, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }

    ThemeTokens m_t;
    Instrument m_inst = instruments().first();
    int m_period = 0;
    QVector<Bar> m_bars;
    QVector<double> m_ma5;
    QVector<double> m_ma10;
    QVector<double> m_ma20;
    QPoint m_cursor;
    bool m_hasCursor = false;
};

// ---------------------------------------------------------------- 自选

class WatchlistPanel : public QWidget {
public:
    explicit WatchlistPanel(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens) {
        setObjectName(QStringLiteral("watchPanel"));
        setFixedWidth(kWatchWidth);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        auto* header = new QWidget(this);
        header->setFixedHeight(34);
        auto* headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(14, 0, 10, 0);
        headerLayout->setSpacing(6);
        QLabel* title = makeLabel(QStringLiteral("自选"), "section", header);
        QFont titleFont = title->font();
        titleFont.setPixelSize(12);
        titleFont.setWeight(QFont::DemiBold);
        title->setFont(titleFont);
        auto* count = makeLabel(QStringLiteral("10"), "hint", header);
        auto* add = new QPushButton(QStringLiteral("+"), header);
        add->setObjectName(QStringLiteral("flat"));
        add->setFixedSize(22, 22);
        headerLayout->addWidget(title);
        headerLayout->addWidget(count);
        headerLayout->addStretch(1);
        headerLayout->addWidget(add);

        auto* tabs = new QTabBar(this);
        tabs->addTab(QStringLiteral("全部"));
        tabs->addTab(QStringLiteral("黑色"));
        tabs->addTab(QStringLiteral("贵金属"));
        tabs->setDrawBase(false);
        tabs->setExpanding(false);
        tabs->setFixedHeight(30);

        m_table = makeTable(4, this);
        m_table->setHorizontalHeaderItem(0, headerItem(QStringLiteral("代码"), false));
        m_table->setHorizontalHeaderItem(1, headerItem(QStringLiteral("名称"), false));
        m_table->setHorizontalHeaderItem(2, headerItem(QStringLiteral("最新"), true));
        m_table->setHorizontalHeaderItem(3, headerItem(QStringLiteral("涨跌%"), true));
        m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        for (int c : {0, 2, 3}) {
            m_table->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Fixed);
        }
        m_table->setColumnWidth(0, 66);
        m_table->setColumnWidth(2, 62);
        m_table->setColumnWidth(3, 58);

        const QVector<Instrument> list = instruments();
        for (int i = 0; i < list.size(); ++i) {
            const Instrument& inst = list.at(i);
            m_table->insertRow(i);
            m_table->setRowHeight(i, kRowHeight);
            m_table->setItem(i, 0, makeItem(inst.code, m_t.text, false, true));
            m_table->setItem(i, 1, makeItem(inst.name, m_t.text2, false, false));
            m_table->setItem(i, 2, makeItem(formatPrice(inst.price), m_t.text2, true, true));
            m_table->setItem(i, 3,
                             makeItem(formatSigned(inst.change, 2) + QStringLiteral("%"),
                                      inst.change >= 0.0 ? m_t.up : m_t.down, true, true));
        }
        m_table->selectRow(0);
        connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int) {
            if (onChosen) {
                onChosen(row);
            }
        });

        auto* account = new QWidget(this);
        account->setFixedHeight(128);
        auto* grid = new QGridLayout(account);
        grid->setContentsMargins(14, 10, 14, 6);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(7);
        struct AccountRow {
            const char* label;
            const char* value;
            const char* role;
        };
        const AccountRow accountRows[] = {
            {"权益", "¥1,024,860", "mono-strong"},
            {"可用", "¥842,300", "mono"},
            {"浮盈", "+1,410.0", "up"},
        };
        int row = 0;
        for (const AccountRow& item : accountRows) {
            grid->addWidget(makeLabel(QString::fromUtf8(item.label), "muted", account), row, 0);
            auto* value = makeLabel(QString::fromUtf8(item.value), item.role, account);
            value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            grid->addWidget(value, row, 1);
            ++row;
        }
        grid->addWidget(new RiskBar(m_t, 0.42, account), row, 0, 1, 2);
        grid->addWidget(makeLabel(QStringLiteral("占用 42% · 风险度 低"), "hint", account), row + 1,
                        0, 1, 2);

        layout->addWidget(header);
        layout->addWidget(tabs);
        layout->addWidget(m_table, 1);
        layout->addWidget(account);
    }

    void choose(int index) {
        if (index >= 0 && index < m_table->rowCount()) {
            m_table->selectRow(index);
        }
        if (onChosen) {
            onChosen(index);
        }
    }

    std::function<void(int)> onChosen;

private:
    ThemeTokens m_t;
    QTableWidget* m_table = nullptr;
};

// ---------------------------------------------------------------- 下单面板

class OrderTicket : public QWidget {
public:
    explicit OrderTicket(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens) {
        setObjectName(QStringLiteral("ticketPanel"));
        setFixedWidth(kTicketWidth);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 8, 14, 10);
        layout->setSpacing(8);

        // 标题
        auto* titleRow = new QHBoxLayout();
        QLabel* title = makeLabel(QStringLiteral("下单"), "section", this);
        QFont f = title->font();
        f.setPixelSize(12);
        f.setWeight(QFont::DemiBold);
        title->setFont(f);
        auto* more = new QPushButton(QStringLiteral("⋯"), this);
        more->setObjectName(QStringLiteral("flat"));
        more->setFixedSize(22, 22);
        titleRow->addWidget(title);
        titleRow->addStretch(1);
        titleRow->addWidget(more);

        // 合约行
        m_codeLabel = new QLabel(QStringLiteral("rb2610"), this);
        QFont codeFont = monoFont(12);
        codeFont.setWeight(QFont::DemiBold);
        m_codeLabel->setFont(codeFont);
        m_codeLabel->setProperty("role", "mono-strong");
        m_nameLabel = makeLabel(QStringLiteral("螺纹钢2610"), "muted", this);
        m_symbolTag = makeLabel(QStringLiteral("SHFE"), "hint", this);
        m_priceLabel = makeLabel(QStringLiteral("3496.0"), "up", this);
        QFont priceFont = monoFont(12);
        priceFont.setWeight(QFont::DemiBold);
        m_priceLabel->setFont(priceFont);
        auto* symbolRow = new QHBoxLayout();
        symbolRow->setSpacing(6);
        symbolRow->addWidget(m_codeLabel);
        symbolRow->addWidget(m_nameLabel);
        symbolRow->addStretch(1);
        symbolRow->addWidget(m_symbolTag);
        symbolRow->addWidget(m_priceLabel);

        // 买卖
        auto* sideRow = new QHBoxLayout();
        sideRow->setSpacing(6);
        m_buyButton = new QPushButton(QStringLiteral("买入"), this);
        m_buyButton->setObjectName(QStringLiteral("buy"));
        m_sellButton = new QPushButton(QStringLiteral("卖出"), this);
        m_sellButton->setObjectName(QStringLiteral("sell"));
        for (QPushButton* button : {m_buyButton, m_sellButton}) {
            button->setCheckable(true);
            button->setFixedHeight(38);
            button->setCursor(Qt::PointingHandCursor);
            sideRow->addWidget(button);
        }
        m_buyButton->setChecked(true);

        // 开平
        auto* offsetRow = new QHBoxLayout();
        offsetRow->setSpacing(4);
        const QStringList offsets = {QStringLiteral("开仓"), QStringLiteral("平今"),
                                     QStringLiteral("平昨")};
        for (int i = 0; i < offsets.size(); ++i) {
            auto* button = new QPushButton(offsets.at(i), this);
            button->setProperty("seg", true);
            button->setProperty("active", i == 0);
            button->setCheckable(true);
            button->setFixedHeight(28);
            button->setCursor(Qt::PointingHandCursor);
            m_offsetButtons.append(button);
            offsetRow->addWidget(button);
        }

        // 价格
        auto* priceLabel = makeLabel(QStringLiteral("价格"), "hint", this);
        auto* priceRow = new QHBoxLayout();
        priceRow->setSpacing(6);
        m_priceEdit = new QLineEdit(QStringLiteral("3496.0"), this);
        m_priceEdit->setFixedHeight(32);
        m_priceEdit->setFont(monoFont(12));
        auto* minus = new QPushButton(QStringLiteral("−"), this);
        auto* plus = new QPushButton(QStringLiteral("+"), this);
        for (QPushButton* button : {minus, plus}) {
            button->setObjectName(QStringLiteral("icon"));
            button->setFixedSize(26, 32);
        }
        priceRow->addWidget(m_priceEdit, 1);
        priceRow->addWidget(minus);
        priceRow->addWidget(plus);

        // 数量
        auto* qtyLabel = makeLabel(QStringLiteral("数量"), "hint", this);
        auto* qtyRow = new QHBoxLayout();
        qtyRow->setSpacing(4);
        m_qtyEdit = new QLineEdit(QStringLiteral("3"), this);
        m_qtyEdit->setFixedHeight(32);
        m_qtyEdit->setFixedWidth(72);
        m_qtyEdit->setFont(monoFont(12));
        auto* unit = makeLabel(QStringLiteral("手"), "muted", this);
        qtyRow->addWidget(m_qtyEdit);
        qtyRow->addWidget(unit);
        qtyRow->addStretch(1);
        const QStringList ratios = {QStringLiteral("25%"), QStringLiteral("50%"),
                                    QStringLiteral("75%"), QStringLiteral("100%")};
        for (const QString& ratio : ratios) {
            auto* button = new QPushButton(ratio, this);
            button->setFixedHeight(26);
            button->setFixedWidth(34);
            button->setProperty("chip", true);
            QFont chipFont = button->font();
            chipFont.setPixelSize(10);
            button->setFont(chipFont);
            qtyRow->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, ratio]() {
                const double percent = ratio.left(ratio.size() - 1).toDouble() / 100.0;
                m_qtyEdit->setText(QString::number(std::max(1, static_cast<int>(std::lround(6 * percent)))));
            });
        }

        // 预估
        auto* summary = new QWidget(this);
        auto* summaryGrid = new QGridLayout(summary);
        summaryGrid->setContentsMargins(0, 2, 0, 0);
        summaryGrid->setHorizontalSpacing(8);
        summaryGrid->setVerticalSpacing(4);
        const QStringList summaryLabels = {QStringLiteral("保证金"), QStringLiteral("手续费"),
                                           QStringLiteral("可用资金"), QStringLiteral("下单后仓位")};
        for (int i = 0; i < summaryLabels.size(); ++i) {
            summaryGrid->addWidget(makeLabel(summaryLabels.at(i), "muted", summary), i, 0);
            m_summaryLabels.append(makeLabel(QStringLiteral("—"), "mono", summary));
            m_summaryLabels.last()->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            summaryGrid->addWidget(m_summaryLabels.last(), i, 1);
        }

        // 主按钮
        m_primary = new QPushButton(QStringLiteral("买入开仓 · 3 手"), this);
        m_primary->setObjectName(QStringLiteral("primary"));
        m_primary->setProperty("dir", "buy");
        m_primary->setFixedHeight(38);
        m_primary->setCursor(Qt::PointingHandCursor);
        m_hint = makeLabel(QStringLiteral("Ctrl Enter 提交 · 实盘需二次确认"), "hint", this);
        m_hint->setAlignment(Qt::AlignHCenter);

        // 持仓
        auto* positionHeader = new QHBoxLayout();
        auto* positionTitle = makeLabel(QStringLiteral("持仓"), "section", this);
        auto* closeAll = new QPushButton(QStringLiteral("平仓"), this);
        closeAll->setObjectName(QStringLiteral("flat"));
        closeAll->setFixedHeight(22);
        positionHeader->addWidget(positionTitle);
        positionHeader->addWidget(makeLabel(QStringLiteral("3"), "hint", this));
        positionHeader->addStretch(1);
        positionHeader->addWidget(closeAll);

        m_positionTable = makeTable(4, this);
        m_positionTable->setHorizontalHeaderItem(0, headerItem(QStringLiteral("合约"), false));
        m_positionTable->setHorizontalHeaderItem(1, headerItem(QStringLiteral("方向/数量"), true));
        m_positionTable->setHorizontalHeaderItem(2, headerItem(QStringLiteral("均价"), true));
        m_positionTable->setHorizontalHeaderItem(3, headerItem(QStringLiteral("浮盈"), true));
        m_positionTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int c : {1, 2, 3}) {
            m_positionTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::Fixed);
        }
        m_positionTable->setColumnWidth(1, 62);
        m_positionTable->setColumnWidth(2, 62);
        m_positionTable->setColumnWidth(3, 58);
        const struct {
            const char* code;
            const char* side;
            const char* avg;
            const char* pnl;
            bool up;
        } positions[] = {
            {"rb2610", "多 3", "3472.0", "+720.0", true},
            {"cu2601", "空 1", "75210", "+390.0", true},
            {"i2605", "多 2", "809.0", "-700.0", false},
        };
        for (int i = 0; i < 3; ++i) {
            m_positionTable->insertRow(i);
            m_positionTable->setRowHeight(i, kRowHeight);
            const auto& p = positions[i];
            m_positionTable->setItem(i, 0, makeItem(QString::fromUtf8(p.code), m_t.text, false, true));
            m_positionTable->setItem(i, 1, makeItem(QString::fromUtf8(p.side), m_t.text2, true, true));
            m_positionTable->setItem(i, 2, makeItem(QString::fromUtf8(p.avg), m_t.text2, true, true));
            m_positionTable->setItem(i, 3,
                                     makeItem(QString::fromUtf8(p.pnl), p.up ? m_t.up : m_t.down,
                                              true, true));
        }
        m_positionTable->setFixedHeight(26 + 3 * kRowHeight + 2);

        // 风控
        auto* riskTitle = makeLabel(QStringLiteral("风控"), "section", this);
        auto* riskRow = new QHBoxLayout();
        riskRow->addWidget(makeLabel(QStringLiteral("保证金占用 42%"), "hint", this));
        riskRow->addWidget(new RiskBar(m_t, 0.42, this), 1);
        auto* riskFooter = new QHBoxLayout();
        riskFooter->addWidget(makeLabel(QStringLiteral("日内盈亏"), "hint", this));
        auto* pnl = makeLabel(QStringLiteral("-0.8%"), "down", this);
        riskFooter->addWidget(pnl);
        riskFooter->addStretch(1);
        auto* stop = new QPushButton(QStringLiteral("停止开仓"), this);
        stop->setObjectName(QStringLiteral("ghostDanger"));
        stop->setFixedHeight(26);
        stop->setFixedWidth(92);
        riskFooter->addWidget(stop);

        layout->addLayout(titleRow);
        layout->addLayout(symbolRow);
        layout->addLayout(sideRow);
        layout->addLayout(offsetRow);
        layout->addWidget(priceLabel);
        layout->addLayout(priceRow);
        layout->addWidget(qtyLabel);
        layout->addLayout(qtyRow);
        layout->addWidget(summary);
        layout->addWidget(m_primary);
        layout->addWidget(m_hint);
        layout->addSpacing(4);
        layout->addLayout(positionHeader);
        layout->addWidget(m_positionTable);
        layout->addWidget(riskTitle);
        layout->addLayout(riskRow);
        layout->addLayout(riskFooter);
        layout->addStretch(1);

        // 交互
        connect(m_buyButton, &QPushButton::clicked, this, [this]() {
            m_side = 0;
            m_buyButton->setChecked(true);
            m_sellButton->setChecked(false);
            updatePrimary();
        });
        connect(m_sellButton, &QPushButton::clicked, this, [this]() {
            m_side = 1;
            m_sellButton->setChecked(true);
            m_buyButton->setChecked(false);
            updatePrimary();
        });
        for (int i = 0; i < m_offsetButtons.size(); ++i) {
            connect(m_offsetButtons.at(i), &QPushButton::clicked, this, [this, i]() {
                m_offset = i;
                for (int j = 0; j < m_offsetButtons.size(); ++j) {
                    m_offsetButtons.at(j)->setProperty("active", j == i);
                    repolish(m_offsetButtons.at(j));
                }
                updatePrimary();
            });
        }
        connect(minus, &QPushButton::clicked, this, [this]() { stepPrice(-1.0); });
        connect(plus, &QPushButton::clicked, this, [this]() { stepPrice(1.0); });
        connect(m_qtyEdit, &QLineEdit::textChanged, this, [this]() { updatePrimary(); });
        connect(m_priceEdit, &QLineEdit::textChanged, this, [this]() { updateSummary(); });
        connect(m_primary, &QPushButton::clicked, this, [this]() {
            m_primary->setText(QStringLiteral("已提交…"));
            QTimer::singleShot(800, this, [this]() { updatePrimary(); });
        });

        updatePrimary();
    }

    QString instrumentCode() const { return m_inst.code; }

    // 仅用于 --selftest：绕过鼠标事件验证状态机与文案联动。
    void debugSet(int side, int offset, int qty) {
        m_side = side;
        m_offset = offset;
        m_qtyEdit->setText(QString::number(qty));
        m_buyButton->setChecked(side == 0);
        m_sellButton->setChecked(side == 1);
        for (int i = 0; i < m_offsetButtons.size(); ++i) {
            m_offsetButtons.at(i)->setProperty("active", i == offset);
            repolish(m_offsetButtons.at(i));
        }
        updatePrimary();
    }

    QString debugPrimaryText() const { return m_primary->text(); }

    void setInstrument(const Instrument& inst) {
        m_inst = inst;
        m_codeLabel->setText(inst.code);
        m_nameLabel->setText(inst.contract);
        m_symbolTag->setText(inst.exchange);
        m_priceLabel->setText(formatPrice(inst.price));
        m_priceLabel->setProperty("role", inst.change >= 0.0 ? "up" : "down");
        repolish(m_priceLabel);
        m_priceEdit->setText(QString::number(inst.price, 'f', inst.price >= 1000.0 ? 1 : 2));
        updatePrimary();
    }

private:
    void stepPrice(double delta) {
        const double price = m_priceEdit->text().toDouble();
        m_priceEdit->setText(QString::number(std::max(0.0, price + delta), 'f', 2));
    }

    void updateSummary() const {
        const double price = m_priceEdit->text().toDouble();
        const int lots = std::max(1, m_qtyEdit->text().toInt());
        const double notional = price * static_cast<double>(lots) * static_cast<double>(m_inst.multiplier);
        const double margin = notional * 0.12;
        m_summaryLabels.at(0)->setText(QStringLiteral("¥%1").arg(QLocale().toString(margin, 'f', 0)));
        m_summaryLabels.at(1)->setText(QStringLiteral("¥%1").arg(notional * 0.00005, 0, 'f', 2));
        m_summaryLabels.at(2)->setText(QStringLiteral("¥842,300"));
        m_summaryLabels.at(3)->setText(QStringLiteral("%1 手 / %2x")
                                           .arg(3 + lots)
                                           .arg(notional / 200000.0, 0, 'f', 1));
    }

    void updatePrimary() {
        const int lots = std::max(1, m_qtyEdit->text().toInt());
        const QString side = m_side == 0 ? QStringLiteral("买入") : QStringLiteral("卖出");
        const QString offset = m_offsetButtons.at(m_offset)->text();
        m_primary->setText(QStringLiteral("%1%2 · %3 手").arg(side, offset).arg(lots));
        m_primary->setProperty("dir", m_side == 0 ? "buy" : "sell");
        repolish(m_primary);
        m_buyButton->setProperty("active", m_side == 0);
        m_sellButton->setProperty("active", m_side == 1);
        repolish(m_buyButton);
        repolish(m_sellButton);
        updateSummary();
    }

    ThemeTokens m_t;
    Instrument m_inst = instruments().first();
    QLabel* m_codeLabel = nullptr;
    QLabel* m_nameLabel = nullptr;
    QLabel* m_symbolTag = nullptr;
    QLabel* m_priceLabel = nullptr;
    QLineEdit* m_priceEdit = nullptr;
    QLineEdit* m_qtyEdit = nullptr;
    QPushButton* m_buyButton = nullptr;
    QPushButton* m_sellButton = nullptr;
    QPushButton* m_primary = nullptr;
    QLabel* m_hint = nullptr;
    QTableWidget* m_positionTable = nullptr;
    QVector<QPushButton*> m_offsetButtons;
    QVector<QLabel*> m_summaryLabels;
    int m_side = 0;
    int m_offset = 0;
};

// ---------------------------------------------------------------- 底部面板

class BottomDock : public QWidget {
public:
    explicit BottomDock(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens) {
        setObjectName(QStringLiteral("dock"));
        setFixedHeight(kDockHeight);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        auto* tabRow = new QWidget(this);
        tabRow->setFixedHeight(32);
        auto* tabLayout = new QHBoxLayout(tabRow);
        tabLayout->setContentsMargins(6, 0, 10, 0);
        tabLayout->setSpacing(0);

        m_tabs = new QTabBar(tabRow);
        m_tabs->addTab(QStringLiteral("委托  12"));
        m_tabs->addTab(QStringLiteral("成交  8"));
        m_tabs->addTab(QStringLiteral("持仓"));
        m_tabs->addTab(QStringLiteral("日志"));
        m_tabs->setDrawBase(false);
        m_tabs->setExpanding(false);
        tabLayout->addWidget(m_tabs);
        tabLayout->addStretch(1);
        auto* filter = new QPushButton(QStringLiteral("筛选"), tabRow);
        filter->setFixedHeight(24);
        auto* cancelAll = new QPushButton(QStringLiteral("全部撤单"), tabRow);
        cancelAll->setFixedHeight(24);
        cancelAll->setObjectName(QStringLiteral("ghostDanger"));
        tabLayout->addWidget(filter);
        tabLayout->addSpacing(6);
        tabLayout->addWidget(cancelAll);
        tabLayout->addSpacing(8);
        tabLayout->addWidget(toolIcon(QStringLiteral("close"), tokens.text2, QStringLiteral("关闭")));
        tabLayout->addWidget(toolIcon(QStringLiteral("float"), tokens.text2, QStringLiteral("浮动")));
        tabLayout->addWidget(toolIcon(QStringLiteral("expand"), tokens.text2, QStringLiteral("展开")));

        m_stack = new QStackedWidget(this);
        m_stack->addWidget(buildOrderTable());
        m_stack->addWidget(buildTradeTable());
        m_stack->addWidget(buildPositionTable());
        m_stack->addWidget(buildLog());

        layout->addWidget(tabRow);
        layout->addWidget(m_stack, 1);

        connect(m_tabs, &QTabBar::currentChanged, m_stack, &QStackedWidget::setCurrentIndex);
    }

private:
    QToolButton* toolIcon(const QString& name, const QColor& tint, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setIcon(qft::ui::icon(name, tint, 16));
        button->setToolTip(tip);
        button->setFixedSize(24, 24);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("flat", true);  // 样式见 theme.cpp 的 QToolButton[flat="true"]
        return button;
    }

    QWidget* buildOrderTable() {
        auto* table = makeTable(9, this);
        const QStringList headers = {QStringLiteral("时间"), QStringLiteral("合约"),
                                     QStringLiteral("方向"), QStringLiteral("开平"),
                                     QStringLiteral("价格"), QStringLiteral("数量"),
                                     QStringLiteral("已成"), QStringLiteral("状态"),
                                     QStringLiteral("订单号")};
        for (int i = 0; i < headers.size(); ++i) {
            const bool right = i >= 4;
            table->setHorizontalHeaderItem(i, headerItem(headers.at(i), right));
        }
        QHeaderView* header = table->horizontalHeader();
        header->setSectionResizeMode(8, QHeaderView::Stretch);
        for (int i = 0; i < 8; ++i) {
            header->setSectionResizeMode(i, QHeaderView::Fixed);
        }
        table->setColumnWidth(0, 96);
        table->setColumnWidth(1, 96);
        table->setColumnWidth(2, 64);
        table->setColumnWidth(3, 68);
        table->setColumnWidth(4, 96);
        table->setColumnWidth(5, 64);
        table->setColumnWidth(6, 64);
        table->setColumnWidth(7, 88);

        struct Row {
            const char* time;
            const char* code;
            const char* side;
            const char* offset;
            const char* price;
            int lots;
            int filled;
            const char* status;
            bool buy;
            int statusTone;
        };
        const Row rows[] = {
            {"14:31:58", "rb2610", "买", "开仓", "3495.0", 3, 3, "已成交", true, 0},
            {"14:31:52", "rb2610", "卖", "平今", "3498.0", 2, 2, "已成交", false, 0},
            {"14:30:41", "i2605", "买", "开仓", "811.5", 1, 0, "挂单", true, 1},
            {"14:29:07", "au2602", "卖", "平昨", "619.00", 1, 1, "已撤", false, 2},
        };
        for (int i = 0; i < 4; ++i) {
            const Row& row = rows[i];
            table->insertRow(i);
            table->setRowHeight(i, kRowHeight);
            table->setItem(i, 0, makeItem(QString::fromUtf8(row.time), m_t.muted, false, true));
            table->setItem(i, 1, makeItem(QString::fromUtf8(row.code), m_t.text, false, true));
            table->setItem(i, 2,
                           makeItem(QString::fromUtf8(row.side), row.buy ? m_t.up : m_t.down, false,
                                    false));
            table->setItem(i, 3, makeItem(QString::fromUtf8(row.offset), m_t.text2, false, false));
            table->setItem(i, 4, makeItem(QString::fromUtf8(row.price), m_t.text2, true, true));
            table->setItem(i, 5, makeItem(QString::number(row.lots), m_t.text2, true, true));
            table->setItem(i, 6, makeItem(QString::number(row.filled), m_t.text2, true, true));
            const QColor statusColor =
                row.statusTone == 1 ? m_t.accent : (row.statusTone == 2 ? m_t.muted : m_t.text2);
            table->setItem(i, 7, makeItem(QString::fromUtf8(row.status), statusColor, false, false));
            table->setItem(i, 8, makeItem(QStringLiteral("00000042%1").arg(i), m_t.muted, true, true));
        }
        return table;
    }

    QWidget* buildTradeTable() {
        auto* table = makeTable(6, this);
        const QStringList headers = {QStringLiteral("时间"), QStringLiteral("合约"),
                                     QStringLiteral("方向"), QStringLiteral("价格"),
                                     QStringLiteral("数量"), QStringLiteral("成交号")};
        for (int i = 0; i < headers.size(); ++i) {
            table->setHorizontalHeaderItem(i, headerItem(headers.at(i), i >= 3));
        }
        table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
        for (int i = 0; i < 5; ++i) {
            table->horizontalHeader()->setSectionResizeMode(i, QHeaderView::Fixed);
            table->setColumnWidth(i, i == 0 ? 96 : 96);
        }
        const struct {
            const char* time;
            const char* code;
            const char* side;
            const char* price;
            int lots;
            bool buy;
        } rows[] = {
            {"14:31:58", "rb2610", "买", "3495.0", 3, true},
            {"14:31:52", "rb2610", "卖", "3498.0", 2, false},
            {"14:29:07", "au2602", "卖", "619.00", 1, false},
        };
        for (int i = 0; i < 3; ++i) {
            table->insertRow(i);
            table->setRowHeight(i, kRowHeight);
            table->setItem(i, 0, makeItem(QString::fromUtf8(rows[i].time), m_t.muted, false, true));
            table->setItem(i, 1, makeItem(QString::fromUtf8(rows[i].code), m_t.text, false, true));
            table->setItem(i, 2,
                           makeItem(QString::fromUtf8(rows[i].side), rows[i].buy ? m_t.up : m_t.down,
                                    false, false));
            table->setItem(i, 3, makeItem(QString::fromUtf8(rows[i].price), m_t.text2, true, true));
            table->setItem(i, 4, makeItem(QString::number(rows[i].lots), m_t.text2, true, true));
            table->setItem(i, 5, makeItem(QStringLiteral("T0000001%1").arg(i), m_t.muted, true, true));
        }
        return table;
    }

    QWidget* buildPositionTable() {
        auto* table = makeTable(6, this);
        const QStringList headers = {QStringLiteral("合约"), QStringLiteral("方向"),
                                     QStringLiteral("数量"), QStringLiteral("均价"),
                                     QStringLiteral("浮盈"), QStringLiteral("保证金")};
        for (int i = 0; i < headers.size(); ++i) {
            table->setHorizontalHeaderItem(i, headerItem(headers.at(i), i >= 2));
        }
        table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
        for (int i = 0; i < 5; ++i) {
            table->horizontalHeader()->setSectionResizeMode(i, QHeaderView::Fixed);
            table->setColumnWidth(i, 96);
        }
        const struct {
            const char* code;
            const char* side;
            int lots;
            const char* avg;
            const char* pnl;
            bool up;
        } rows[] = {
            {"rb2610", "多", 3, "3472.0", "+720.0", true},
            {"cu2601", "空", 1, "75210", "+390.0", true},
            {"i2605", "多", 2, "809.0", "-700.0", false},
        };
        for (int i = 0; i < 3; ++i) {
            table->insertRow(i);
            table->setRowHeight(i, kRowHeight);
            table->setItem(i, 0, makeItem(QString::fromUtf8(rows[i].code), m_t.text, false, true));
            table->setItem(i, 1, makeItem(QString::fromUtf8(rows[i].side), m_t.text2, false, false));
            table->setItem(i, 2, makeItem(QString::number(rows[i].lots), m_t.text2, true, true));
            table->setItem(i, 3, makeItem(QString::fromUtf8(rows[i].avg), m_t.text2, true, true));
            table->setItem(i, 4,
                           makeItem(QString::fromUtf8(rows[i].pnl), rows[i].up ? m_t.up : m_t.down,
                                    true, true));
            table->setItem(i, 5, makeItem(QStringLiteral("¥41,664"), m_t.muted, true, true));
        }
        return table;
    }

    QWidget* buildLog() {
        auto* log = new QPlainTextEdit(this);
        log->setObjectName(QStringLiteral("log"));
        log->setReadOnly(true);
        const QStringList lines = {
            QStringLiteral("14:31:58.412  INFO   order  acc=0000000421 rb2610 买开 3 手 @3495.0 已提交"),
            QStringLiteral("14:31:58.690  INFO   trade  acc=0000000421 全部成交 3 手"),
            QStringLiteral("14:31:52.108  WARN   feed   i2605 行情延迟 420ms（阈值 300ms）"),
            QStringLiteral("14:30:41.003  INFO   order  acc=0000000419 i2605 买开 1 手 @811.5 挂单"),
            QStringLiteral("14:29:07.271  INFO   order  acc=0000000418 au2602 卖平 1 手 @619.0 已撤"),
        };
        log->setPlainText(lines.join(QLatin1Char('\n')));
        return log;
    }

    ThemeTokens m_t;
    QTabBar* m_tabs = nullptr;
    QStackedWidget* m_stack = nullptr;
};

// ---------------------------------------------------------------- 顶栏 / 状态栏

// 工作区切换按钮里的小箭头：改用资源图标 collapse（文档 §4.6 不用字形符号）。
class Chevron : public QLabel {
public:
    explicit Chevron(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QLabel(parent) {
        setFixedSize(12, 12);
        setPixmap(qft::ui::renderPixmap(QStringLiteral("collapse"), tokens.text2, 12,
                                        qApp->devicePixelRatio()));
        setAlignment(Qt::AlignCenter);
    }
};

class TopBar : public QWidget {
public:
    explicit TopBar(const ThemeTokens& tokens, QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("topBar"));
        setFixedHeight(44);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(12, 0, 12, 0);
        layout->setSpacing(10);

        auto* logo = makeLabel(QStringLiteral("q"), "section", this);
        logo->setObjectName(QStringLiteral("logo"));
        logo->setFixedSize(20, 20);
        logo->setAlignment(Qt::AlignCenter);

        auto* workspace = new QPushButton(this);
        workspace->setObjectName(QStringLiteral("ws"));
        workspace->setFixedSize(104, 28);
        workspace->setCursor(Qt::PointingHandCursor);
        auto* wsLayout = new QHBoxLayout(workspace);
        wsLayout->setContentsMargins(10, 0, 8, 0);
        wsLayout->setSpacing(8);
        auto* wsText = makeLabel(QStringLiteral("日内交易"), "text2", workspace);
        wsLayout->addWidget(wsText);
        wsLayout->addWidget(new Chevron(tokens, workspace));
        auto* menu = new QMenu(workspace);
        for (const QString& name : {QStringLiteral("日内交易"), QStringLiteral("研究"),
                                    QStringLiteral("回放")}) {
            QAction* action = menu->addAction(name);
            connect(action, &QAction::triggered, this, [wsText, name]() { wsText->setText(name); });
        }
        connect(workspace, &QPushButton::clicked, this, [workspace, menu]() {
            menu->exec(workspace->mapToGlobal(QPoint(0, workspace->height() + 2)));
        });

        auto* search = new QLineEdit(this);
        search->setObjectName(QStringLiteral("search"));
        search->setPlaceholderText(QStringLiteral("搜索合约 / 命令"));
        search->setFixedHeight(28);
        search->setFixedWidth(420);
        auto* searchIcon = new QAction(qft::ui::icon(QStringLiteral("search"), tokens.text2, 16),
                                       QString(), search);
        search->addAction(searchIcon, QLineEdit::LeadingPosition);
        auto* shortcut = makeLabel(QStringLiteral("Ctrl K"), "key", this);

        auto* connIcon = new QLabel(this);
        connIcon->setFixedSize(12, 12);
        connIcon->setPixmap(qft::ui::renderPixmap(QStringLiteral("connection"), tokens.down, 12,
                                                 qApp->devicePixelRatio()));
        auto* feedPill = new QLabel(QStringLiteral("CTP 已连接"), this);
        feedPill->setObjectName(QStringLiteral("pill"));
        feedPill->setFixedHeight(22);
        auto* latencyPill = new QLabel(QStringLiteral("行情 12ms"), this);
        latencyPill->setObjectName(QStringLiteral("pill"));
        latencyPill->setFixedHeight(22);
        auto* refreshBtn = new QToolButton(this);
        refreshBtn->setIcon(qft::ui::icon(QStringLiteral("refresh"), tokens.text2, 16));
        refreshBtn->setToolTip(QStringLiteral("刷新"));
        auto* settingsBtn = new QToolButton(this);
        settingsBtn->setIcon(qft::ui::icon(QStringLiteral("settings"), tokens.text2, 16));
        settingsBtn->setToolTip(QStringLiteral("设置"));
        for (QToolButton* btn : {refreshBtn, settingsBtn}) {
            btn->setFixedSize(24, 24);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setProperty("flat", true);  // 样式见 theme.cpp 的 QToolButton[flat="true"]
        }

        layout->addWidget(logo);
        layout->addSpacing(4);
        layout->addWidget(workspace);
        layout->addSpacing(16);
        layout->addWidget(search);
        layout->addSpacing(4);
        layout->addWidget(shortcut);
        layout->addStretch(1);
        layout->addWidget(connIcon);
        layout->addWidget(feedPill);
        layout->addWidget(latencyPill);
        layout->addSpacing(2);
        layout->addWidget(refreshBtn);
        layout->addWidget(settingsBtn);
    }

private:
};

class StatusBarWidget : public QWidget {
public:
    explicit StatusBarWidget(const ThemeTokens& tokens, QWidget* parent = nullptr)
        : QWidget(parent), m_t(tokens) {
        setObjectName(QStringLiteral("statusBar"));
        setFixedHeight(28);
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(12, 0, 12, 0);
        layout->setSpacing(14);
        // 状态色跟数值走：正常一律 muted，只在异常时 warn/danger（文档 §6.7）。
        const bool marketOk = true;
        const bool ctpOk = true;
        const int queueDepth = 0;
        const int gapCount = 0;
        layout->addWidget(stateIcon(marketOk ? QStringLiteral("success") : QStringLiteral("warning"),
                                    marketOk ? m_t.muted : m_t.warn));
        layout->addWidget(makeLabel(QStringLiteral("行情正常"), "hint", this));
        layout->addWidget(stateIcon(ctpOk ? QStringLiteral("connection") : QStringLiteral("failure"),
                                    ctpOk ? m_t.muted : m_t.danger));
        layout->addWidget(makeLabel(QStringLiteral("CTP 已连接"), "hint", this));
        layout->addWidget(stateIcon(queueDepth == 0 ? QStringLiteral("success") : QStringLiteral("warning"),
                                    queueDepth == 0 ? m_t.muted : m_t.warn));
        layout->addWidget(makeLabel(QStringLiteral("队列 %1").arg(queueDepth), "hint", this));
        layout->addWidget(stateIcon(gapCount == 0 ? QStringLiteral("success") : QStringLiteral("failure"),
                                    gapCount == 0 ? m_t.muted : m_t.danger));
        layout->addWidget(makeLabel(QStringLiteral("缺口 %1").arg(gapCount), "hint", this));
        layout->addWidget(stateIcon(QStringLiteral("success"), m_t.muted));
        layout->addWidget(makeLabel(QStringLiteral("录制中"), "hint", this));
        layout->addStretch(1);
        layout->addWidget(makeLabel(QStringLiteral("FPS 60"), "hint", this));
        layout->addWidget(makeLabel(QStringLiteral("内存 412 MB"), "hint", this));
        auto* clock = makeLabel(QStringLiteral("14:32:05.418"), "mono", this);
        clock->setFont(monoFont(10));
        layout->addWidget(clock);
    }

private:
    QLabel* stateIcon(const QString& name, const QColor& tint) {
        auto* label = new QLabel(this);
        label->setFixedSize(12, 12);
        label->setPixmap(qft::ui::renderPixmap(name, tint, 12, qApp->devicePixelRatio()));
        return label;
    }

    ThemeTokens m_t;
};

// ---------------------------------------------------------------- 主窗口

class ProtoWindow : public QMainWindow {
public:
    explicit ProtoWindow(const ThemeTokens& tokens) : m_t(tokens) {
        setWindowTitle(QStringLiteral("qfterm 原型"));
        auto* root = new QWidget(this);
        root->setObjectName(QStringLiteral("root"));
        setCentralWidget(root);

        auto* layout = new QVBoxLayout(root);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        m_topBar = new TopBar(tokens, root);

        auto* middle = new QWidget(root);
        auto* middleLayout = new QHBoxLayout(middle);
        middleLayout->setContentsMargins(0, 0, 0, 0);
        middleLayout->setSpacing(0);

        m_watch = new WatchlistPanel(tokens, middle);
        m_chart = new ChartWidget(tokens, middle);
        m_ticket = new OrderTicket(tokens, middle);
        middleLayout->addWidget(m_watch);
        middleLayout->addWidget(m_chart, 1);
        middleLayout->addWidget(m_ticket);

        m_dock = new BottomDock(tokens, root);
        m_status = new StatusBarWidget(tokens, root);

        layout->addWidget(m_topBar);
        layout->addWidget(middle, 1);
        layout->addWidget(m_dock);
        layout->addWidget(m_status);

        m_chart->setInstrument(instruments().first());
        m_ticket->setInstrument(instruments().first());
        m_watch->onChosen = [this](int index) {
            const QVector<Instrument> list = instruments();
            if (index < 0 || index >= list.size()) {
                return;
            }
            m_chart->setInstrument(list.at(index));
            m_ticket->setInstrument(list.at(index));
        };
    }

public:
    void debugChoose(int index) { m_watch->choose(index); }
    QString debugChartCode() const { return m_chart->instrumentCode(); }
    void debugTicket(int side, int offset, int qty) { m_ticket->debugSet(side, offset, qty); }
    QString debugTicketPrimary() const { return m_ticket->debugPrimaryText(); }

private:
    ThemeTokens m_t;
    TopBar* m_topBar = nullptr;
    WatchlistPanel* m_watch = nullptr;
    ChartWidget* m_chart = nullptr;
    OrderTicket* m_ticket = nullptr;
    BottomDock* m_dock = nullptr;
    StatusBarWidget* m_status = nullptr;
};

}  // namespace

int main(int argc, char* argv[]) {
    QString shotPath;
    bool selfTest = false;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QStringLiteral("--shot") && i + 1 < argc) {
            shotPath = QString::fromLocal8Bit(argv[i + 1]);
            ++i;
        } else if (arg == QStringLiteral("--selftest")) {
            selfTest = true;
        }
    }
    if (!shotPath.isEmpty()) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QApplication app(argc, argv);
    const ThemeTokens tokens = darkTheme();
    applyTheme(app, tokens);

    ProtoWindow window(tokens);
    window.resize(1440, 900);

    if (selfTest) {
        int failures = 0;
        const auto check = [&failures](bool condition, const char* what) {
            if (!condition) {
                ++failures;
                std::fprintf(stderr, "FAIL %s\n", what);
            } else {
                std::printf("PASS %s\n", what);
            }
        };
        check(window.debugTicketPrimary() == QStringLiteral("买入开仓 · 3 手"),
              "默认主按钮文案");
        window.debugChoose(2);
        check(window.debugChartCode() == QStringLiteral("au2602"), "自选点击切换图表合约");
        check(window.debugTicketPrimary() == QStringLiteral("买入开仓 · 3 手"),
              "切换合约后主按钮保持");
        window.debugTicket(1, 1, 5);
        check(window.debugTicketPrimary() == QStringLiteral("卖出平今 · 5 手"),
              "卖出/平今/5 手 联动主按钮");
        window.debugChoose(99);
        check(window.debugChartCode() == QStringLiteral("au2602"), "越界点击不改合约");

        // 图标自检：挡住"资源没打进 exe / currentColor 未替换 / 静默画黑"。
        const QStringList names = qft::ui::iconNames();
        check(names.size() == 12, "12 个语义名齐全");
        bool allLoaded = true;
        for (const QString& name : names) {
            if (qft::ui::renderPixmap(name, tokens.text2, 16, 1.0).isNull()) {
                std::fprintf(stderr, "FAIL icon load: %s\n", qPrintable(name));
                allLoaded = false;
            }
        }
        check(allLoaded, "12 个语义名全部能 load");

        // 资源目录 ↔ 登记表双向一致：新增 SVG 忘登记、删了资源忘改表都能挡住。
        QStringList onDisk = QDir(QStringLiteral(":/icons")).entryList(
            QStringList{QStringLiteral("*.svg")});
        for (QString& entry : onDisk) {
            entry.chop(4);  // 去掉 .svg
        }
        onDisk.sort();
        QStringList registered = names;
        registered.sort();
        if (onDisk != registered) {
            std::fprintf(stderr, "  resources=[%s] registered=[%s]\n",
                         qPrintable(onDisk.join(',')), qPrintable(registered.join(',')));
        }
        check(onDisk == registered, "资源目录 ↔ 登记表双向一致");

        const QPixmap tinted = qft::ui::renderPixmap(
            QStringLiteral("close"), QColor(QStringLiteral("#FF0000")), 16, 1.0);
        check(!tinted.isNull() && tinted.size() == QSize(16, 16), "16px 渲染非空且尺寸正确");
        const QImage tintedImage = tinted.toImage();
        bool hasInk = false;
        for (int yy = 0; yy < tintedImage.height() && !hasInk; ++yy) {
            for (int xx = 0; xx < tintedImage.width(); ++xx) {
                const QRgb pixel = tintedImage.pixel(xx, yy);
                if (qAlpha(pixel) > 0 && (qRed(pixel) + qGreen(pixel) + qBlue(pixel)) > 30) {
                    hasInk = true;
                    break;
                }
            }
        }
        check(hasInk, "16px 渲染不是全黑");
        // close 图标中心是两条线交叉点，tint 为纯红时该像素应明显偏红。
        const QColor center = QColor(tintedImage.pixel(8, 8));
        check(center.alpha() > 0 && center.red() > center.green() + 40 &&
                  center.red() > center.blue() + 40,
              "currentColor 替换生效（中心像素为 tint 红）");

        std::printf(failures == 0 ? "SELFTEST OK\n" : "SELFTEST FAILED\n");
        return failures == 0 ? 0 : 2;
    }

    window.show();

    if (!shotPath.isEmpty()) {
        QTimer::singleShot(600, &app, [&window, shotPath]() {
            const QPixmap pixmap = window.grab();
            pixmap.save(shotPath);
            QApplication::quit();
        });
    }
    return app.exec();
}
