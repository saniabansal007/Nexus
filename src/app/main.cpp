#include "MainWindow.hpp"
#include "Theme.hpp"
#include "workspace/WorkspaceInfo.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("FORGE"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    forge::app::applyDarkTheme(app);

    forge::app::MainWindow window;
    if (argc > 1) {
        window.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(argv[1]));
    }
    window.show();

    return app.exec();
}
