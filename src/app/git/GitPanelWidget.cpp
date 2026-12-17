#include "GitPanelWidget.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace forge::app::git {

namespace {

void styleGitTable(QTableWidget* table) {
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);
    table->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; border: 1px solid #2c313a;"));
}

} // namespace

GitPanelWidget::GitPanelWidget(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(6);

    branchLabel_ = new QLabel(QStringLiteral("Branch: (no repository)"), this);
    branchLabel_->setStyleSheet(QStringLiteral("color: #61afef; font-weight: 600;"));
    topBar->addWidget(branchLabel_);

    branchCombo_ = new QComboBox(this);
    branchCombo_->setMinimumWidth(140);
    topBar->addWidget(branchCombo_);

    switchBranchBtn_ = new QPushButton(QStringLiteral("Switch Branch"), this);
    refreshBtn_ = new QPushButton(QStringLiteral("Refresh"), this);
    topBar->addWidget(switchBranchBtn_);
    topBar->addWidget(refreshBtn_);
    topBar->addStretch(1);

    commitInput_ = new QLineEdit(this);
    commitInput_->setPlaceholderText(QStringLiteral("Commit message..."));
    commitInput_->setMinimumWidth(220);
    commitBtn_ = new QPushButton(QStringLiteral("Commit"), this);
    topBar->addWidget(commitInput_, 1);
    topBar->addWidget(commitBtn_);

    root->addLayout(topBar);

    errorLabel_ = new QLabel(this);
    errorLabel_->setVisible(false);
    errorLabel_->setWordWrap(true);
    errorLabel_->setStyleSheet(
        QStringLiteral("background-color: #3a1f24; color: #e06c75; border: 1px solid #be5046; "
                       "padding: 4px 8px; border-radius: 3px;"));
    root->addWidget(errorLabel_);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // Left: Changes table
    changesTable_ = new QTableWidget(0, 5, splitter);
    changesTable_->setHorizontalHeaderLabels(
        {QStringLiteral("File"), QStringLiteral("Staged"), QStringLiteral("Unstaged"),
         QStringLiteral("Stage"), QStringLiteral("Diff")});
    changesTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    changesTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    changesTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    changesTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    changesTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    styleGitTable(changesTable_);
    splitter->addWidget(changesTable_);

    // Right: Diff & History tabs
    auto* rightTabs = new QTabWidget(splitter);
    diffView_ = new QPlainTextEdit(rightTabs);
    diffView_->setReadOnly(true);
    diffView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    rightTabs->addTab(diffView_, QStringLiteral("Diff"));

    commitsTable_ = new QTableWidget(0, 4, rightTabs);
    commitsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("Hash"), QStringLiteral("Author"), QStringLiteral("Date"),
         QStringLiteral("Subject")});
    commitsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    commitsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    commitsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    commitsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    styleGitTable(commitsTable_);
    rightTabs->addTab(commitsTable_, QStringLiteral("History"));

    splitter->addWidget(rightTabs);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 4);
    root->addWidget(splitter, 1);

    connect(refreshBtn_, &QPushButton::clicked, this, &GitPanelWidget::refreshRequested);
    connect(switchBranchBtn_, &QPushButton::clicked, this, [this]() {
        const QString target = branchCombo_->currentText().trimmed();
        if (!target.isEmpty()) {
            emit branchSwitchRequested(target);
        }
    });

    auto triggerCommit = [this]() {
        submitCommit(commitInput_->text());
    };
    connect(commitBtn_, &QPushButton::clicked, this, triggerCommit);
    connect(commitInput_, &QLineEdit::returnPressed, this, triggerCommit);

    connect(changesTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (auto* item = changesTable_->item(row, 0)) {
            const QString filePath = item->text();
            const bool staged = item->data(Qt::UserRole).toBool();
            const bool untracked = item->data(Qt::UserRole + 1).toBool();
            emit diffRequested(filePath, staged && !item->data(Qt::UserRole + 2).toBool(),
                               untracked);
        }
    });
}

