#pragma once

#include "collab/CollabTypes.hpp"

#include <QHash>
#include <QWidget>
#include <vector>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace forge::app::collab {

/// Collaboration bottom-panel widget showing online/offline collaborators,
/// distinct cursor colors, active files, cursor/selection positions, sync log,
/// and shared sandboxed execution state/output.
class CollabPanelWidget final : public QWidget {
    Q_OBJECT

public:
    explicit CollabPanelWidget(QWidget* parent = nullptr);
    ~CollabPanelWidget() override = default;

    void setMembers(const std::vector<forge::collab::CollabUser>& members);
    void updatePresence(const forge::collab::CursorPresence& presence);
    void appendLog(const QString& text, bool isError = false);
    void setSharedExecutionState(const forge::collab::SharedExecutionStatus& status,
                                 bool finished);
    void appendSharedExecutionOutput(const QString& stream, const QString& chunk);
    void clearSharedExecutionOutput();
    void clearAll();

    [[nodiscard]] int collaboratorCount() const;
    [[nodiscard]] QString collaboratorStatus(const QString& displayName) const;
    [[nodiscard]] QString collaboratorActiveFile(const QString& displayName) const;
    [[nodiscard]] QString collaboratorColorHex(const QString& displayName) const;
    [[nodiscard]] QString collaboratorCursorText(const QString& displayName) const;
    [[nodiscard]] QString activityLogText() const;
    [[nodiscard]] QString sharedExecStatusText() const;
    [[nodiscard]] QString sharedExecOutputText() const;

signals:
    void sharedRunRequested();
    void sharedCancelRequested();

private:
    void rebuildTable();

    std::vector<forge::collab::CollabUser> members_;
    QHash<QString, forge::collab::CursorPresence> presencesByUserId_;
    QTableWidget* membersTable_{nullptr};
    QPlainTextEdit* logView_{nullptr};

    QLabel* sharedPolicyLabel_{nullptr};
    QLabel* sharedExecStatusLabel_{nullptr};
    QPushButton* sharedRunBtn_{nullptr};
    QPushButton* sharedCancelBtn_{nullptr};
    QPlainTextEdit* sharedExecOutputView_{nullptr};
};

} // namespace forge::app::collab
