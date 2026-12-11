#include "BuildOutputWidget.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace forge::app::execution {

BuildOutputWidget::BuildOutputWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(this);
    toolbar->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));
    auto* barLayout = new QHBoxLayout(toolbar);
    barLayout->setContentsMargins(8, 4, 8, 4);
    barLayout->setSpacing(8);

    toolchainCombo_ = new QComboBox(toolbar);
    toolchainCombo_->addItem(QStringLiteral("g++"),
                             static_cast<int>(forge::execution::CompilerToolchain::Gcc));
    toolchainCombo_->addItem(QStringLiteral("clang++"),
                             static_cast<int>(forge::execution::CompilerToolchain::Clang));

    stdCombo_ = new QComboBox(toolbar);
    stdCombo_->addItems(
        {QStringLiteral("c++17"), QStringLiteral("c++20"), QStringLiteral("c++23")});
    stdCombo_->setCurrentText(QStringLiteral("c++20"));

    debugCheck_ = new QCheckBox(QStringLiteral("Debug (-g)"), toolbar);
    debugCheck_->setChecked(true);

    buildButton_ = new QPushButton(QStringLiteral("Build"), toolbar);
    buildButton_->setFlat(true);
    buildButton_->setStyleSheet(QStringLiteral("padding: 2px 10px; color: #98c379;"));

    cancelButton_ = new QPushButton(QStringLiteral("Cancel"), toolbar);
    cancelButton_->setFlat(true);
    cancelButton_->setEnabled(false);
    cancelButton_->setStyleSheet(QStringLiteral("padding: 2px 10px; color: #e06c75;"));

    statusLabel_ = new QLabel(QStringLiteral("Build: Idle"), toolbar);
    statusLabel_->setStyleSheet(QStringLiteral("color: #9da5b4; border: none;"));

    barLayout->addWidget(toolchainCombo_);
    barLayout->addWidget(stdCombo_);
    barLayout->addWidget(debugCheck_);
    barLayout->addWidget(buildButton_);
    barLayout->addWidget(cancelButton_);
    barLayout->addWidget(statusLabel_, 1);

    outputView_ = new QPlainTextEdit(this);
    outputView_->setReadOnly(true);
    outputView_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    outputView_->setLineWrapMode(QPlainTextEdit::NoWrap);

    layout->addWidget(toolbar);
    layout->addWidget(outputView_, 1);

    connect(buildButton_, &QPushButton::clicked, this, &BuildOutputWidget::buildRequested);
    connect(cancelButton_, &QPushButton::clicked, this, &BuildOutputWidget::cancelRequested);
}

forge::execution::CompilerToolchain BuildOutputWidget::selectedToolchain() const {
    return static_cast<forge::execution::CompilerToolchain>(toolchainCombo_->currentData().toInt());
}

std::string BuildOutputWidget::selectedCppStandard() const {
    return stdCombo_->currentText().toStdString();
}

bool BuildOutputWidget::debugSymbolsEnabled() const {
    return debugCheck_->isChecked();
}

void BuildOutputWidget::setBuildActive(bool active) {
    buildButton_->setEnabled(!active);
    cancelButton_->setEnabled(active);
    if (active) {
        statusLabel_->setText(QStringLiteral("Building..."));
    }
}

void BuildOutputWidget::clearOutput() {
    outputView_->clear();
}

void BuildOutputWidget::appendOutput(const QString& text) {
    outputView_->moveCursor(QTextCursor::End);
    outputView_->insertPlainText(text);
    outputView_->ensureCursorVisible();
}

void BuildOutputWidget::showBuildResult(const forge::execution::BuildResult& result) {
    setBuildActive(false);

    if (result.metadata.finalState == forge::execution::JobState::Completed) {
        statusLabel_->setText(
            QStringLiteral("Build succeeded (%1 ms)").arg(result.metadata.duration.count()));
        appendOutput(QStringLiteral("\n[FORGE] Build succeeded: %1\n")
                         .arg(QString::fromStdString(result.outputBinary.string())));
    } else {
        statusLabel_->setText(
            QStringLiteral("Build %1 (exit %2, %3 diagnostic(s))")
                .arg(QString::fromStdString(
                    forge::execution::stateName(result.metadata.finalState)))
                .arg(result.metadata.exitStatus.exitCode)
                .arg(result.diagnostics.size()));
        if (!result.stderrText.empty() && outputView_->toPlainText().isEmpty()) {
            appendOutput(QString::fromStdString(result.stderrText));
        }
        appendOutput(QStringLiteral("\n[FORGE] Build finished with state %1\n")
                         .arg(QString::fromStdString(
                             forge::execution::stateName(result.metadata.finalState))));
    }
}

} // namespace forge::app::execution
