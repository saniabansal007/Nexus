#include "CollabPanelWidget.hpp"

#include <QColor>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace forge::app::collab {

CollabPanelWidget::CollabPanelWidget(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    membersTable_ = new QTableWidget(0, 5, splitter);
    membersTable_->setHorizontalHeaderLabels(
        {QStringLiteral("Collaborator"), QStringLiteral("Role"), QStringLiteral("Status"),
         QStringLiteral("Active File"), QStringLiteral("Cursor / Selection")});
    membersTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    membersTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    membersTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    membersTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    membersTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    membersTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    membersTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    membersTable_->verticalHeader()->setVisible(false);
    membersTable_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; border: 1px solid #2c313a;"));
    splitter->addWidget(membersTable_);

    auto* rightTabs = new QTabWidget(splitter);

    logView_ = new QPlainTextEdit(rightTabs);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(1000);
    logView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    rightTabs->addTab(logView_, QStringLiteral("Sync Log"));

    auto* sharedExecPane = new QWidget(rightTabs);
    auto* sharedLayout = new QVBoxLayout(sharedExecPane);
    sharedLayout->setContentsMargins(4, 4, 4, 4);
    sharedLayout->setSpacing(4);

    auto* execBar = new QHBoxLayout();
    sharedRunBtn_ = new QPushButton(QStringLiteral("Run Shared"), sharedExecPane);
    sharedCancelBtn_ = new QPushButton(QStringLiteral("Cancel"), sharedExecPane);
    sharedCancelBtn_->setEnabled(false);
    sharedPolicyLabel_ = new QLabel(
        QStringLiteral("Policy: 1 active run/workspace (forge-execd sandbox)"),
        sharedExecPane);
    sharedPolicyLabel_->setStyleSheet(QStringLiteral("color: #7f848e;"));

    execBar->addWidget(sharedRunBtn_);
    execBar->addWidget(sharedCancelBtn_);
    execBar->addWidget(sharedPolicyLabel_, 1);
    sharedLayout->addLayout(execBar);

    sharedExecStatusLabel_ = new QLabel(QStringLiteral("Shared Run: Idle"), sharedExecPane);
    sharedExecStatusLabel_->setStyleSheet(QStringLiteral("color: #e5c07b; font-weight: 600;"));
    sharedLayout->addWidget(sharedExecStatusLabel_);

    sharedExecOutputView_ = new QPlainTextEdit(sharedExecPane);
    sharedExecOutputView_->setReadOnly(true);
    sharedExecOutputView_->setMaximumBlockCount(2000);
    sharedExecOutputView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    sharedLayout->addWidget(sharedExecOutputView_, 1);

    rightTabs->addTab(sharedExecPane, QStringLiteral("Shared Run"));

    auto* sharedDebugPane = new QWidget(rightTabs);
    auto* debugLayout = new QVBoxLayout(sharedDebugPane);
    debugLayout->setContentsMargins(4, 4, 4, 4);
    debugLayout->setSpacing(4);

    auto* debugBar = new QHBoxLayout();
    sharedDebugStartBtn_ = new QPushButton(QStringLiteral("Debug Shared"), sharedDebugPane);
    sharedDebugStopBtn_ = new QPushButton(QStringLiteral("Stop"), sharedDebugPane);
    sharedDebugContinueBtn_ = new QPushButton(QStringLiteral("Continue"), sharedDebugPane);
    sharedDebugPauseBtn_ = new QPushButton(QStringLiteral("Pause"), sharedDebugPane);
    sharedDebugStepOverBtn_ = new QPushButton(QStringLiteral("Step Over"), sharedDebugPane);
    sharedDebugStepIntoBtn_ = new QPushButton(QStringLiteral("Step Into"), sharedDebugPane);
    sharedDebugStepOutBtn_ = new QPushButton(QStringLiteral("Step Out"), sharedDebugPane);
    debugBar->addWidget(sharedDebugStartBtn_);
    debugBar->addWidget(sharedDebugStopBtn_);
    debugBar->addWidget(sharedDebugContinueBtn_);
    debugBar->addWidget(sharedDebugPauseBtn_);
    debugBar->addWidget(sharedDebugStepOverBtn_);
    debugBar->addWidget(sharedDebugStepIntoBtn_);
    debugBar->addWidget(sharedDebugStepOutBtn_);
    debugBar->addStretch(1);
    debugLayout->addLayout(debugBar);

    auto* transferBar = new QHBoxLayout();
    sharedDebugTransferCombo_ = new QComboBox(sharedDebugPane);
    sharedDebugTransferBtn_ = new QPushButton(QStringLiteral("Transfer Control"), sharedDebugPane);
    auto* debugPolicyLabel = new QLabel(
        QStringLiteral("Policy: 1 active controller (forge-debugd sandbox)"), sharedDebugPane);
    debugPolicyLabel->setStyleSheet(QStringLiteral("color: #7f848e;"));
    transferBar->addWidget(new QLabel(QStringLiteral("Controller:"), sharedDebugPane));
    transferBar->addWidget(sharedDebugTransferCombo_);
    transferBar->addWidget(sharedDebugTransferBtn_);
    transferBar->addWidget(debugPolicyLabel, 1);
    debugLayout->addLayout(transferBar);

    sharedDebugStatusLabel_ = new QLabel(QStringLiteral("Shared Debug: Idle"), sharedDebugPane);
    sharedDebugStatusLabel_->setStyleSheet(QStringLiteral("color: #61afef; font-weight: 600;"));
    debugLayout->addWidget(sharedDebugStatusLabel_);

    sharedDebugStateView_ = new QPlainTextEdit(sharedDebugPane);
    sharedDebugStateView_->setReadOnly(true);
    sharedDebugStateView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    debugLayout->addWidget(sharedDebugStateView_, 1);

    rightTabs->addTab(sharedDebugPane, QStringLiteral("Shared Debug"));

    splitter->addWidget(rightTabs);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 3);

    root->addWidget(splitter, 1);

    connect(sharedRunBtn_, &QPushButton::clicked, this, &CollabPanelWidget::sharedRunRequested);
    connect(sharedCancelBtn_, &QPushButton::clicked, this,
            &CollabPanelWidget::sharedCancelRequested);
    connect(sharedDebugStartBtn_, &QPushButton::clicked, this,
            &CollabPanelWidget::sharedDebugStartRequested);
    connect(sharedDebugStopBtn_, &QPushButton::clicked, this,
            &CollabPanelWidget::sharedDebugStopRequested);
    connect(sharedDebugContinueBtn_, &QPushButton::clicked, this,
            [this]() { emit sharedDebugActionRequested(QStringLiteral("continue")); });
    connect(sharedDebugPauseBtn_, &QPushButton::clicked, this,
            [this]() { emit sharedDebugActionRequested(QStringLiteral("pause")); });
    connect(sharedDebugStepOverBtn_, &QPushButton::clicked, this,
            [this]() { emit sharedDebugActionRequested(QStringLiteral("step_over")); });
    connect(sharedDebugStepIntoBtn_, &QPushButton::clicked, this,
            [this]() { emit sharedDebugActionRequested(QStringLiteral("step_into")); });
    connect(sharedDebugStepOutBtn_, &QPushButton::clicked, this,
            [this]() { emit sharedDebugActionRequested(QStringLiteral("step_out")); });
    connect(sharedDebugTransferBtn_, &QPushButton::clicked, this, [this]() {
        const QString targetId = sharedDebugTransferCombo_->currentData().toString();
        if (!targetId.isEmpty()) {
            emit sharedDebugTransferRequested(targetId);
        }
    });
}

