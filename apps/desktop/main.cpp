// M0 骨架：改这一行即可验证增量构建速度（scripts/verify-m0.ps1 会自动 touch 本文件）
#include <QApplication>
#include <QLabel>
#include <QMainWindow>

#include <qft/core/config.hpp>
#include <qft/core/log.hpp>
#include <qft/core/version.hpp>

#include <string>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);

    // 配置缺失时用默认值（M0 不阻止启动）；日志按配置初始化。
    const auto config_result = qft::core::load_config("config/config.toml");
    const qft::core::Config defaults{};
    const auto& config = config_result ? config_result.value() : defaults;
    qft::core::init_log(config.logging.dir, config.logging.level);
    qft::core::log_info(std::string{"qfterm "} + std::string{qft::core::kVersion} +
                        " started");

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("qfterm"));

    auto* label = new QLabel(QStringLiteral("qfterm ") +
                                 QString::fromUtf8(qft::core::kVersion.data(),
                                                   static_cast<qsizetype>(qft::core::kVersion.size())),
                             &window);
    label->setAlignment(Qt::AlignCenter);
    window.setCentralWidget(label);

    window.resize(640, 360);
    window.show();

    const int exit_code = app.exec();
    qft::core::shutdown_log();
    return exit_code;
}
