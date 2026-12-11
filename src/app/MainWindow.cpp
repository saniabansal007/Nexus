#include "MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextDocument>
#include <QToolBar>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

namespace forge::app {

namespace {

QWidget* makeReservedPanelNotice(const QString& title, const QString& description,
                                 QWidget* parent) {
    auto* container = new QWidget(parent);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(16, 16, 16, 16);

    auto* heading = new QLabel(title, container);
    heading->setStyleSheet(QStringLiteral("font-weight: 600; color: #dce0e8;"));

    auto* body = new QLabel(description, container);
    body->setWordWrap(true);
    body->setStyleSheet(QStringLiteral("color: #7f8794;"));

    layout->addWidget(heading);
    layout->addWidget(body);
    layout->addStretch(1);
    return container;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    resize(1280, 820);
    setDockNestingEnabled(true);

    setupMenusAndToolbar();
    setupFileExplorerDock();
    setupCentralEditor();
    setupBottomPanelDock();
    setupStatusBar();
    updateWorkspacePresentation();
}

bool MainWindow::openWorkspace(const forge::workspace::WorkspaceInfo& workspace) {
    if (workspaceManager_.isOpen() && !confirmDiscardOrSaveAll()) {
        return false;
    }

    const auto result = workspaceManager_.open(workspace);
    if (!result.ok) {
        const QString msg = QString::fromStdString(result.error);
        statusBar()->showMessage(msg, 5000);
        QMessageBox::warning(this, QStringLiteral("Open Workspace"), msg);
        return false;
    }

    // Close any tabs from a previous workspace.
    for (int i = editorTabs_->count() - 1; i >= 0; --i) {
        if (editorAt(i) != nullptr) {
            QWidget* w = editorTabs_->widget(i);
            editorTabs_->removeTab(i);
            w->deleteLater();
        }
    }

    const QString rootPath =
        QString::fromStdString(workspaceManager_.current().rootPath.string());
    const QModelIndex rootIndex = fileModel_->setRootPath(rootPath);
    explorerTree_->setRootIndex(rootIndex);

    updateWorkspacePresentation();
    statusBar()->showMessage(QStringLiteral("Opened workspace: %1").arg(rootPath), 4000);
    return true;
}

const forge::workspace::WorkspaceInfo& MainWindow::currentWorkspace() const noexcept {
    return workspaceManager_.current();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (confirmDiscardOrSaveAll()) {
        event->accept();
    } else {
        event->ignore();
    }
}

void MainWindow::setupMenusAndToolbar() {
    auto* fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    auto* openWorkspaceAction = fileMenu->addAction(QStringLiteral("Open &Workspace..."));
    openWorkspaceAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+K, Ctrl+O")));
    connect(openWorkspaceAction, &QAction::triggered, this, &MainWindow::onOpenWorkspaceRequested);

    fileMenu->addSeparator();
    newFileAction_ = fileMenu->addAction(QStringLiteral("New &File..."));
    newFileAction_->setShortcut(QKeySequence::New);
    connect(newFileAction_, &QAction::triggered, this, &MainWindow::onNewFileRequested);

    newFolderAction_ = fileMenu->addAction(QStringLiteral("New F&older..."));
    connect(newFolderAction_, &QAction::triggered, this, &MainWindow::onNewFolderRequested);

    fileMenu->addSeparator();
    saveAction_ = fileMenu->addAction(QStringLiteral("&Save"));
    saveAction_->setShortcut(QKeySequence::Save);
    connect(saveAction_, &QAction::triggered, this, &MainWindow::saveCurrentFile);

    saveAllAction_ = fileMenu->addAction(QStringLiteral("Save &All"));
    saveAllAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    connect(saveAllAction_, &QAction::triggered, this, &MainWindow::saveAllFiles);

    fileMenu->addSeparator();
    auto* exitAction = fileMenu->addAction(QStringLiteral("E&xit"));
    exitAction->setShortcut(QKeySequence::Quit);
    connect(exitAction, &QAction::triggered, this, &QWidget::close);

    auto* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    viewMenu->setObjectName(QStringLiteral("ViewMenu"));

    auto* runMenu = menuBar()->addMenu(QStringLiteral("&Run"));
    auto* buildAction = runMenu->addAction(QStringLiteral("Build (Not Yet Implemented)"));
    buildAction->setEnabled(false);
    auto* executeAction = runMenu->addAction(QStringLiteral("Run (Not Yet Implemented)"));
    executeAction->setEnabled(false);
    auto* debugAction = runMenu->addAction(QStringLiteral("Start Debugger (Not Yet Implemented)"));
    debugAction->setEnabled(false);

    auto* collabMenu = menuBar()->addMenu(QStringLiteral("&Collaborate"));
    auto* collabAction =
        collabMenu->addAction(QStringLiteral("Host / Join Session (Not Yet Implemented)"));
    collabAction->setEnabled(false);

    auto* toolbar = addToolBar(QStringLiteral("Main Toolbar"));
    toolbar->setObjectName(QStringLiteral("MainToolbar"));
    toolbar->setMovable(false);
    toolbar->addAction(openWorkspaceAction);
    toolbar->addAction(newFileAction_);
    toolbar->addAction(newFolderAction_);
    toolbar->addAction(saveAction_);
    toolbar->addSeparator();
    toolbar->addAction(buildAction);
    toolbar->addAction(executeAction);
    toolbar->addAction(debugAction);
    toolbar->addSeparator();
    toolbar->addAction(collabAction);
}

void MainWindow::setupFileExplorerDock() {
    explorerDock_ = new QDockWidget(QStringLiteral("Explorer"), this);
    explorerDock_->setObjectName(QStringLiteral("ExplorerDock"));
    explorerDock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    explorerDock_->setMinimumWidth(250);

    auto* container = new QWidget(explorerDock_);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* headerBar = new QWidget(container);
    headerBar->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));
    auto* headerLayout = new QHBoxLayout(headerBar);
    headerLayout->setContentsMargins(8, 4, 6, 4);
    headerLayout->setSpacing(4);

