#include "CollabPanelWidget.hpp"

#include <QColor>
#include <QHeaderView>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QSplitter>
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

    logView_ = new QPlainTextEdit(splitter);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(1000);
    logView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    splitter->addWidget(logView_);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);

    root->addWidget(splitter, 1);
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

void CollabPanelWidget::clearAll() {
    members_.clear();
    presencesByUserId_.clear();
    membersTable_->setRowCount(0);
    logView_->clear();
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

} // namespace forge::app::collab
