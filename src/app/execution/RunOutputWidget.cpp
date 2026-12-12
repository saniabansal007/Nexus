#include "RunOutputWidget.hpp"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

namespace forge::app::execution {

RunOutputWidget::RunOutputWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(this);
    toolbar->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));
    auto* barLayout = new QHBoxLayout(toolbar);
    barLayout->setContentsMargins(8, 4, 8, 4);
    barLayout->setSpacing(6);

    argsInput_ = new QLineEdit(toolbar);
    argsInput_->setPlaceholderText(QStringLiteral("Program args..."));
    argsInput_->setMinimumWidth(130);

    stdinInput_ = new QLineEdit(toolbar);
    stdinInput_->setPlaceholderText(QStringLiteral("Type input & press Enter..."));
    stdinInput_->setMinimumWidth(160);

    sendStdinButton_ = new QPushButton(QStringLiteral("Send"), toolbar);
    sendStdinButton_->setFlat(true);
    sendStdinButton_->setEnabled(false);
    sendStdinButton_->setStyleSheet(QStringLiteral("padding: 2px 8px; color: #98c379;"));

    eofButton_ = new QPushButton(QStringLiteral("EOF"), toolbar);
    eofButton_->setFlat(true);
    eofButton_->setEnabled(false);
    eofButton_->setToolTip(QStringLiteral("Close stdin (send EOF)"));
    eofButton_->setStyleSheet(QStringLiteral("padding: 2px 8px; color: #e5c07b;"));

    runButton_ = new QPushButton(QStringLiteral("Run"), toolbar);
    runButton_->setFlat(true);
    runButton_->setStyleSheet(QStringLiteral("padding: 2px 10px; color: #61afef;"));

    stopButton_ = new QPushButton(QStringLiteral("Stop"), toolbar);
    stopButton_->setFlat(true);
    stopButton_->setEnabled(false);
    stopButton_->setStyleSheet(QStringLiteral("padding: 2px 10px; color: #e06c75;"));

    statusLabel_ = new QLabel(QStringLiteral("Run: Idle"), toolbar);
    statusLabel_->setStyleSheet(QStringLiteral("color: #9da5b4; border: none;"));

    barLayout->addWidget(argsInput_);
    barLayout->addWidget(stdinInput_);
    barLayout->addWidget(sendStdinButton_);
    barLayout->addWidget(eofButton_);
    barLayout->addWidget(runButton_);
    barLayout->addWidget(stopButton_);
    barLayout->addWidget(statusLabel_, 1);

    outputView_ = new QPlainTextEdit(this);
    outputView_->setReadOnly(true);
    outputView_->setMaximumBlockCount(5000);
    outputView_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    outputView_->setLineWrapMode(QPlainTextEdit::NoWrap);

    layout->addWidget(toolbar);
    layout->addWidget(outputView_, 1);

    connect(stdinInput_, &QLineEdit::returnPressed, this, &RunOutputWidget::onSendStdin);
    connect(sendStdinButton_, &QPushButton::clicked, this, &RunOutputWidget::onSendStdin);
    connect(eofButton_, &QPushButton::clicked, this, &RunOutputWidget::closeStdinRequested);
    connect(runButton_, &QPushButton::clicked, this, &RunOutputWidget::runRequested);
    connect(stopButton_, &QPushButton::clicked, this, &RunOutputWidget::stopRequested);
}

std::vector<std::string> RunOutputWidget::parsedArguments() const {
    std::vector<std::string> args;
    const QStringList parts =
        argsInput_->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    args.reserve(static_cast<std::size_t>(parts.size()));
    for (const QString& part : parts) {
        args.push_back(part.toStdString());
    }
    return args;
}

std::string RunOutputWidget::stdinText() const {
    const QString text = stdinInput_->text();
    if (text.isEmpty()) {
        return {};
    }
    return text.toStdString() + "\n";
}

void RunOutputWidget::setRunActive(bool active) {
    runActive_ = active;
    runButton_->setEnabled(!active);
    stopButton_->setEnabled(active);
    sendStdinButton_->setEnabled(active);
    eofButton_->setEnabled(active);
    if (active) {
        statusLabel_->setText(QStringLiteral("Running..."));
        stdinInput_->setFocus();
    }
}

void RunOutputWidget::onSendStdin() {
    if (!runActive_) {
        return;
    }
    const QString line = stdinInput_->text() + QLatin1Char('\n');
    stdinInput_->clear();
    appendStdout(QStringLiteral("> ") + line);
    emit sendStdinRequested(line);
}

void RunOutputWidget::clearOutput() {
    outputView_->clear();
}

void RunOutputWidget::appendStdout(const QString& text) {
    outputView_->moveCursor(QTextCursor::End);
    outputView_->insertPlainText(text);
    outputView_->ensureCursorVisible();
}

void RunOutputWidget::appendStderr(const QString& text) {
    outputView_->moveCursor(QTextCursor::End);
    outputView_->insertPlainText(QStringLiteral("[stderr] ") + text);
    outputView_->ensureCursorVisible();
}

void RunOutputWidget::showExecutionResult(const forge::execution::ExecutionResult& result) {
    setRunActive(false);
    const auto& es = result.metadata.exitStatus;
    if (result.stdoutTruncated || result.stderrTruncated) {
        appendStderr(QStringLiteral("[FORGE] Output truncated at capture limit.\n"));
    }
    statusLabel_->setText(
        QStringLiteral("Finished: %1 (exit %2, %3 ms)")
            .arg(QString::fromStdString(
                forge::execution::stateName(result.metadata.finalState)))
            .arg(es.exitCode)
            .arg(result.metadata.duration.count()));
}

QString RunOutputWidget::outputText() const {
    return outputView_->toPlainText();
}

QString RunOutputWidget::statusText() const {
    return statusLabel_->text();
}

void RunOutputWidget::submitStdinText(const QString& line) {
    if (!runActive_) {
        return;
    }
    stdinInput_->setText(line);
    onSendStdin();
}

} // namespace forge::app::execution
