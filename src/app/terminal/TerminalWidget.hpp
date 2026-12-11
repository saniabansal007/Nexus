#pragma once

#include "terminal/PtySession.hpp"
#include "terminal/TerminalConfig.hpp"

#include <QFont>
#include <QWidget>
#include <filesystem>

struct VTerm;
struct VTermScreen;

class QLabel;
class QPushButton;

namespace forge::app::terminal {

/// Interactive Linux PTY terminal panel rendered via libvterm.
class TerminalWidget final : public QWidget {
    Q_OBJECT

public:
    explicit TerminalWidget(QWidget* parent = nullptr);
    ~TerminalWidget() override;

    void startShell(const std::filesystem::path& workingDirectory = {});
    void stopShell();

    [[nodiscard]] bool isShellRunning() const noexcept;
    static int onVTermMoveCursor(int row, int col, int visible, void* user);

signals:
    void shellExited(int exitCode, int termSignal);

private:
    class Canvas;

    void handlePtyOutput(const QByteArray& bytes);
    void handlePtyExit(int exitCode, int termSignal);
    void handleResizeGrid(int cols, int rows);
    void sendRawInput(const char* data, std::size_t len);
    void sendVTermKey(int vtermKey, int vtermMod);
    void sendVTermChar(uint32_t codepoint, int vtermMod);

    static void onVTermOutput(const char* s, std::size_t len, void* user);

    forge::terminal::PtySession pty_;
    std::filesystem::path workingDir_;
    VTerm* vterm_{nullptr};
    VTermScreen* screen_{nullptr};

    Canvas* canvas_{nullptr};
    QLabel* statusLabel_{nullptr};
    QPushButton* restartButton_{nullptr};

    int cols_{80};
    int rows_{24};
    int cursorRow_{0};
    int cursorCol_{0};
    bool cursorVisible_{true};
};

} // namespace forge::app::terminal
