#include <QApplication>
#include <QMetaType>
#include <QString>
#include <QTimer>

#include "main_window.hpp"

int main(int argc, char** argv) {
  qRegisterMetaType<QuoteEvent>("QuoteEvent");
  qRegisterMetaType<BarEvent>("BarEvent");

  QApplication app(argc, argv);
  app.setApplicationName("qft-desktop");
  app.setOrganizationName("qft");

  MainWindow window;
  window.show();

  // 开发自检：--screenshot <png> 在若干秒后抓取窗口并退出，用于无人工介入的界面验证。
  const QStringList args = app.arguments();
  const int shotIdx = args.indexOf("--screenshot");
  if (shotIdx >= 0 && shotIdx + 1 < args.size()) {
    const QString path = args[shotIdx + 1];
    int delay_ms = 9000;
    bool ok = false;
    const int env_delay = qEnvironmentVariableIntValue("QFT_SHOT_DELAY_MS", &ok);
    if (ok && env_delay > 0) delay_ms = env_delay;
    QTimer::singleShot(delay_ms, &app, [&window, &app, path] {
      window.grab().save(path);
      app.quit();
    });
  }
  return app.exec();
}
