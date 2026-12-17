#pragma once

#include "collab/CollabTypes.hpp"

#include <QHash>
#include <QWidget>
#include <vector>

class QLabel;
class QPlainTextEdit;
class QTableWidget;

namespace forge::app::collab {

/// Collaboration bottom-panel widget showing online/offline collaborators,
/// distinct cursor colors, active files, cursor/selection positions, and sync log.
class CollabPanelWidget final : public QWidget {
    Q_OBJECT

public:
    explicit CollabPanelWidget(QWidget* parent = nullptr);
    ~CollabPanelWidget() override = default;

    void setMembers(const std::vector<forge::collab::CollabUser>& members);
    void updatePresence(const forge::collab::CursorPresence& presence);
    void appendLog(const QString& text, bool isError = false);
    void clearAll();

    [[nodiscard]] int collaboratorCount() const;
    [[nodiscard]] QString collaboratorStatus(const QString& displayName) const;
    [[nodiscard]] QString collaboratorActiveFile(const QString& displayName) const;
    [[nodiscard]] QString collaboratorColorHex(const QString& displayName) const;
    [[nodiscard]] QString collaboratorCursorText(const QString& displayName) const;
    [[nodiscard]] QString activityLogText() const;

private:
    void rebuildTable();

    std::vector<forge::collab::CollabUser> members_;
    QHash<QString, forge::collab::CursorPresence> presencesByUserId_;
    QTableWidget* membersTable_{nullptr};
    QPlainTextEdit* logView_{nullptr};
};

} // namespace forge::app::collab
