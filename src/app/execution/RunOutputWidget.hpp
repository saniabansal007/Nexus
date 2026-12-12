#pragma once

#include "execution/ExecutionTypes.hpp"

#include <QWidget>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace forge::app::execution {

/// Bottom-panel Run Output view for program arguments, interactive stdin, and live stdout/stderr.
class RunOutputWidget final : public QWidget {
    Q_OBJECT

public:
    explicit RunOutputWidget(QWidget* parent = nullptr);
    ~RunOutputWidget() override = default;

    [[nodiscard]] std::vector<std::string> parsedArguments() const;
    [[nodiscard]] std::string stdinText() const;

    void setRunActive(bool active);
    void clearOutput();
    void appendStdout(const QString& text);
    void appendStderr(const QString& text);
    void showExecutionResult(const forge::execution::ExecutionResult& result);

    [[nodiscard]] QString outputText() const;
    [[nodiscard]] QString statusText() const;
    void submitStdinText(const QString& line);

signals:
    void runRequested();
    void stopRequested();
    void sendStdinRequested(const QString& text);
    void closeStdinRequested();

private:
    void onSendStdin();

    bool runActive_{false};
    QLineEdit* argsInput_{nullptr};
    QLineEdit* stdinInput_{nullptr};
    QPushButton* sendStdinButton_{nullptr};
    QPushButton* eofButton_{nullptr};
    QPushButton* runButton_{nullptr};
    QPushButton* stopButton_{nullptr};
    QLabel* statusLabel_{nullptr};
    QPlainTextEdit* outputView_{nullptr};
};

} // namespace forge::app::execution
