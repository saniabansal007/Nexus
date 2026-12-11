#pragma once

#include "workspace/WorkspaceManager.hpp"

#include <QMainWindow>

class QAction;
class QCloseEvent;
class QDockWidget;
class QFileSystemModel;
class QLabel;
class QModelIndex;
class QPlainTextEdit;
class QPoint;
class QProcess;
class QTabWidget;
class QTreeView;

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

private:
    void setupMenusAndToolbar();
    void setupFileExplorerDock();
    void setupCentralEditor();
    void setupBottomPanelDock();
    void setupStatusBar();
    void updateWorkspacePresentation();
    void openQtFolderDialog();

    [[nodiscard]] QString selectedExplorerDirectory() const;
    [[nodiscard]] QString selectedExplorerEntryPath() const;
    [[nodiscard]] bool saveEditorTab(int index);
    [[nodiscard]] bool confirmDiscardOrSaveTab(int index);
    [[nodiscard]] bool confirmDiscardOrSaveAll();
    void updateTabTitle(int index);
    [[nodiscard]] int findTabIndexForPath(const QString& filePath) const;
    [[nodiscard]] QPlainTextEdit* editorAt(int index) const;

    forge::workspace::WorkspaceManager workspaceManager_;
    QProcess* workspacePickerProcess_{nullptr};

    QAction* newFileAction_{nullptr};
    QAction* newFolderAction_{nullptr};
    QAction* saveAction_{nullptr};
    QAction* saveAllAction_{nullptr};

    QDockWidget* explorerDock_{nullptr};
    QLabel* workspaceHeaderLabel_{nullptr};
    QTreeView* explorerTree_{nullptr};
    QFileSystemModel* fileModel_{nullptr};

    QTabWidget* editorTabs_{nullptr};

    QDockWidget* bottomDock_{nullptr};
    QTabWidget* bottomTabs_{nullptr};

    QLabel* statusWorkspaceLabel_{nullptr};
    QLabel* statusCursorLabel_{nullptr};
};

} // namespace forge::app