    workspaceHeaderLabel_ = new QLabel(headerBar);
    workspaceHeaderLabel_->setStyleSheet(
        QStringLiteral("color: #9da5b4; font-weight: 600; border: none;"));
    workspaceHeaderLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* collapseAllBtn = new QPushButton(QStringLiteral("Collapse"), headerBar);
    collapseAllBtn->setToolTip(QStringLiteral("Collapse all folders"));
    collapseAllBtn->setFlat(true);
    collapseAllBtn->setStyleSheet(QStringLiteral("padding: 2px 6px; color: #9da5b4;"));

    headerLayout->addWidget(workspaceHeaderLabel_, 1);
    headerLayout->addWidget(collapseAllBtn);

    fileModel_ = new QFileSystemModel(this);
    fileModel_->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);

    explorerTree_ = new QTreeView(container);
    explorerTree_->setModel(fileModel_);
    explorerTree_->setHeaderHidden(true);
    explorerTree_->setAnimated(false);
    explorerTree_->setIndentation(16);
    explorerTree_->setSortingEnabled(true);
    explorerTree_->sortByColumn(0, Qt::AscendingOrder);
    explorerTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    for (int col = 1; col < fileModel_->columnCount(); ++col) {
        explorerTree_->hideColumn(col);
    }

    connect(collapseAllBtn, &QPushButton::clicked, explorerTree_, &QTreeView::collapseAll);
    connect(explorerTree_, &QTreeView::activated, this, &MainWindow::onExplorerItemActivated);
    connect(explorerTree_, &QWidget::customContextMenuRequested, this,
            &MainWindow::onExplorerContextMenu);

    layout->addWidget(headerBar);
    layout->addWidget(explorerTree_, 1);
    explorerDock_->setWidget(container);
    addDockWidget(Qt::LeftDockWidgetArea, explorerDock_);

    if (auto* viewMenu = menuBar()->findChild<QMenu*>(QStringLiteral("ViewMenu"))) {
        viewMenu->addAction(explorerDock_->toggleViewAction());
    }
}

void MainWindow::setupCentralEditor() {
    editorTabs_ = new QTabWidget(this);
    editorTabs_->setTabsClosable(true);
    editorTabs_->setMovable(true);
    editorTabs_->setDocumentMode(true);

    auto* welcome = makeReservedPanelNotice(
        QStringLiteral("FORGE Editor Area"),
        QStringLiteral("Open a workspace via File -> Open Workspace... and double-click a file "
                       "in the Explorer to edit and save it here."),
        editorTabs_);
    editorTabs_->addTab(welcome, QStringLiteral("Welcome"));

    connect(editorTabs_, &QTabWidget::tabCloseRequested, this,
            &MainWindow::onEditorTabCloseRequested);
    connect(editorTabs_, &QTabWidget::currentChanged, this, &MainWindow::onEditorTabChanged);

    setCentralWidget(editorTabs_);
}

