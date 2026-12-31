#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QIcon>
#include <QMetaType>
#include <QString>
#include <QTimer>

#include "main_window.hpp"

namespace {

// 无论从快捷方式、资源管理器还是任意工作目录启动，都定位到仓库根（含 config/config.toml）。
QString locate_repo_root() {
  QDir dir(QCoreApplication::applicationDirPath());
  for (int i = 0; i < 6; ++i) {
    if (dir.exists("config/config.toml")) return dir.absolutePath();
    if (!dir.cdUp()) break;
  }
  return {};
}

}  // namespace

int main(int argc, char** argv) {
  qRegisterMetaType<QuoteEvent>("QuoteEvent");
  qRegisterMetaType<BarEvent>("BarEvent");
  qRegisterMetaType<HistoryEvent>("HistoryEvent");
  qRegisterMetaType<SettingsRequest>("SettingsRequest");

  QApplication app(argc, argv);
  app.setApplicationName("qft-desktop");
  app.setOrganizationName("qft");
  app.setWindowIcon(QIcon(":/icons/app.ico"));

  const QString repo_root = locate_repo_root();
  if (!repo_root.isEmpty() && !QDir::current().exists("config/config.toml")) {
    QDir::setCurrent(repo_root);
  }

  const QString data_root = repo_root.isEmpty() ? QStringLiteral("data")
                                                : QDir(repo_root).filePath("data");
  MainWindow window(data_root);
  window.show();

  // 开发自检：QFT_OPEN_PICKER=1 自动弹出合约选择器，配合 --screenshot 验证对话框。
  if (qEnvironmentVariableIsSet("QFT_OPEN_PICKER")) {
    QTimer::singleShot(1200, &window, [&window] { window.open_symbol_picker(); });
  }
  // 开发自检：QFT_OPEN_PROFILE=[overview|preferences|trading|storage|about] 打开个人中心。
  if (qEnvironmentVariableIsSet("QFT_OPEN_PROFILE")) {
    const QString tab = qEnvironmentVariable("QFT_OPEN_PROFILE");
    QTimer::singleShot(1200, &window, [&window, tab] {
      window.open_personal_center(tab.isEmpty() ? QStringLiteral("overview") : tab);
    });
  }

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
      QWidget* target = QApplication::activeWindow();
      if (target == nullptr || target == &window) {
        window.grab().save(path);
      } else {
        target->grab().save(path);
        target->close();
      }
      app.quit();
    });
  }
  return app.exec();
}
