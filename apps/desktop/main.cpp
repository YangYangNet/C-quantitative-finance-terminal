// M0 骨架：改这一行即可验证增量构建速度（scripts/verify-m0.ps1 会自动 touch 本文件）
#include <QApplication>
#include <QLabel>
#include <QMainWindow>

#ifndef QFT_VERSION
#define QFT_VERSION "0.1.0-m0"
#endif

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("qfterm"));

    auto* label = new QLabel(QStringLiteral("qfterm ") + QStringLiteral(QFT_VERSION), &window);
    label->setAlignment(Qt::AlignCenter);
    window.setCentralWidget(label);

    window.resize(640, 360);
    window.show();

    return app.exec();
}
