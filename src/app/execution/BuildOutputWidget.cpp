#include "BuildOutputWidget.hpp"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace forge::app::execution {

namespace {

QString severityLabel(forge::execution::DiagnosticSeverity sev) {
    switch (sev) {
    case forge::execution::DiagnosticSeverity::Note:
        return QStringLiteral("Note");
    case forge::execution::DiagnosticSeverity::Warning:
        return QStringLiteral("Warning");
    case forge::execution::DiagnosticSeverity::Error:
        return QStringLiteral("Error");
    case forge::execution::DiagnosticSeverity::FatalError:
        return QStringLiteral("Fatal");
    }
    return QStringLiteral("Error");
}

QColor severityColor(forge::execution::DiagnosticSeverity sev) {
    switch (sev) {
    case forge::execution::DiagnosticSeverity::Note:
        return QColor(0x61, 0xaf, 0xef);
    case forge::execution::DiagnosticSeverity::Warning:
        return QColor(0xe5, 0xc0, 0x7b);
    case forge::execution::DiagnosticSeverity::Error:
    case forge::execution::DiagnosticSeverity::FatalError:
        return QColor(0xe0, 0x6c, 0x75);
    }
    return QColor(0xe0, 0x6c, 0x75);
}

} // namespace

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

    cancelButton_ = new QPushButton(QStringLiteral("Stop"), toolbar);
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

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    outputView_ = new QPlainTextEdit(splitter);
    outputView_->setReadOnly(true);
    outputView_->setMaximumBlockCount(5000);
    outputView_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    outputView_->setLineWrapMode(QPlainTextEdit::NoWrap);

    diagnosticsTree_ = new QTreeWidget(splitter);
    diagnosticsTree_->setHeaderLabels(
        {QStringLiteral("Severity"), QStringLiteral("Location"), QStringLiteral("Message")});
    diagnosticsTree_->setRootIsDecorated(false);
    diagnosticsTree_->setAlternatingRowColors(false);
    diagnosticsTree_->header()->setStretchLastSection(true);
    diagnosticsTree_->setColumnWidth(0, 75);
    diagnosticsTree_->setColumnWidth(1, 160);

    splitter->addWidget(outputView_);
    splitter->addWidget(diagnosticsTree_);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);

    layout->addWidget(toolbar);
    layout->addWidget(splitter, 1);

    connect(buildButton_, &QPushButton::clicked, this, &BuildOutputWidget::buildRequested);
    connect(cancelButton_, &QPushButton::clicked, this, &BuildOutputWidget::cancelRequested);
    connect(diagnosticsTree_, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem* item, int /*col*/) {
                if (item == nullptr) {
                    return;
                }
                const QString file = item->data(0, Qt::UserRole).toString();
                const int line = item->data(1, Qt::UserRole).toInt();
                const int col = item->data(2, Qt::UserRole).toInt();
                if (!file.isEmpty() && line > 0) {
                    emit diagnosticActivated(file, line, col);
                }
            });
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
    diagnosticsTree_->clear();
}

void BuildOutputWidget::appendOutput(const QString& text) {
    outputView_->moveCursor(QTextCursor::End);
    outputView_->insertPlainText(text);
    outputView_->ensureCursorVisible();
}

void BuildOutputWidget::populateDiagnostics(
    const std::vector<forge::execution::CompilerDiagnostic>& diagnostics) {
    diagnosticsTree_->clear();
    for (const auto& d : diagnostics) {
        const QString file = QString::fromStdString(d.file.string());
        const QString loc = QStringLiteral("%1:%2:%3").arg(file).arg(d.line).arg(d.column);
        auto* item = new QTreeWidgetItem(
            diagnosticsTree_,
            {severityLabel(d.severity), loc, QString::fromStdString(d.message)});
        item->setForeground(0, severityColor(d.severity));
        item->setData(0, Qt::UserRole, file);
        item->setData(1, Qt::UserRole, static_cast<int>(d.line));
        item->setData(2, Qt::UserRole, static_cast<int>(d.column));
    }
}

void BuildOutputWidget::showBuildResult(const forge::execution::BuildResult& result) {
    setBuildActive(false);
    populateDiagnostics(result.diagnostics);

    if (result.metadata.finalState == forge::execution::JobState::Completed) {
        statusLabel_->setText(
            QStringLiteral("Build succeeded (exit 0, %1 ms)")
                .arg(result.metadata.duration.count()));
        appendOutput(QStringLiteral("\n[FORGE] Build succeeded: %1\n")
                         .arg(QString::fromStdString(result.outputBinary.string())));
    } else {
        statusLabel_->setText(
            QStringLiteral("Build %1 (exit %2, %3 ms, %4 diagnostic(s))")
                .arg(QString::fromStdString(
                    forge::execution::stateName(result.metadata.finalState)))
                .arg(result.metadata.exitStatus.exitCode)
                .arg(result.metadata.duration.count())
                .arg(result.diagnostics.size()));
        if (!result.stderrText.empty() && outputView_->toPlainText().isEmpty()) {
            appendOutput(QString::fromStdString(result.stderrText));
        }
        appendOutput(QStringLiteral("\n[FORGE] Build finished: %1\n")
                         .arg(QString::fromStdString(
                             forge::execution::stateName(result.metadata.finalState))));
    }
}

int BuildOutputWidget::diagnosticCount() const {
    return diagnosticsTree_->topLevelItemCount();
}

QString BuildOutputWidget::outputText() const {
    return outputView_->toPlainText();
}

QString BuildOutputWidget::statusText() const {
    return statusLabel_->text();
}

} // namespace forge::app::execution
