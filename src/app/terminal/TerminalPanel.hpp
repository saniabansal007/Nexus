#pragma once

#include <QWidget>
#include <filesystem>

class QTabWidget;

namespace forge::app::terminal {

class TerminalWidget;

/// Multi-tab container for interactive PTY terminal sessions.
class TerminalPanel final : public QWidget {
    Q_OBJECT

public:
    explicit TerminalPanel(QWidget* parent = nullptr);
    ~TerminalPanel() override = default;

    void setWorkingDirectory(const std::filesystem::path& workingDirectory);
    TerminalWidget* addTerminalTab();
    TerminalWidget* currentOrNewTerminal();
    void closeAllTerminals();

    [[nodiscard]] int tabCount() const;

private slots:
    void onTabCloseRequested(int index);

private:
    QTabWidget* tabs_{nullptr};
    std::filesystem::path workingDir_;
    int nextTabNumber_{1};
};

} // namespace forge::app::terminal