void MainWindow::setupBottomPanelDock() {
    bottomDock_ = new QDockWidget(QStringLiteral("Panels"), this);
    bottomDock_->setObjectName(QStringLiteral("BottomPanelDock"));
    bottomDock_->setAllowedAreas(Qt::BottomDockWidgetArea);
    bottomDock_->setMinimumHeight(180);

    bottomTabs_ = new QTabWidget(bottomDock_);
    bottomTabs_->addTab(
        makeReservedPanelNotice(
            QStringLiteral("Terminal"),
            QStringLiteral("Reserved for the Linux PTY integrated terminal."), bottomTabs_),
        QStringLiteral("Terminal"));
    bottomTabs_->addTab(
        makeReservedPanelNotice(
            QStringLiteral("Build Output"),
            QStringLiteral("Reserved for compiler diagnostics and sandboxed execution output."),
            bottomTabs_),
        QStringLiteral("Build Output"));
    bottomTabs_->addTab(
        makeReservedPanelNotice(
            QStringLiteral("Debugger"),
            QStringLiteral("Reserved for GDB/MI call stack, breakpoints, and variable inspection."),
            bottomTabs_),
        QStringLiteral("Debugger"));

    bottomDock_->setWidget(bottomTabs_);
    addDockWidget(Qt::BottomDockWidgetArea, bottomDock_);

    if (auto* viewMenu = menuBar()->findChild<QMenu*>(QStringLiteral("ViewMenu"))) {
        viewMenu->addAction(bottomDock_->toggleViewAction());
    }
}

void MainWindow::setupStatusBar() {
    statusWorkspaceLabel_ = new QLabel(this);
    statusCursorLabel_ = new QLabel(QStringLiteral("Ln 1, Col 1"), this);

    statusBar()->addPermanentWidget(statusWorkspaceLabel_, 1);
    statusBar()->addPermanentWidget(statusCursorLabel_);
    statusBar()->showMessage(QStringLiteral("Ready"));
}

void MainWindow::updateWorkspacePresentation() {
    const bool isOpen = workspaceManager_.isOpen();
    newFileAction_->setEnabled(isOpen);
    newFolderAction_->setEnabled(isOpen);

    if (isOpen) {
        const auto& ws = workspaceManager_.current();
        const QString name = QString::fromStdString(ws.name);
        const QString path = QString::fromStdString(ws.rootPath.string());
        setWindowTitle(QStringLiteral("FORGE — %1 (%2)").arg(name, path));
        workspaceHeaderLabel_->setText(QStringLiteral("WORKSPACE: %1").arg(name.toUpper()));
        workspaceHeaderLabel_->setToolTip(path);
        statusWorkspaceLabel_->setText(QStringLiteral("Workspace: %1").arg(path));
    } else {
        setWindowTitle(QStringLiteral("FORGE — No Workspace Open"));
        workspaceHeaderLabel_->setText(QStringLiteral("NO WORKSPACE OPEN"));
        workspaceHeaderLabel_->setToolTip(QString{});
        statusWorkspaceLabel_->setText(QStringLiteral("Workspace: None"));
    }

    onEditorTabChanged(editorTabs_->currentIndex());
}

