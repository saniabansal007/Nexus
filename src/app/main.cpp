#include "MainWindow.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("FORGE"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    forge::app::MainWindow window;
    window.show();

    return app.exec();
}
