#pragma once

#include "terminal/PtySession.hpp"
#include "terminal/TerminalConfig.hpp"

#include <QColor>
#include <QFont>
#include <QWidget>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <vector>

struct VTerm;
struct VTermScreen;

class QComboBox;
class QLabel;
class QPushButton;

namespace forge::app::terminal {

struct ScrollbackCell {
    char32_t ch{U' '};
    QColor fg{0xdc, 0xe0, 0xe8};
    QColor bg{0x16, 0x18, 0x1c};
    std::uint8_t width{1};
    bool bold{false};
    bool italic{false};
    bool underline{false};
};

/// Interactive Linux PTY terminal panel rendered via libvterm.
class TerminalWidget final : public QWidget {
    Q_OBJECT

public:
    explicit TerminalWidget(QWidget* parent = nullptr);
    ~TerminalWidget() override;

    void startShell(const std::filesystem::path& workingDirectory = {},
                    const std::string& shellPath = {});
    void runSupervisedProgram(const std::filesystem::path& executable,
                              const std::vector<std::string>& args = {},
                              const std::filesystem::path& workingDirectory = {});
    void stopShell();
    void runCommand(const std::string& commandLine);
    void focusTerminal();

    [[nodiscard]] bool isShellRunning() const noexcept;
    [[nodiscard]] std::string selectedShell() const;
    [[nodiscard]] std::chrono::milliseconds selectedTimeout() const;

    static int onVTermMoveCursor(int row, int col, int visible, void* user);
    static int onVTermPushLine(int cols, const void* cellsPtr, void* user);

signals:
    void shellExited(const forge::terminal::PtyExitInfo& info);

private:
    class Canvas;

    void startSession(const forge::terminal::TerminalConfig& cfg, const QString& runningLabel);
    void handlePtyOutput(const QByteArray& bytes);
    void handlePtyExit(const forge::terminal::PtyExitInfo& info);
    void handleForegroundFinished(const forge::terminal::ForegroundJobResult& res);
    void handleResizeGrid(int cols, int rows);
    void sendRawInput(const char* bytes, std::size_t len);
    void sendVTermKey(int vtermKey, int vtermMod);

    static void onVTermOutput(const char* s, std::size_t len, void* user);

    forge::terminal::PtySession pty_;
    std::filesystem::path workingDir_;
    VTerm* vterm_{nullptr};
    VTermScreen* screen_{nullptr};

    Canvas* canvas_{nullptr};
    QLabel* statusLabel_{nullptr};
    QComboBox* shellSelector_{nullptr};
    QComboBox* timeoutSelector_{nullptr};
    QPushButton* stopButton_{nullptr};
    QPushButton* restartButton_{nullptr};
    std::chrono::steady_clock::time_point sessionStartedAt_{};

    std::deque<std::vector<ScrollbackCell>> scrollback_;
    int scrollOffset_{0};

    int cols_{80};
    int rows_{24};
    int cursorRow_{0};
    int cursorCol_{0};
    bool cursorVisible_{true};
};

} // namespace forge::app::terminal