void MainWindow::onOpenWorkspaceRequested() {
    if (workspacePickerProcess_ != nullptr) {
        return;
    }

    const QString psExe =
        QStringLiteral("/mnt/c/windows/System32/WindowsPowerShell/v1.0/powershell.exe");
    const bool hasWslInterop =
        QFileInfo::exists(QStringLiteral("/proc/sys/fs/binfmt_misc/WSLInterop")) &&
        QFileInfo::exists(psExe);

    if (!hasWslInterop) {
        openQtFolderDialog();
        return;
    }

    workspacePickerProcess_ = new QProcess(this);
    connect(workspacePickerProcess_,
            qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                auto* proc = workspacePickerProcess_;
                workspacePickerProcess_ = nullptr;
                const QByteArray output = proc->readAllStandardOutput().trimmed();
                proc->deleteLater();

                if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                    openQtFolderDialog();
                    return;
                }
                if (!output.isEmpty()) {
                    openWorkspace(
                        forge::workspace::WorkspaceInfo::fromExternalPath(output.toStdString()));
                }
            });

    connect(workspacePickerProcess_, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError /*error*/) {
                if (workspacePickerProcess_ == nullptr) {
                    return;
                }
                auto* proc = workspacePickerProcess_;
                workspacePickerProcess_ = nullptr;
                proc->deleteLater();
                openQtFolderDialog();
            });

    const QString script = QStringLiteral(
        "Add-Type -AssemblyName System.Windows.Forms; "
        "Add-Type -AssemblyName System.Drawing; "
        "Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; "
        "public static class Win32Fg { "
        "[DllImport(\"user32.dll\")] public static extern bool SetForegroundWindow(IntPtr hWnd); "
        "}'; "
        "$owner = New-Object System.Windows.Forms.Form; "
        "$owner.TopMost = $true; "
        "$owner.ShowInTaskbar = $false; "
        "$owner.FormBorderStyle = [System.Windows.Forms.FormBorderStyle]::None; "
        "$owner.Opacity = 0.0; "
        "$owner.StartPosition = 'CenterScreen'; "
        "$owner.Size = New-Object System.Drawing.Size(1, 1); "
        "$owner.Show(); "
        "$owner.Activate(); "
        "[void][Win32Fg]::SetForegroundWindow($owner.Handle); "
        "$dlg = New-Object System.Windows.Forms.FolderBrowserDialog; "
        "$dlg.Description = 'Select FORGE Workspace Folder'; "
        "$dlg.UseDescriptionForTitle = $true; "
        "$dlg.ShowNewFolderButton = $true; "
        "if ($dlg.ShowDialog($owner) -eq [System.Windows.Forms.DialogResult]::OK) { "
        "  [Console]::Out.Write($dlg.SelectedPath) "
        "}; "
        "$owner.Close(); "
        "$owner.Dispose()");

    statusBar()->showMessage(QStringLiteral("Opening folder picker..."), 3000);
    workspacePickerProcess_->start(
        psExe, {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                QStringLiteral("-STA"), QStringLiteral("-Command"), script});
}

void MainWindow::openQtFolderDialog() {
    const QString initialDir =
        workspaceManager_.isOpen()
            ? QString::fromStdString(workspaceManager_.current().rootPath.string())
            : QDir::homePath();
    const QString selectedDir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Open Workspace"), initialDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
    if (selectedDir.isEmpty()) {
        return;
    }

    openWorkspace(forge::workspace::WorkspaceInfo::fromPath(selectedDir.toStdString()));
}

QString MainWindow::selectedExplorerDirectory() const {
    if (!workspaceManager_.isOpen()) {
        return {};
    }

    const QModelIndex index = explorerTree_->currentIndex();
    if (!index.isValid()) {
        return QString::fromStdString(workspaceManager_.current().rootPath.string());
    }

    if (fileModel_->isDir(index)) {
        return fileModel_->filePath(index);
    }
    return QFileInfo(fileModel_->filePath(index)).absolutePath();
}

QString MainWindow::selectedExplorerEntryPath() const {
    const QModelIndex index = explorerTree_->currentIndex();
    if (!index.isValid()) {
        return {};
    }
    return fileModel_->filePath(index);
}

void MainWindow::onNewFileRequested() {
    if (!workspaceManager_.isOpen()) {
        return;
    }

    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("New File"), QStringLiteral("File name:"), QLineEdit::Normal, {}, &ok);
    if (!ok) {
        return;
    }

    const QString parentDir = selectedExplorerDirectory();
    const auto result =
        workspaceManager_.createFile(parentDir.toStdString(), name.trimmed().toStdString());
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("New File Failed"),
                             QString::fromStdString(result.error));
        return;
    }

    const QString createdPath = QString::fromStdString(result.path.string());
    explorerTree_->setCurrentIndex(fileModel_->index(createdPath));
    openFileInEditor(createdPath);
}

void MainWindow::onNewFolderRequested() {
    if (!workspaceManager_.isOpen()) {
        return;
    }

    bool ok = false;
    const QString name =
        QInputDialog::getText(this, QStringLiteral("New Folder"), QStringLiteral("Folder name:"),
                              QLineEdit::Normal, {}, &ok);
    if (!ok) {
        return;
    }

    const QString parentDir = selectedExplorerDirectory();
    const auto result =
        workspaceManager_.createDirectory(parentDir.toStdString(), name.trimmed().toStdString());
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("New Folder Failed"),
                             QString::fromStdString(result.error));
        return;
    }

    const QModelIndex createdIndex =
        fileModel_->index(QString::fromStdString(result.path.string()));
    explorerTree_->setCurrentIndex(createdIndex);
    explorerTree_->expand(createdIndex.parent());
}

