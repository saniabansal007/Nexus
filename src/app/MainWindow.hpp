#pragma once

#include "collab/CollabClient.hpp"
#include "collab/CollabServer.hpp"
#include "debugger/IDebuggerAdapter.hpp"
#include "execution/IBuildService.hpp"
#include "execution/IExecutionService.hpp"
#include "git/GitService.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <QMainWindow>
#include <memory>
#include <vector>

class QAction;
class QCloseEvent;
class QDockWidget;
class QFileSystemModel;
class QLabel;
class QModelIndex;
class QPoint;
class QTabWidget;
class QTreeView;

namespace forge::app::editor {
class FindReplaceBar;
class IEditorView;
} // namespace forge::app::editor

namespace forge::app::terminal {
class TerminalPanel;
} // namespace forge::app::terminal

namespace forge::app::execution {
class BuildOutputWidget;
class RunOutputWidget;
} // namespace forge::app::execution

namespace forge::app::debugger {
class DebuggerWidget;
} // namespace forge::app::debugger

namespace forge::app::git {
class GitPanelWidget;
} // namespace forge::app::git

namespace forge::app::collab {
class CollabPanelWidget;
} // namespace forge::app::collab

namespace forge::app {

/// Main IDE desktop shell containing explorer, central editor, bottom panels, and status bar.
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override = default;

    bool openWorkspace(const forge::workspace::WorkspaceInfo& workspace);
    [[nodiscard]] const forge::workspace::WorkspaceInfo& currentWorkspace() const noexcept;

    bool openFileInEditor(const QString& filePath);
    bool saveCurrentFile();
    bool saveAllFiles();

    [[nodiscard]] editor::IEditorView* currentEditor() const;
    [[nodiscard]] execution::BuildOutputWidget* buildOutputPanel() const noexcept;
    [[nodiscard]] execution::RunOutputWidget* runOutputPanel() const noexcept;
    [[nodiscard]] debugger::DebuggerWidget* debuggerPanel() const noexcept;
    [[nodiscard]] git::GitPanelWidget* gitPanel() const noexcept;
    [[nodiscard]] collab::CollabPanelWidget* collabPanel() const noexcept;
    [[nodiscard]] forge::collab::CollabClient* collabClient() const noexcept;
    [[nodiscard]] forge::collab::CollabServer* collabServer() const noexcept;
    [[nodiscard]] QString hostedWorkspaceId() const;
    [[nodiscard]] QString hostedEditorInviteToken() const;
    [[nodiscard]] QString hostedViewerInviteToken() const;
    void joinCollabSession(const QUrl& serverUrl,
                           const std::string& workspaceId,
                           const std::string& inviteToken,
                           const std::string& displayName,
                           const std::string& userIdHint = {});
    void refreshGitStatus();
    [[nodiscard]] bool isBuildActive() const noexcept;
    [[nodiscard]] bool isExecutionActive() const noexcept;
    [[nodiscard]] bool isDebuggingActive() const noexcept;
    [[nodiscard]] const std::filesystem::path& lastBuiltExecutable() const noexcept;
    void toggleBreakpointAt(const QString& filePath, quint32 line);
    [[nodiscard]] std::vector<forge::debugger::BreakpointInfo> breakpoints() const;

public slots:
    void onBuildCurrentFileRequested();
    void onCancelBuildRequested();
    void onRunInTerminalRequested();
    void onRunBuiltExecutableRequested();
    void onStopExecutionRequested();
    void onStopAnyActiveJobRequested();
    void onStartDebugRequested();
    void onContinueDebugRequested();
    void onPauseDebugRequested();
    void onStepOverRequested();
    void onStepIntoRequested();
    void onStepOutRequested();
    void onStopDebugRequested();
    void onToggleBreakpointAtCursorRequested();
    void onHostCollabSessionRequested(bool showDialog = true);
    void onJoinCollabSessionRequested();
    void onLeaveCollabSessionRequested();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onOpenWorkspaceRequested();
    void onNewFileRequested();
    void onNewFolderRequested();
    void onRenameEntryRequested();
    void onDeleteEntryRequested();
    void onExplorerItemActivated(const QModelIndex& index);
    void onExplorerContextMenu(const QPoint& pos);
    void onEditorTabCloseRequested(int index);
    void onEditorTabChanged(int index);
    void onNextEditorTab();
    void onPreviousEditorTab();
    void onCloseCurrentEditorTab();

private:
    void setupMenusAndToolbar();
    void setupFileExplorerDock();
    void setupCentralEditor();
    void setupBottomPanelDock();
    void setupStatusBar();
    void updateWorkspacePresentation();
    void refreshExplorer();

