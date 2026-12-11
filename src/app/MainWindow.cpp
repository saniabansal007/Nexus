#include "MainWindow.hpp"

#include <QLabel>

namespace forge::app {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FORGE"));
    resize(1024, 720);

    auto* placeholder = new QLabel(QStringLiteral("FORGE — Repository Skeleton"), this);
    placeholder->setAlignment(Qt::AlignCenter);
    setCentralWidget(placeholder);
}

} // namespace forge::app