void MainWindow::onRenameEntryRequested() {
    const QString targetPath = selectedExplorerEntryPath();
    if (targetPath.isEmpty()) {
        return;
    }

    const QFileInfo info(targetPath);
    bool ok = false;
    const QString newName =
        QInputDialog::getText(this, QStringLiteral("Rename"), QStringLiteral("New name:"),
                              QLineEdit::Normal, info.fileName(), &ok);
    if (!ok) {
        return;
    }

    const auto result =
        workspaceManager_.renameEntry(targetPath.toStdString(), newName.trimmed().toStdString());
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("Rename Failed"),
                             QString::fromStdString(result.error));
        return;
    }

    const QString updatedPath = QString::fromStdString(result.path.string());
    const int tabIndex = findTabIndexForPath(targetPath);
    if (tabIndex >= 0) {
        editorTabs_->setTabToolTip(tabIndex, updatedPath);
        updateTabTitle(tabIndex);
    }
    statusBar()->showMessage(QStringLiteral("Renamed to %1").arg(updatedPath), 3000);
}

void MainWindow::onDeleteEntryRequested() {
    const QString targetPath = selectedExplorerEntryPath();
    if (targetPath.isEmpty()) {
        return;
    }

    const QFileInfo info(targetPath);
    const QString kind = info.isDir() ? QStringLiteral("folder and all its contents")
                                      : QStringLiteral("file");
    const auto reply = QMessageBox::warning(
        this, QStringLiteral("Confirm Delete"),
        QStringLiteral("Permanently delete %1 '%2'?").arg(kind, info.fileName()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes) {
        return;
    }

    const auto result = workspaceManager_.deleteEntry(targetPath.toStdString());
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("Delete Failed"),
                             QString::fromStdString(result.error));
        return;
    }

    const int tabIndex = findTabIndexForPath(targetPath);
    if (tabIndex >= 0) {
        QWidget* widget = editorTabs_->widget(tabIndex);
        editorTabs_->removeTab(tabIndex);
        widget->deleteLater();
    }
    statusBar()->showMessage(QStringLiteral("Deleted %1").arg(info.fileName()), 3000);
}

void MainWindow::onExplorerContextMenu(const QPoint& pos) {
    if (!workspaceManager_.isOpen()) {
        return;
    }

    const QModelIndex index = explorerTree_->indexAt(pos);
    if (index.isValid()) {
        explorerTree_->setCurrentIndex(index);
    }

    QMenu menu(this);
    menu.addAction(QStringLiteral("New File..."), this, &MainWindow::onNewFileRequested);
    menu.addAction(QStringLiteral("New Folder..."), this, &MainWindow::onNewFolderRequested);

    if (index.isValid()) {
        menu.addSeparator();
        menu.addAction(QStringLiteral("Rename..."), this, &MainWindow::onRenameEntryRequested);
        menu.addAction(QStringLiteral("Delete..."), this, &MainWindow::onDeleteEntryRequested);
        if (fileModel_->isDir(index)) {
            menu.addSeparator();
            if (explorerTree_->isExpanded(index)) {
                menu.addAction(QStringLiteral("Collapse Folder"), this,
                               [this, index]() { explorerTree_->collapse(index); });
            } else {
                menu.addAction(QStringLiteral("Expand Folder"), this,
                               [this, index]() { explorerTree_->expand(index); });
            }
        }
    }

    menu.exec(explorerTree_->viewport()->mapToGlobal(pos));
}

void MainWindow::onExplorerItemActivated(const QModelIndex& index) {
    if (!index.isValid() || fileModel_->isDir(index)) {
        return;
    }
    openFileInEditor(fileModel_->filePath(index));
}

bool MainWindow::openFileInEditor(const QString& filePath) {
    const int existingIndex = findTabIndexForPath(filePath);
    if (existingIndex >= 0) {
        editorTabs_->setCurrentIndex(existingIndex);
        return true;
    }

    const auto readResult = workspaceManager_.readTextFile(filePath.toStdString());
    if (!readResult.ok) {
        const QString msg = QString::fromStdString(readResult.error);
        statusBar()->showMessage(msg, 5000);
        QMessageBox::warning(this, QStringLiteral("Open File"), msg);
        return false;
    }

    auto* editor = new QPlainTextEdit(editorTabs_);
    editor->setPlainText(QString::fromStdString(readResult.content));
    editor->document()->setModified(false);
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);

    const int tabIndex =
        editorTabs_->addTab(editor, QFileInfo(filePath).fileName());
    editorTabs_->setTabToolTip(tabIndex, filePath);

    connect(editor->document(), &QTextDocument::modificationChanged, this,
            [this, editor](bool /*modified*/) {
                const int idx = editorTabs_->indexOf(editor);
                if (idx >= 0) {
                    updateTabTitle(idx);
                }
            });

    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor]() {
        if (editorTabs_->currentWidget() == editor) {
            const auto cursor = editor->textCursor();
            statusCursorLabel_->setText(
                QStringLiteral("Ln %1, Col %2")
                    .arg(cursor.blockNumber() + 1)
                    .arg(cursor.positionInBlock() + 1));
        }
    });

    editorTabs_->setCurrentIndex(tabIndex);
    updateTabTitle(tabIndex);
    return true;
}

