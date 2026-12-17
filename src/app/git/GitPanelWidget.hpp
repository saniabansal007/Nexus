#pragma once

#include "git/GitTypes.hpp"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace forge::app::git {

/// Git bottom-panel widget displaying branch, status indicators, diff,
/// staging/committing controls, branch switching, recent commits, and errors.
class GitPanelWidget final : public QWidget {
    Q_OBJECT

public:
    explicit GitPanelWidget(QWidget* parent = nullptr);
    ~GitPanelWidget() override = default;

    void setRepoStatus(const forge::git::GitRepoStatus& status);
    void setDiffText(const QString& filePath, const QString& diff);
    void setError(const QString& message);
    void clearError();

    void submitCommit(const QString& message);
    void requestDiffFile(const QString& filePath, bool staged, bool untracked = false);

    [[nodiscard]] QString branchText() const;
    [[nodiscard]] QString diffText() const;
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] int changeCount() const;
    [[nodiscard]] int commitCount() const;
    [[nodiscard]] QString latestCommitSubject() const;
    [[nodiscard]] QString fileStatusSummary(const QString& filePath) const;

signals:
    void refreshRequested();
    void diffRequested(const QString& filePath, bool staged, bool untracked);
    void stageRequested(const QString& filePath);
    void unstageRequested(const QString& filePath);
    void commitRequested(const QString& message);
    void branchSwitchRequested(const QString& branchName);

private:
    QLabel* branchLabel_{nullptr};
    QComboBox* branchCombo_{nullptr};
    QPushButton* switchBranchBtn_{nullptr};
    QPushButton* refreshBtn_{nullptr};
    QLabel* errorLabel_{nullptr};

    QTableWidget* changesTable_{nullptr};
    QPlainTextEdit* diffView_{nullptr};
    QLineEdit* commitInput_{nullptr};
    QPushButton* commitBtn_{nullptr};
    QTableWidget* commitsTable_{nullptr};

    bool isRepository_{false};
};

} // namespace forge::app::git
