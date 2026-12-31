#include "icons.hpp"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStringList>

namespace {

// 自绘 SVG 风格路径：支持 M/L/H/V/C/Z 与多组坐标（空格或逗号分隔），
// 路径以 24×24 坐标书写，由调用方统一缩放。不引入 QtSvg 依赖。
void draw_path(QPainter& p, const QString& d) {
  QPainterPath path;
  const int n = d.size();
  int i = 0;
  auto skip_sep = [&] {
    while (i < n && (d[i].isSpace() || d[i] == ',')) ++i;
  };
  auto next_number = [&](double& out) -> bool {
    skip_sep();
    const int start = i;
    while (i < n &&
           (d[i].isDigit() || d[i] == '-' || d[i] == '+' || d[i] == '.' || d[i] == 'e' ||
            d[i] == 'E')) {
      ++i;
    }
    if (start == i) return false;
    bool ok = false;
    out = d.mid(start, i - start).toDouble(&ok);
    return ok;
  };
  const auto is_cmd = [&](int pos) {
    return pos < n && d[pos].isLetter() && d[pos] != 'e' && d[pos] != 'E';
  };

  char cmd = 0;
  double cx = 0.0, cy = 0.0, sx = 0.0, sy = 0.0;
  while (true) {
    skip_sep();
    if (i >= n) break;
    if (is_cmd(i)) {
      cmd = d[i].toLatin1();
      ++i;
      if (cmd == 'Z' || cmd == 'z') {
        path.closeSubpath();
        cx = sx;
        cy = sy;
        continue;
      }
    }
    switch (cmd) {
      case 'M': {
        double x = 0.0, y = 0.0;
        if (!next_number(x) || !next_number(y)) return;
        cx = sx = x;
        cy = sy = y;
        path.moveTo(cx, cy);
        cmd = 'L';  // 后续坐标对按 L 处理
        break;
      }
      case 'L': {
        double x = 0.0, y = 0.0;
        if (!next_number(x) || !next_number(y)) return;
        cx = x;
        cy = y;
        path.lineTo(cx, cy);
        break;
      }
      case 'H': {
        double x = 0.0;
        if (!next_number(x)) return;
        cx = x;
        path.lineTo(cx, cy);
        break;
      }
      case 'V': {
        double y = 0.0;
        if (!next_number(y)) return;
        cy = y;
        path.lineTo(cx, cy);
        break;
      }
      case 'C': {
        double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0, x = 0.0, y = 0.0;
        if (!next_number(x1) || !next_number(y1) || !next_number(x2) || !next_number(y2) ||
            !next_number(x) || !next_number(y)) {
          return;
        }
        path.cubicTo(x1, y1, x2, y2, x, y);
        cx = x;
        cy = y;
        break;
      }
      default: {
        // 未支持的指令：跳过该字母后继续，避免死循环。
        if (i < n && !is_cmd(i)) ++i;
        break;
      }
    }
  }
  p.drawPath(path);
}

// 每个图标由若干 24×24 路径组成。
QStringList icon_paths(const QString& name) {
  if (name == "play") {
    return {"M 7 4 L 7 20 L 20 12 Z"};
  }
  if (name == "stop") {
    return {"M 6 6 L 18 6 L 18 18 L 6 18 Z"};
  }
  if (name == "settings") {
    return {"M 4 7 L 20 7", "M 4 12 L 20 12", "M 4 17 L 20 17", "M 9 7 L 9 4",
            "M 15 12 L 15 9", "M 11 17 L 11 14"};
  }
  if (name == "camera") {
    return {"M 4 8 L 8 8 L 10 5 L 14 5 L 16 8 L 20 8 L 20 19 L 4 19 Z",
            "M 12 10 L 12 10.1", "M 9 14 L 15 14 L 12 17 Z"};
  }
  if (name == "search") {
    return {"M 11 4 L 15 4 L 18 7 L 18 11 L 15 14 L 11 14 L 8 11 L 8 7 L 11 4 Z",
            "M 14 14 L 20 20"};
  }
  if (name == "plus") {
    return {"M 12 5 L 12 19", "M 5 12 L 19 12"};
  }
  if (name == "trash") {
    return {"M 5 7 L 19 7", "M 9 7 L 9 4 L 15 4 L 15 7", "M 7 7 L 8 20 L 16 20 L 17 7"};
  }
  if (name == "sun") {
    return {"M 12 8 L 16 12 L 12 16 L 8 12 Z", "M 12 3 L 12 5", "M 12 19 L 12 21",
            "M 3 12 L 5 12", "M 19 12 L 21 12", "M 5.5 5.5 L 7 7", "M 17 17 L 18.5 18.5",
            "M 18.5 5.5 L 17 7", "M 7 17 L 5.5 18.5"};
  }
  if (name == "moon") {
    return {"M 16 4 L 19 7 L 19 13 L 15 18 L 10 18 L 5 13 L 5 8 L 8 4 L 13 4 Z"};
  }
  if (name == "copy") {
    return {"M 9 9 L 19 9 L 19 19 L 9 19 Z", "M 5 15 L 5 5 L 15 5"};
  }
  if (name == "refresh") {
    return {"M 20 12 L 20 18 L 14 18", "M 4 12 L 4 6 L 10 6", "M 18 7 L 10 5 L 6 9 L 6 15 L 10 19 L 16 17"};
  }
  if (name == "chart") {
    return {"M 4 20 L 4 4", "M 4 20 L 20 20", "M 8 15 L 8 10", "M 12 15 L 12 7 L 12 11",
            "M 16 15 L 16 9"};
  }
  if (name == "flask") {
    return {"M 9 4 L 15 4", "M 10 4 L 10 10 L 5 19 L 19 19 L 14 10 L 14 4"};
  }
  if (name == "record") {
    return {"M 8 12 L 16 12", "M 12 8 L 12 16", "M 4 12 L 6.5 12", "M 17.5 12 L 20 12"};
  }
  if (name == "command") {
    return {"M 8 4 L 16 4 L 20 8 L 20 16 L 16 20 L 8 20 L 4 16 L 4 8 Z",
            "M 9 9 L 15 9 L 15 15 L 9 15 Z"};
  }
  if (name == "add_symbol") {
    return {"M 5 5 L 15 5 L 15 13 L 5 13 Z", "M 18 12 L 18 20", "M 14 16 L 22 16"};
  }
  if (name == "home") {
    return {"M 3 10.5 L 12 3 L 21 10.5", "M 5 9.5 L 5 21 L 19 21 L 19 9.5", "M 9 21 L 9 15 L 15 15 L 15 21"};
  }
  if (name == "sliders") {
    return {"M 4 21 L 4 14", "M 4 10 L 4 3", "M 12 21 L 12 12", "M 12 8 L 12 3",
            "M 20 21 L 20 16", "M 20 12 L 20 3", "M 2 14 L 6 14", "M 10 8 L 14 8", "M 18 16 L 22 16"};
  }
  if (name == "database") {
    return {"M 12 8 L 20 12 L 12 16 L 4 12 Z", "M 4 5 L 4 12 C 4 13.7 7.6 15 12 15 C 16.4 15 20 13.7 20 12 L 20 5",
            "M 4 5 C 4 3.3 7.6 2 12 2 C 16.4 2 20 3.3 20 5 C 20 6.7 16.4 8 12 8 C 7.6 8 4 6.7 4 5 Z",
            "M 4 12 L 4 19 C 4 20.7 7.6 22 12 22 C 16.4 22 20 20.7 20 19 L 20 12"};
  }
  if (name == "info") {
    return {"M 12 8 L 16 12 L 12 16 L 8 12 Z", "M 12 11 L 12 16", "M 12 7.5 L 12 7.6"};
  }
  if (name == "shield") {
    return {"M 12 22 C 12 22 20 18.5 20 12 L 20 5 L 12 2 L 4 5 L 4 12 C 4 18.5 12 22 12 22 Z",
            "M 9 12 L 11 14 L 15 10"};
  }
  if (name == "back") {
    return {"M 19 12 L 5 12", "M 12 19 L 5 12 L 12 5"};
  }
  if (name == "edit") {
    return {"M 12 20 L 21 20", "M 16.5 3.5 L 20.5 7.5 L 8 20 L 4 21 L 5 17 Z"};
  }
  if (name == "folder") {
    return {"M 3 7 L 3 5 L 9 5 L 11 7 L 21 7 L 21 19 L 3 19 Z"};
  }
  if (name == "download") {
    return {"M 12 3 L 12 15", "M 7 11 L 12 16 L 17 11", "M 4 21 L 20 21"};
  }
  if (name == "upload") {
    return {"M 12 17 L 12 5", "M 7 9 L 12 4 L 17 9", "M 4 21 L 20 21"};
  }
  if (name == "save") {
    return {"M 5 3 L 16 3 L 20 7 L 20 21 L 5 21 Z", "M 7 3 L 7 9 L 15 9 L 15 3", "M 7 21 L 7 14 L 17 14 L 17 21"};
  }
  if (name == "warn") {
    return {"M 12 3 L 2 21 L 22 21 Z", "M 12 9 L 12 14", "M 12 17 L 12 17.1"};
  }
  if (name == "check") {
    return {"M 4 12 L 9 17 L 20 6"};
  }
  if (name == "user") {
    return {"M 12 11 L 17 15 L 12 19 L 7 15 Z", "M 4 21 L 4 19 C 4 17 8 16 12 16 C 16 16 20 17 20 19 L 20 21"};
  }
  if (name == "candles") {
    return {"M 8 3 L 8 6", "M 8 18 L 8 21", "M 16 8 L 16 10", "M 16 16 L 16 19",
            "M 6 6 L 10 6 L 10 18 L 6 18 Z", "M 14 10 L 18 10 L 18 16 L 14 16 Z"};
  }
  return {"M 5 12 L 19 12"};
}

}  // namespace

QIcon make_line_icon(const QString& name, const QColor& color, int size) {
  static QHash<QString, QIcon> cache;
  const QString key = name + "|" + color.name() + "|" + QString::number(size);
  const auto it = cache.find(key);
  if (it != cache.end()) return it.value();

  QIcon icon;
  const qreal dpr = 2.0;  // 2x 位图按 DPR 缓存，Qt 会自动再缩放适配 100%–200%。
  QPixmap pm(static_cast<int>(size * dpr), static_cast<int>(size * dpr));
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(size / 24.0, size / 24.0);
  p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  for (const QString& d : icon_paths(name)) {
    draw_path(p, d);
  }
  p.end();
  icon.addPixmap(pm);
  cache.insert(key, icon);
  return icon;
}