void CollabPanelWidget::setMembers(const std::vector<forge::collab::CollabUser>& members) {
    members_ = members;
    rebuildTable();
}

void CollabPanelWidget::updatePresence(const forge::collab::CursorPresence& presence) {
    presencesByUserId_.insert(QString::fromStdString(presence.userId), presence);
    rebuildTable();
}

void CollabPanelWidget::appendLog(const QString& text, bool isError) {
    if (text.trimmed().isEmpty()) {
        return;
    }
    logView_->appendPlainText(
        isError ? QStringLiteral("[conflict/error] ") + text.trimmed() : text.trimmed());
}

void CollabPanelWidget::setSharedExecutionState(
    const forge::collab::SharedExecutionStatus& status, bool finished) {
    QString text = QStringLiteral("Job #%1 | Initiator: %2 | State: %3 | %4")
                       .arg(status.jobId)
                       .arg(QString::fromStdString(status.initiatorName))
                       .arg(QString::fromStdString(status.state))
                       .arg(QString::fromStdString(status.sourcePath));
    if (finished && !status.summary.empty()) {
        text += QStringLiteral(" (%1)").arg(QString::fromStdString(status.summary));
    }
    sharedExecStatusLabel_->setText(text);
    sharedRunBtn_->setEnabled(finished);
    sharedCancelBtn_->setEnabled(!finished);
}

