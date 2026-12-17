#include "CollabPanelWidget.hpp"

#include <QColor>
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

    splitter->addWidget(rightTabs);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 3);

    root->addWidget(splitter, 1);

    connect(sharedRunBtn_, &QPushButton::clicked, this, &CollabPanelWidget::sharedRunRequested);
    connect(sharedCancelBtn_, &QPushButton::clicked, this,
            &CollabPanelWidget::sharedCancelRequested);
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

void CollabPanelWidget::clearAll() {
    members_.clear();
    presencesByUserId_.clear();
    membersTable_->setRowCount(0);
    logView_->clear();
    sharedExecOutputView_->clear();
    sharedExecStatusLabel_->setText(QStringLiteral("Shared Run: Idle"));
    sharedRunBtn_->setEnabled(true);
    sharedCancelBtn_->setEnabled(false);
}

void CollabPanelWidget::rebuildTable() {
    membersTable_->setRowCount(0);
    for (const auto& m : members_) {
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

} // namespace forge::app::collab