bool MainWindow::saveCurrentFile() {
    return saveEditorTab(editorTabs_->currentIndex());
}

bool MainWindow::saveAllFiles() {
    bool allSaved = true;
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* editor = editorAt(i)) {
            if (editor->document()->isModified() && !saveEditorTab(i)) {
                allSaved = false;
            }
        }
    }
    return allSaved;
}

bool MainWindow::saveEditorTab(int index) {
    auto* editor = editorAt(index);
    if (editor == nullptr) {
        return false;
    }

    const QString filePath = editorTabs_->tabToolTip(index);
    const std::string content = editor->toPlainText().toStdString();
    const auto result = workspaceManager_.writeTextFile(filePath.toStdString(), content);
    if (!result.ok) {
        const QString msg = QString::fromStdString(result.error);
        statusBar()->showMessage(msg, 5000);
        QMessageBox::warning(this, QStringLiteral("Save Failed"), msg);
        return false;
    }

    editor->document()->setModified(false);
    updateTabTitle(index);
    statusBar()->showMessage(QStringLiteral("Saved %1").arg(QFileInfo(filePath).fileName()), 3000);
    return true;
}

bool MainWindow::confirmDiscardOrSaveTab(int index) {
    auto* editor = editorAt(index);
    if (editor == nullptr || !editor->document()->isModified()) {
        return true;
    }

    const QString name = QFileInfo(editorTabs_->tabToolTip(index)).fileName();
    const auto reply = QMessageBox::question(
        this, QStringLiteral("Unsaved Changes"),
        QStringLiteral("Save changes to '%1' before closing?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);

    if (reply == QMessageBox::Cancel) {
        return false;
    }
    if (reply == QMessageBox::Save) {
        return saveEditorTab(index);
    }
    return true;
}

bool MainWindow::confirmDiscardOrSaveAll() {
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (!confirmDiscardOrSaveTab(i)) {
            return false;
        }
    }
    return true;
}

void MainWindow::updateTabTitle(int index) {
    auto* editor = editorAt(index);
    if (editor == nullptr) {
        return;
    }
    const QString baseName = QFileInfo(editorTabs_->tabToolTip(index)).fileName();
    const bool dirty = editor->document()->isModified();
    editorTabs_->setTabText(index, dirty ? (QStringLiteral("*") + baseName) : baseName);

    if (index == editorTabs_->currentIndex()) {
        saveAction_->setEnabled(dirty);
    }
}

int MainWindow::findTabIndexForPath(const QString& filePath) const {
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (editorTabs_->tabToolTip(i) == filePath) {
            return i;
        }
    }
    return -1;
}

QPlainTextEdit* MainWindow::editorAt(int index) const {
    return qobject_cast<QPlainTextEdit*>(editorTabs_->widget(index));
}

void MainWindow::onEditorTabCloseRequested(int index) {
    if (!confirmDiscardOrSaveTab(index)) {
        return;
    }
    if (QWidget* widget = editorTabs_->widget(index)) {
        editorTabs_->removeTab(index);
        widget->deleteLater();
    }
}

void MainWindow::onEditorTabChanged(int index) {
    bool hasAnyDirty = false;
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* ed = editorAt(i)) {
            if (ed->document()->isModified()) {
                hasAnyDirty = true;
                break;
            }
        }
    }
    saveAllAction_->setEnabled(hasAnyDirty);

    if (auto* editor = editorAt(index)) {
        saveAction_->setEnabled(editor->document()->isModified());
        const auto cursor = editor->textCursor();
        statusCursorLabel_->setText(QStringLiteral("Ln %1, Col %2")
                                        .arg(cursor.blockNumber() + 1)
                                        .arg(cursor.positionInBlock() + 1));
    } else {
        saveAction_->setEnabled(false);
        statusCursorLabel_->setText(QStringLiteral("Ln 1, Col 1"));
    }
}

} // namespace forge::app
