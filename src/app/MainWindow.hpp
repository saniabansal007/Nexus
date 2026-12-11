#pragma once

#include "workspace/WorkspaceInfo.hpp"

#include <QMainWindow>

class QDockWidget;
class QFileSystemModel;
class QLabel;
class QModelIndex;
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

    void openWorkspace(const forge::workspace::WorkspaceInfo& workspace);
    [[nodiscard]] const forge::workspace::WorkspaceInfo& currentWorkspace() const noexcept;

private slots:
    void onOpenWorkspaceRequested();
    void onExplorerItemActivated(const QModelIndex& index);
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
    void openFileInEditor(const QString& filePath);

    forge::workspace::WorkspaceInfo workspace_;
    QProcess* workspacePickerProcess_{nullptr};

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