    [[nodiscard]] QString selectedExplorerDirectory() const;
    [[nodiscard]] QString selectedExplorerEntryPath() const;
    [[nodiscard]] bool saveEditorTab(int index);
    [[nodiscard]] bool confirmDiscardOrSaveTab(int index);
    [[nodiscard]] bool confirmDiscardOrSaveAll();
    void updateTabTitle(int index);
    [[nodiscard]] int findTabIndexForPath(const QString& filePath) const;
    [[nodiscard]] editor::IEditorView* editorAt(int index) const;
    void startDebugSessionForExecutable(const std::filesystem::path& executablePath);
    void updateDebuggerActionStates();
    void syncEditorBreakpointMarkers(const QString& filePath);
    void syncAllEditorBreakpointMarkers();
    void clearAllExecutionLineMarkers();
    void setExecutionLineInEditors(const std::string& filePath, std::uint32_t line);

    [[nodiscard]] std::string relativeDocIdForPath(const QString& filePath) const;
    void applyRemoteFileOp(const forge::collab::CollabFileOp& op);

    forge::workspace::WorkspaceManager workspaceManager_;
    std::unique_ptr<forge::execution::IBuildService> buildService_;
    std::unique_ptr<forge::execution::IExecutionService> executionService_;
    std::unique_ptr<forge::debugger::IDebuggerAdapter> debuggerAdapter_;
    std::unique_ptr<forge::git::GitService> gitService_;
    std::unique_ptr<forge::collab::CollabServer> collabServer_;
    std::unique_ptr<forge::collab::CollabClient> collabClient_;
    bool suppressCollabEcho_{false};
    QString hostedWorkspaceId_;
    QString hostedEditorToken_;
    QString hostedViewerToken_;
    std::filesystem::path gitRepoRoot_;
    forge::execution::JobId nextBuildJobId_{1};
    forge::execution::JobId activeBuildJobId_{0};
    forge::execution::JobId activeExecutionJobId_{0};
    std::filesystem::path lastBuiltExecutable_;
    std::vector<forge::debugger::BreakpointInfo> breakpoints_;
    std::string activeDebugFile_;
    std::uint32_t activeDebugLine_{0};

    QAction* newFileAction_{nullptr};
    QAction* newFolderAction_{nullptr};
    QAction* saveAction_{nullptr};
    QAction* saveAllAction_{nullptr};
    QAction* buildAction_{nullptr};
    QAction* executeAction_{nullptr};
    QAction* stopAction_{nullptr};
    QAction* debugAction_{nullptr};
    QAction* debugPauseAction_{nullptr};
    QAction* debugStepOverAction_{nullptr};
    QAction* debugStepIntoAction_{nullptr};
    QAction* debugStepOutAction_{nullptr};
    QAction* toggleBreakpointAction_{nullptr};
    QAction* hostCollabAction_{nullptr};
    QAction* joinCollabAction_{nullptr};
    QAction* leaveCollabAction_{nullptr};

    QDockWidget* explorerDock_{nullptr};
    QLabel* workspaceHeaderLabel_{nullptr};
    QTreeView* explorerTree_{nullptr};
    QFileSystemModel* fileModel_{nullptr};

    editor::FindReplaceBar* findReplaceBar_{nullptr};
    QTabWidget* editorTabs_{nullptr};

    QDockWidget* bottomDock_{nullptr};
    QTabWidget* bottomTabs_{nullptr};
    terminal::TerminalPanel* terminalPanel_{nullptr};
    execution::BuildOutputWidget* buildOutputWidget_{nullptr};
    execution::RunOutputWidget* runOutputWidget_{nullptr};
    debugger::DebuggerWidget* debuggerWidget_{nullptr};
    git::GitPanelWidget* gitPanelWidget_{nullptr};
    collab::CollabPanelWidget* collabPanelWidget_{nullptr};

    QLabel* statusWorkspaceLabel_{nullptr};
    QLabel* statusCollabLabel_{nullptr};
    QLabel* statusGitLabel_{nullptr};
    QLabel* statusJobLabel_{nullptr};
    QLabel* statusCursorLabel_{nullptr};
};

} // namespace forge::app