void GitPanelWidget::setRepoStatus(const forge::git::GitRepoStatus& status) {
    isRepository_ = status.isRepository;
    branchCombo_->clear();
    changesTable_->setRowCount(0);
    commitsTable_->setRowCount(0);

    if (!status.isRepository) {
        branchLabel_->setText(QStringLiteral("Branch: (no repository)"));
        branchCombo_->setEnabled(false);
        switchBranchBtn_->setEnabled(false);
        commitInput_->setEnabled(false);
        commitBtn_->setEnabled(false);
        if (!status.errorMessage.empty()) {
            setError(QString::fromStdString(status.errorMessage));
        } else {
            clearError();
        }
        return;
    }

    branchCombo_->setEnabled(true);
    switchBranchBtn_->setEnabled(true);
    commitInput_->setEnabled(true);
    commitBtn_->setEnabled(true);

    const QString branchName = status.branch.empty()
                                   ? QStringLiteral("(initial)")
                                   : QString::fromStdString(status.branch);
    branchLabel_->setText(QStringLiteral("Branch: %1").arg(branchName));

    for (const auto& br : status.branches) {
        branchCombo_->addItem(QString::fromStdString(br));
    }
    const int idx = branchCombo_->findText(branchName);
    if (idx >= 0) {
        branchCombo_->setCurrentIndex(idx);
    }

    if (!status.errorMessage.empty()) {
        setError(QString::fromStdString(status.errorMessage));
    } else {
        clearError();
    }

    for (const auto& entry : status.entries) {
        const int row = changesTable_->rowCount();
        changesTable_->insertRow(row);

        const QString qPath = QString::fromStdString(entry.path);
        const bool isUntracked = (entry.worktreeStatus == forge::git::GitFileState::Untracked);

        auto* fileItem = new QTableWidgetItem(qPath);
        fileItem->setData(Qt::UserRole, entry.isStaged());
        fileItem->setData(Qt::UserRole + 1, isUntracked);
        fileItem->setData(Qt::UserRole + 2, entry.hasUnstagedChanges());

        const QString stagedBadge = QString::fromUtf8(forge::git::shortBadge(entry.indexStatus));
        const QString unstagedBadge =
            QString::fromUtf8(forge::git::shortBadge(entry.worktreeStatus));

        changesTable_->setItem(row, 0, fileItem);
        changesTable_->setItem(row, 1, new QTableWidgetItem(stagedBadge));
        changesTable_->setItem(row, 2, new QTableWidgetItem(unstagedBadge));

        auto* stageBtn = new QPushButton(
            entry.isStaged() ? QStringLiteral("Unstage") : QStringLiteral("Stage"),
            changesTable_);
        connect(stageBtn, &QPushButton::clicked, this,
                [this, qPath, staged = entry.isStaged()]() {
                    if (staged) {
                        emit unstageRequested(qPath);
                    } else {
                        emit stageRequested(qPath);
                    }
                });
        changesTable_->setCellWidget(row, 3, stageBtn);

        auto* diffBtn = new QPushButton(QStringLiteral("Diff"), changesTable_);
        connect(diffBtn, &QPushButton::clicked, this,
                [this, qPath, stagedOnly = (entry.isStaged() && !entry.hasUnstagedChanges()),
                 isUntracked]() {
                    emit diffRequested(qPath, stagedOnly, isUntracked);
                });
        changesTable_->setCellWidget(row, 4, diffBtn);
    }

    for (const auto& c : status.recentCommits) {
        const int row = commitsTable_->rowCount();
        commitsTable_->insertRow(row);
        commitsTable_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(c.shortHash)));
        commitsTable_->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(c.author)));
        commitsTable_->setItem(row, 2, new QTableWidgetItem(QString::fromStdString(c.date)));
        commitsTable_->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(c.subject)));
    }
}

void GitPanelWidget::setDiffText(const QString& filePath, const QString& diff) {
    if (diff.trimmed().isEmpty()) {
        diffView_->setPlainText(
            QStringLiteral("# No diff changes for %1").arg(filePath));
    } else {
        diffView_->setPlainText(diff);
    }
}

void GitPanelWidget::setError(const QString& message) {
    if (message.trimmed().isEmpty()) {
        clearError();
        return;
    }
    errorLabel_->setText(QStringLiteral("Git Error: ") + message.trimmed());
    errorLabel_->setVisible(true);
}

void GitPanelWidget::clearError() {
    errorLabel_->clear();
    errorLabel_->setVisible(false);
}

void GitPanelWidget::submitCommit(const QString& message) {
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        setError(QStringLiteral("Commit message cannot be empty."));
        return;
    }
    commitInput_->clear();
    emit commitRequested(trimmed);
}

void GitPanelWidget::requestDiffFile(const QString& filePath, bool staged, bool untracked) {
    emit diffRequested(filePath, staged, untracked);
}

QString GitPanelWidget::branchText() const {
    return branchLabel_->text();
}

QString GitPanelWidget::diffText() const {
    return diffView_->toPlainText();
}

QString GitPanelWidget::errorText() const {
    return !errorLabel_->isHidden() ? errorLabel_->text() : QString();
}

int GitPanelWidget::changeCount() const {
    return changesTable_->rowCount();
}

int GitPanelWidget::commitCount() const {
    return commitsTable_->rowCount();
}

QString GitPanelWidget::latestCommitSubject() const {
    if (commitsTable_->rowCount() == 0) {
        return {};
    }
    auto* item = commitsTable_->item(0, 3);
    return item ? item->text() : QString();
}

QString GitPanelWidget::fileStatusSummary(const QString& filePath) const {
    for (int row = 0; row < changesTable_->rowCount(); ++row) {
        auto* fileItem = changesTable_->item(row, 0);
        if (fileItem && fileItem->text() == filePath) {
            auto* idxItem = changesTable_->item(row, 1);
            auto* wtItem = changesTable_->item(row, 2);
            return QStringLiteral("%1%2").arg(idxItem ? idxItem->text() : QStringLiteral(" "),
                                              wtItem ? wtItem->text() : QStringLiteral(" "));
        }
    }
    return {};
}

} // namespace forge::app::git