void CollabPanelWidget::appendSharedExecutionOutput(const QString& stream,
                                                    const QString& chunk) {
    if (chunk.isEmpty()) {
        return;
    }
    sharedExecOutputView_->appendPlainText(
        QStringLiteral("[%1] %2").arg(stream, chunk.trimmed()));
}

void CollabPanelWidget::clearSharedExecutionOutput() {
    sharedExecOutputView_->clear();
}

void CollabPanelWidget::setSharedDebugState(const forge::collab::SharedDebugStatus& status) {
    QString text = QStringLiteral("Debug #%1 | Controller: %2 | State: %3")
                       .arg(status.sessionId)
                       .arg(QString::fromStdString(status.controllerName))
                       .arg(QString::fromStdString(status.state));
    if (!status.currentFile.empty() && status.currentLine > 0) {
        text += QStringLiteral(" | %1:%2")
                    .arg(QString::fromStdString(status.currentFile))
                    .arg(status.currentLine);
    }
    if (!status.summary.empty()) {
        text += QStringLiteral(" (%1)").arg(QString::fromStdString(status.summary));
    }
    sharedDebugStatusLabel_->setText(text);

    QString details;
    if (!status.currentFile.empty()) {
        details += QStringLiteral("Location: %1:%2 (%3)\n")
                       .arg(QString::fromStdString(status.currentFile))
                       .arg(status.currentLine)
                       .arg(QString::fromStdString(status.currentFunction));
    }
    if (!status.stack.empty()) {
        details += QStringLiteral("\nCall Stack:\n");
        for (const auto& f : status.stack) {
            details += QStringLiteral("  #%1 %2 at %3:%4\n")
                           .arg(f.level)
                           .arg(QString::fromStdString(f.function))
                           .arg(QString::fromStdString(f.file))
                           .arg(f.line);
        }
    }
    if (!status.locals.empty()) {
        details += QStringLiteral("\nLocals:\n");
        for (const auto& v : status.locals) {
            details += QStringLiteral("  %1 (%2) = %3\n")
                           .arg(QString::fromStdString(v.name))
                           .arg(QString::fromStdString(v.type))
                           .arg(QString::fromStdString(v.value));
        }
    }
    sharedDebugStateView_->setPlainText(details);
}

void CollabPanelWidget::clearAll() {
    members_.clear();
    presencesByUserId_.clear();
    membersTable_->setRowCount(0);
    logView_->clear();
    sharedExecOutputView_->clear();
    sharedExecStatusLabel_->setText(QStringLiteral("Shared Run: Idle"));
    sharedRunBtn_->setEnabled(true);
    sharedCancelBtn_->setEnabled(false);
    sharedDebugTransferCombo_->clear();
    sharedDebugStatusLabel_->setText(QStringLiteral("Shared Debug: Idle"));
    sharedDebugStateView_->clear();
}

