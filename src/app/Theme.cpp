#include "Theme.hpp"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyleFactory>

namespace forge::app {

void applyDarkTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    QPalette palette;
    palette.setColor(QPalette::Window, QColor(0x1e, 0x20, 0x24));
    palette.setColor(QPalette::WindowText, QColor(0xdc, 0xe0, 0xe8));
    palette.setColor(QPalette::Base, QColor(0x16, 0x18, 0x1c));
    palette.setColor(QPalette::AlternateBase, QColor(0x23, 0x26, 0x2b));
    palette.setColor(QPalette::ToolTipBase, QColor(0x28, 0x2c, 0x34));
    palette.setColor(QPalette::ToolTipText, QColor(0xdc, 0xe0, 0xe8));
    palette.setColor(QPalette::Text, QColor(0xdc, 0xe0, 0xe8));
    palette.setColor(QPalette::Button, QColor(0x27, 0x2a, 0x30));
    palette.setColor(QPalette::ButtonText, QColor(0xdc, 0xe0, 0xe8));
    palette.setColor(QPalette::BrightText, QColor(0xff, 0xff, 0xff));
    palette.setColor(QPalette::Link, QColor(0x61, 0xaf, 0xef));
    palette.setColor(QPalette::Highlight, QColor(0x2f, 0x5d, 0x8a));
    palette.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(0x6c, 0x73, 0x80));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x6c, 0x73, 0x80));
    app.setPalette(palette);

    app.setStyleSheet(QStringLiteral(R"(
        QMainWindow::separator {
            background: #2c313a;
            width: 1px;
            height: 1px;
        }
        QMenuBar {
            background-color: #1b1d21;
            border-bottom: 1px solid #2c313a;
            padding: 2px;
        }
        QMenuBar::item:selected {
            background-color: #2c313a;
        }
        QToolBar {
            background-color: #1e2024;
            border-bottom: 1px solid #2c313a;
            spacing: 6px;
            padding: 4px 8px;
        }
        QDockWidget::title {
            background-color: #1b1d21;
            padding: 6px 8px;
            border-bottom: 1px solid #2c313a;
            font-weight: 600;
        }
        QTabWidget::pane {
            border: 1px solid #2c313a;
            background-color: #16181c;
        }
        QTabBar::tab {
            background-color: #1e2024;
            color: #9da5b4;
            padding: 6px 14px;
            border: 1px solid #2c313a;
            border-bottom: none;
        }
        QTabBar::tab:selected {
            background-color: #16181c;
            color: #dce0e8;
            border-top: 2px solid #61afef;
        }
        QTreeView {
            background-color: #16181c;
            border: none;
        }
        QPlainTextEdit {
            background-color: #16181c;
            color: #dce0e8;
            border: none;
            selection-background-color: #2f5d8a;
        }
        QStatusBar {
            background-color: #1b1d21;
            border-top: 1px solid #2c313a;
            color: #9da5b4;
        }
    )"));
}

} // namespace forge::app
