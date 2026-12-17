#pragma once

#include "debugger/DebuggerTypes.hpp"

#include <QWidget>
#include <vector>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace forge::app::debugger {

/// Debugger bottom-panel widget showing debug controls, breakpoints, location, and GDB/MI log.
class DebuggerWidget final : public QWidget {
    Q_OBJECT

public:
    explicit DebuggerWidget(QWidget* parent = nullptr);
    ~DebuggerWidget() override = default;

    void setState(forge::debugger::DebuggerState state);
    void setLocation(const forge::debugger::DebugFrameLocation& location);
    void setBreakpoints(const std::vector<forge::debugger::BreakpointInfo>& breakpoints);
    void appendLog(const QString& text, bool isError = false);
    void clearLog();

    [[nodiscard]] QString logText() const;
    [[nodiscard]] int breakpointCount() const;

signals:
    void startDebugRequested();
    void continueRequested();
    void pauseRequested();
    void stepOverRequested();
    void stepIntoRequested();
    void stepOutRequested();
    void stopRequested();
    void toggleBreakpointRequested();
    void removeBreakpointRequested(const QString& filePath, quint32 line);
    void breakpointActivated(const QString& filePath, quint32 line);

private:
    QPushButton* startBtn_{nullptr};
    QPushButton* continueBtn_{nullptr};
    QPushButton* pauseBtn_{nullptr};
    QPushButton* stepOverBtn_{nullptr};
    QPushButton* stepIntoBtn_{nullptr};
    QPushButton* stepOutBtn_{nullptr};
    QPushButton* stopBtn_{nullptr};
    QPushButton* toggleBpBtn_{nullptr};

    QLabel* statusLabel_{nullptr};
    QLabel* locationLabel_{nullptr};
    QTableWidget* breakpointsTable_{nullptr};
    QPlainTextEdit* logView_{nullptr};
};

} // namespace forge::app::debugger
