#pragma once

#include "execution/IBuildService.hpp"
#include "execution/IExecutionService.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <QMainWindow>
#include <memory>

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
    [[nodiscard]] bool isBuildActive() const noexcept;
    [[nodiscard]] bool isExecutionActive() const noexcept;
    [[nodiscard]] const std::filesystem::path& lastBuiltExecutable() const noexcept;

public slots:
    void onBuildCurrentFileRequested();
    void onCancelBuildRequested();
    void onRunInTerminalRequested();
    void onRunBuiltExecutableRequested();
    void onStopExecutionRequested();
    void onStopAnyActiveJobRequested();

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

    forge::workspace::WorkspaceManager workspaceManager_;
    std::unique_ptr<forge::execution::IBuildService> buildService_;
    std::unique_ptr<forge::execution::IExecutionService> executionService_;
    forge::execution::JobId nextBuildJobId_{1};
    forge::execution::JobId activeBuildJobId_{0};
    forge::execution::JobId activeExecutionJobId_{0};
    std::filesystem::path lastBuiltExecutable_;

    QAction* newFileAction_{nullptr};
    QAction* newFolderAction_{nullptr};
    QAction* saveAction_{nullptr};
    QAction* saveAllAction_{nullptr};
    QAction* buildAction_{nullptr};
    QAction* executeAction_{nullptr};
    QAction* stopAction_{nullptr};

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

    QLabel* statusWorkspaceLabel_{nullptr};
    QLabel* statusJobLabel_{nullptr};
    QLabel* statusCursorLabel_{nullptr};
};

} // namespace forge::app
