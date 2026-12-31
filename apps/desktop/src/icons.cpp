#include "icons.hpp"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStringList>

namespace {

void draw_path(QPainter& p, const QString& d) {
  // 以 24×24 坐标描述，按需缩放。
  QPainterPath path;
  // 极简 SVG path 解析：支持 M/L/H/V/Z 与数字（图标内部使用，不引入外部依赖）。
  const QStringList tokens = d.split(' ', Qt::SkipEmptyParts);
  double cx = 0, cy = 0;
  QChar cmd;
  for (const QString& token : tokens) {
    if (token.size() == 1 && token[0].isLetter()) {
      cmd = token[0];
      if (cmd == 'Z') path.closeSubpath();
      continue;
    }
    QStringList parts = token.split(',', Qt::SkipEmptyParts);
    auto num = [&](int idx) { return idx < parts.size() ? parts[idx].toDouble() : 0.0; };
    if (cmd == 'M') {
      cx = num(0);
      cy = num(1);
      path.moveTo(cx, cy);
      cmd = 'L';
    } else if (cmd == 'L') {
      cx = num(0);
      cy = num(1);
      path.lineTo(cx, cy);
    } else if (cmd == 'H') {
      cx = num(0);
      path.lineTo(cx, cy);
    } else if (cmd == 'V') {
      cy = num(0);
      path.lineTo(cx, cy);
    } else if (cmd == 'C') {
      if (parts.size() >= 6) {
        path.cubicTo(num(0), num(1), num(2), num(3), num(4), num(5));
        cx = num(4);
        cy = num(5);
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
