#include "MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFontDatabase>
#include <QLabel>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QProcess>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextStream>
#include <QToolBar>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

namespace forge::app {

namespace {

constexpr qint64 kMaxPreviewFileBytes = 2LL * 1024LL * 1024LL;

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

void MainWindow::openWorkspace(const forge::workspace::WorkspaceInfo& workspace) {
    if (!workspace.hasValidRoot()) {
        statusBar()->showMessage(QStringLiteral("Invalid workspace directory"), 4000);
        return;
    }

    workspace_ = workspace;
    const QString rootPath = QString::fromStdString(workspace_.rootPath.string());
    const QModelIndex rootIndex = fileModel_->setRootPath(rootPath);
    explorerTree_->setRootIndex(rootIndex);

    updateWorkspacePresentation();
    statusBar()->showMessage(QStringLiteral("Opened workspace: %1").arg(rootPath), 4000);
}

const forge::workspace::WorkspaceInfo& MainWindow::currentWorkspace() const noexcept {
    return workspace_;
}

void MainWindow::setupMenusAndToolbar() {
    auto* fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    auto* openWorkspaceAction = fileMenu->addAction(QStringLiteral("Open &Workspace..."));
    openWorkspaceAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+K, Ctrl+O")));
    connect(openWorkspaceAction, &QAction::triggered, this, &MainWindow::onOpenWorkspaceRequested);

    fileMenu->addSeparator();
    auto* exitAction = fileMenu->addAction(QStringLiteral("E&xit"));
    exitAction->setShortcut(QKeySequence::Quit);
    connect(exitAction, &QAction::triggered, this, &QWidget::close);

    auto* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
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
    toolbar->addSeparator();
    toolbar->addAction(buildAction);
    toolbar->addAction(executeAction);
    toolbar->addAction(debugAction);
    toolbar->addSeparator();
    toolbar->addAction(collabAction);

    // Store viewMenu pointer via object lookup after docks are created.
    viewMenu->setObjectName(QStringLiteral("ViewMenu"));
}

void MainWindow::setupFileExplorerDock() {
    explorerDock_ = new QDockWidget(QStringLiteral("Explorer"), this);
    explorerDock_->setObjectName(QStringLiteral("ExplorerDock"));
    explorerDock_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    explorerDock_->setMinimumWidth(240);

    auto* container = new QWidget(explorerDock_);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    workspaceHeaderLabel_ = new QLabel(container);
    workspaceHeaderLabel_->setStyleSheet(
        QStringLiteral("padding: 8px 10px; background-color: #1b1d21; "
                       "border-bottom: 1px solid #2c313a; color: #9da5b4; font-weight: 600;"));
    workspaceHeaderLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    fileModel_ = new QFileSystemModel(this);
    fileModel_->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);

    explorerTree_ = new QTreeView(container);
    explorerTree_->setModel(fileModel_);
    explorerTree_->setHeaderHidden(true);
    explorerTree_->setAnimated(false);
    explorerTree_->setIndentation(16);
    explorerTree_->setSortingEnabled(true);
    explorerTree_->sortByColumn(0, Qt::AscendingOrder);
    // Hide Size, Type, Date Modified columns for a clean explorer tree.
    for (int col = 1; col < fileModel_->columnCount(); ++col) {
        explorerTree_->hideColumn(col);
    }

    connect(explorerTree_, &QTreeView::activated, this, &MainWindow::onExplorerItemActivated);

    layout->addWidget(workspaceHeaderLabel_);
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
                       "in the Explorer to inspect it here."),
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
    if (workspace_.hasValidRoot()) {
        const QString name = QString::fromStdString(workspace_.name);
        const QString path = QString::fromStdString(workspace_.rootPath.string());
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
        "$owner = New-Object System.Windows.Forms.Form; "
        "$owner.TopMost = $true; "
        "$owner.ShowInTaskbar = $false; "
        "$owner.StartPosition = 'Manual'; "
        "$owner.Size = New-Object System.Drawing.Size(1, 1); "
        "$owner.Location = New-Object System.Drawing.Point(-32000, -32000); "
        "$dlg = New-Object System.Windows.Forms.FolderBrowserDialog; "
        "$dlg.Description = 'Select FORGE Workspace Folder'; "
        "$dlg.UseDescriptionForTitle = $true; "
        "$dlg.ShowNewFolderButton = $true; "
        "if ($dlg.ShowDialog($owner) -eq [System.Windows.Forms.DialogResult]::OK) { "
        "  [Console]::Out.Write($dlg.SelectedPath) "
        "}; "
        "$owner.Dispose()");

    statusBar()->showMessage(QStringLiteral("Opening folder picker..."), 3000);
    workspacePickerProcess_->start(
        psExe, {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                QStringLiteral("-STA"), QStringLiteral("-Command"), script});
}

void MainWindow::openQtFolderDialog() {
    const QString initialDir = workspace_.hasValidRoot()
                                   ? QString::fromStdString(workspace_.rootPath.string())
                                   : QDir::homePath();
    const QString selectedDir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Open Workspace"), initialDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
    if (selectedDir.isEmpty()) {
        return;
    }

    openWorkspace(forge::workspace::WorkspaceInfo::fromPath(selectedDir.toStdString()));
}

void MainWindow::onExplorerItemActivated(const QModelIndex& index) {
    if (!index.isValid() || fileModel_->isDir(index)) {
        return;
    }
    openFileInEditor(fileModel_->filePath(index));
}

void MainWindow::openFileInEditor(const QString& filePath) {
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (editorTabs_->tabToolTip(i) == filePath) {
            editorTabs_->setCurrentIndex(i);
            return;
        }
    }

    const QFileInfo info(filePath);
    if (info.size() > kMaxPreviewFileBytes) {
        statusBar()->showMessage(QStringLiteral("Skipped large file (>2 MiB): %1").arg(filePath),
                                 4000);
        return;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        statusBar()->showMessage(QStringLiteral("Unable to open file: %1").arg(filePath), 4000);
        return;
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();

    auto* editor = new QPlainTextEdit(editorTabs_);
    editor->setPlainText(content);
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);

    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor]() {
        if (editorTabs_->currentWidget() == editor) {
            const auto cursor = editor->textCursor();
            statusCursorLabel_->setText(
                QStringLiteral("Ln %1, Col %2")
                    .arg(cursor.blockNumber() + 1)
                    .arg(cursor.positionInBlock() + 1));
        }
    });

    const int tabIndex = editorTabs_->addTab(editor, info.fileName());
    editorTabs_->setTabToolTip(tabIndex, filePath);
    editorTabs_->setCurrentIndex(tabIndex);
}

void MainWindow::onEditorTabCloseRequested(int index) {
    if (QWidget* widget = editorTabs_->widget(index)) {
        editorTabs_->removeTab(index);
        widget->deleteLater();
    }
}

void MainWindow::onEditorTabChanged(int index) {
    if (auto* editor = qobject_cast<QPlainTextEdit*>(editorTabs_->widget(index))) {
        const auto cursor = editor->textCursor();
        statusCursorLabel_->setText(QStringLiteral("Ln %1, Col %2")
                                        .arg(cursor.blockNumber() + 1)
                                        .arg(cursor.positionInBlock() + 1));
    } else {
        statusCursorLabel_->setText(QStringLiteral("Ln 1, Col 1"));
    }
}

} // namespace forge::app
