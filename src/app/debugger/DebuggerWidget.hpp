#pragma once

#include "debugger/DebuggerTypes.hpp"

#include <QWidget>
#include <vector>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace forge::app::debugger {

/// Debugger bottom-panel widget showing debug controls, call stack, locals,
/// selected variable/expression evaluator, breakpoints, errors, and GDB/MI log.
class DebuggerWidget final : public QWidget {
    Q_OBJECT

public:
    explicit DebuggerWidget(QWidget* parent = nullptr);
    ~DebuggerWidget() override = default;

    void setState(forge::debugger::DebuggerState state);
    void setLocation(const forge::debugger::DebugFrameLocation& location);
    void setCallStack(const std::vector<forge::debugger::StackFrame>& frames);
    void setLocals(const std::vector<forge::debugger::VariableEntry>& locals);
    void setExpressionResult(const QString& expression,
                             const forge::debugger::VariableEntry& result);
    void setBreakpoints(const std::vector<forge::debugger::BreakpointInfo>& breakpoints);
    void setErrorBanner(const QString& errorText);
    void clearErrorBanner();
    void appendLog(const QString& text, bool isError = false);
    void clearLog();
    void submitExpression(const QString& expression);

    [[nodiscard]] QString logText() const;
    [[nodiscard]] QString stateText() const;
    [[nodiscard]] QString locationText() const;
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] QString selectedValueText() const;
    [[nodiscard]] int breakpointCount() const;
    [[nodiscard]] int callStackCount() const;
    [[nodiscard]] int localsCount() const;
    [[nodiscard]] QString frameFunctionAt(int row) const;
    [[nodiscard]] QString localValueFor(const QString& name) const;
    [[nodiscard]] int selectedFrameLevel() const noexcept;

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
    void frameSelected(int level, const QString& filePath, quint32 line);
    void evaluateExpressionRequested(const QString& expression, int frameLevel);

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
    QLabel* errorLabel_{nullptr};

    QTableWidget* callStackTable_{nullptr};
    QTableWidget* localsTable_{nullptr};
    QLineEdit* exprInput_{nullptr};
    QPushButton* evalBtn_{nullptr};
    QLabel* selectedValueLabel_{nullptr};
    QTableWidget* breakpointsTable_{nullptr};
    QPlainTextEdit* logView_{nullptr};

    int selectedFrameLevel_{0};
};

} // namespace forge::app::debugger
