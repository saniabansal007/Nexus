#pragma once

#include <QMainWindow>

namespace forge::app {

/// Minimal top-level window for the FORGE desktop application.
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override = default;
};

} // namespace forge::app