void CollabPanelWidget::rebuildTable() {
    membersTable_->setRowCount(0);
    sharedDebugTransferCombo_->clear();
    for (const auto& m : members_) {
        if (m.connected) {
            sharedDebugTransferCombo_->addItem(
                QStringLiteral("%1 (%2)")
                    .arg(QString::fromStdString(m.displayName))
                    .arg(QString::fromUtf8(forge::collab::toString(m.role))),
                QString::fromStdString(m.userId));
        }
        const int row = membersTable_->rowCount();
        membersTable_->insertRow(row);

        const QString uid = QString::fromStdString(m.userId);
        const QString name = QString::fromStdString(m.displayName);
        const QString colorHex =
            m.colorHex.empty() ? QStringLiteral("#61afef") : QString::fromStdString(m.colorHex);

        QPixmap swatch(12, 12);
        swatch.fill(QColor(colorHex));

        auto* nameItem = new QTableWidgetItem(QIcon(swatch), name);
        nameItem->setData(Qt::UserRole, colorHex);
        nameItem->setToolTip(QStringLiteral("%1 (%2)").arg(name, uid));

        auto* roleItem = new QTableWidgetItem(
            QString::fromUtf8(forge::collab::toString(m.role)));
        auto* statusItem = new QTableWidgetItem(
            m.connected ? QStringLiteral("Online") : QStringLiteral("Offline"));
        statusItem->setForeground(
            m.connected ? QColor(0x98, 0xc3, 0x79) : QColor(0x7f, 0x84, 0x8e));

        auto* fileItem = new QTableWidgetItem(
            m.activeDocId.empty() ? QStringLiteral("-") : QString::fromStdString(m.activeDocId));

        QString cursorText = QStringLiteral("-");
        if (presencesByUserId_.contains(uid)) {
            const auto& p = presencesByUserId_[uid];
            if (p.selStartLine != p.selEndLine || p.selStartColumn != p.selEndColumn) {
                cursorText = QStringLiteral("Ln %1, Col %2 (sel %3:%4-%5:%6)")
                                 .arg(p.line)
                                 .arg(p.column)
                                 .arg(p.selStartLine)
                                 .arg(p.selStartColumn)
                                 .arg(p.selEndLine)
                                 .arg(p.selEndColumn);
            } else {
                cursorText = QStringLiteral("Ln %1, Col %2").arg(p.line).arg(p.column);
            }
        }
        auto* cursorItem = new QTableWidgetItem(cursorText);

        membersTable_->setItem(row, 0, nameItem);
        membersTable_->setItem(row, 1, roleItem);
        membersTable_->setItem(row, 2, statusItem);
        membersTable_->setItem(row, 3, fileItem);
        membersTable_->setItem(row, 4, cursorItem);
    }
}

int CollabPanelWidget::collaboratorCount() const {
    return membersTable_->rowCount();
}

QString CollabPanelWidget::collaboratorStatus(const QString& displayName) const {
    for (int r = 0; r < membersTable_->rowCount(); ++r) {
        if (membersTable_->item(r, 0) && membersTable_->item(r, 0)->text() == displayName) {
            return membersTable_->item(r, 2) ? membersTable_->item(r, 2)->text() : QString();
        }
    }
    return {};
}

QString CollabPanelWidget::collaboratorActiveFile(const QString& displayName) const {
    for (int r = 0; r < membersTable_->rowCount(); ++r) {
        if (membersTable_->item(r, 0) && membersTable_->item(r, 0)->text() == displayName) {
            return membersTable_->item(r, 3) ? membersTable_->item(r, 3)->text() : QString();
        }
    }
    return {};
}

QString CollabPanelWidget::collaboratorColorHex(const QString& displayName) const {
    for (int r = 0; r < membersTable_->rowCount(); ++r) {
        if (membersTable_->item(r, 0) && membersTable_->item(r, 0)->text() == displayName) {
            return membersTable_->item(r, 0)->data(Qt::UserRole).toString();
        }
    }
    return {};
}

QString CollabPanelWidget::collaboratorCursorText(const QString& displayName) const {
    for (int r = 0; r < membersTable_->rowCount(); ++r) {
        if (membersTable_->item(r, 0) && membersTable_->item(r, 0)->text() == displayName) {
            return membersTable_->item(r, 4) ? membersTable_->item(r, 4)->text() : QString();
        }
    }
    return {};
}

QString CollabPanelWidget::activityLogText() const {
    return logView_->toPlainText();
}

QString CollabPanelWidget::sharedExecStatusText() const {
    return sharedExecStatusLabel_->text();
}

QString CollabPanelWidget::sharedExecOutputText() const {
    return sharedExecOutputView_->toPlainText();
}

QString CollabPanelWidget::sharedDebugStatusText() const {
    return sharedDebugStatusLabel_->text();
}

} // namespace forge::app::collab
