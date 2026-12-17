#include "MainWindow.hpp"
#include "collab/CollabPanelWidget.hpp"
#include "debugger/DebuggerWidget.hpp"
#include "debugger/GdbMiAdapter.hpp"
#include "editor/FindReplaceBar.hpp"
#include "editor/IEditorView.hpp"
#include "editor/QScintillaEditor.hpp"
#include "execution/BuildOutputWidget.hpp"
#include "execution/GccClangBuildService.hpp"
#include "execution/RunOutputWidget.hpp"
#include "execution/WorkerExecutionService.hpp"
#include "git/GitPanelWidget.hpp"
#include "terminal/TerminalPanel.hpp"
#include "terminal/TerminalWidget.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <functional>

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

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      buildService_(std::make_unique<forge::execution::GccClangBuildService>()),
      executionService_(std::make_unique<forge::execution::WorkerExecutionService>()),
      debuggerAdapter_(std::make_unique<forge::debugger::GdbMiAdapter>()),
      gitService_(std::make_unique<forge::git::GitService>()),
      collabServer_(std::make_unique<forge::collab::CollabServer>(this)),
      collabClient_(std::make_unique<forge::collab::CollabClient>(this)) {
    resize(1280, 820);
    setDockNestingEnabled(true);

    setupMenusAndToolbar();
    setupFileExplorerDock();
    setupCentralEditor();
    setupBottomPanelDock();
    setupStatusBar();
    updateWorkspacePresentation();

    connect(collabClient_.get(), &forge::collab::CollabClient::authenticated, this,
            [this](const QString&, const QString& role) {
                const bool readOnly = (role == QStringLiteral("viewer"));
                for (int i = 0; i < editorTabs_->count(); ++i) {
                    if (auto* ed = editorAt(i)) {
                        ed->setReadOnly(readOnly);
                        if (workspaceManager_.isOpen()) {
                            const std::string docId =
                                relativeDocIdForPath(editorTabs_->tabToolTip(i));
                            collabClient_->openDocument(docId, ed->text().toStdString());
                        }
                    }
                }
                if (statusCollabLabel_) {
                    const QString hostTag =
                        (collabServer_ && collabServer_->isListening())
                            ? QStringLiteral("Hosting :%1 | %2").arg(collabServer_->port()).arg(role)
                            : role;
                    statusCollabLabel_->setText(QStringLiteral("Collab: %1").arg(hostTag));
                }
                if (leaveCollabAction_) {
                    leaveCollabAction_->setEnabled(true);
                }
                statusBar()->showMessage(
                    QStringLiteral("Joined collaboration session as %1").arg(role), 4000);
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::disconnected, this, [this]() {
        if (statusCollabLabel_ && (!collabServer_ || !collabServer_->isListening())) {
            statusCollabLabel_->setText(QStringLiteral("Collab: Off"));
        }
    });
    connect(collabClient_.get(), &forge::collab::CollabClient::errorReceived, this,
            [this](const QString& code, const QString& msg) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendLog(
                        QStringLiteral("[%1] %2").arg(code, msg), true);
                }
                statusBar()->showMessage(QStringLiteral("Collab error: %1").arg(msg), 5000);
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::sharedExecutionStateChanged, this,
            [this](const forge::collab::SharedExecutionStatus& st) {
                if (collabPanelWidget_) {
                    if (st.state == "BUILDING") {
                        collabPanelWidget_->clearSharedExecutionOutput();
                    }
                    collabPanelWidget_->setSharedExecutionState(st, false);
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::sharedExecutionOutput, this,
            [this](quint64, const QString& stream, const QString& chunk) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendSharedExecutionOutput(stream, chunk);
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::sharedExecutionFinished, this,
            [this](const forge::collab::SharedExecutionStatus& st) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->setSharedExecutionState(st, true);
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::membersUpdated, this,
            [this](const std::vector<forge::collab::CollabUser>& members) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->setMembers(members);
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::fileOpCommitted, this,
            [this](const forge::collab::CollabFileOp& op) {
                applyRemoteFileOp(op);
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::activeFileChanged, this,
            [this](const QString&, const QString& name, const QString&, const QString& docId) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendLog(
                        QStringLiteral("%1 switched active file to %2").arg(name, docId));
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::peerJoined, this,
            [this](const QString&, const QString& name, const QString& role) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendLog(
                        QStringLiteral("%1 joined (%2)").arg(name, role));
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::peerLeft, this,
            [this](const QString&, const QString& name) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendLog(QStringLiteral("%1 went offline").arg(name));
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::documentTextUpdated, this,
            [this](const QString& docId, const QString& fullText) {
                for (int i = 0; i < editorTabs_->count(); ++i) {
                    if (auto* ed = editorAt(i)) {
                        if (relativeDocIdForPath(editorTabs_->tabToolTip(i)) ==
                            docId.toStdString()) {
                            if (ed->text() != fullText) {
                                suppressCollabEcho_ = true;
                                ed->setText(fullText);
                                suppressCollabEcho_ = false;
                            }
                        }
                    }
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::presenceUpdated, this,
            [this](const forge::collab::CursorPresence& pres) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->updatePresence(pres);
                }
                for (int i = 0; i < editorTabs_->count(); ++i) {
                    if (auto* ed = editorAt(i)) {
                        if (relativeDocIdForPath(editorTabs_->tabToolTip(i)) == pres.docId) {
                            ed->setRemoteCursorIndicator(
                                QString::fromStdString(pres.userId),
                                pres.line,
                                QString::fromStdString(pres.colorHex),
                                pres.selStartLine,
                                pres.selStartColumn,
                                pres.selEndLine,
                                pres.selEndColumn);
                        }
                    }
                }
            });
    connect(collabClient_.get(), &forge::collab::CollabClient::sharedDebugStateChanged, this,
            [this](const forge::collab::SharedDebugStatus& status) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->setSharedDebugState(status);
                }
            });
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
    if (terminalPanel_ != nullptr) {
        terminalPanel_->setWorkingDirectory(workspaceManager_.current().rootPath);
    }
    refreshGitStatus();
    statusBar()->showMessage(QStringLiteral("Opened workspace: %1").arg(rootPath), 4000);
    return true;
}

const forge::workspace::WorkspaceInfo& MainWindow::currentWorkspace() const noexcept {
    return workspaceManager_.current();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (confirmDiscardOrSaveAll()) {
        if (terminalPanel_ != nullptr) {
            terminalPanel_->closeAllTerminals();
        }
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
    auto* closeTabAction = fileMenu->addAction(QStringLiteral("&Close Tab"));
    closeTabAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    connect(closeTabAction, &QAction::triggered, this, &MainWindow::onCloseCurrentEditorTab);

    auto* exitAction = fileMenu->addAction(QStringLiteral("E&xit"));
    exitAction->setShortcut(QKeySequence::Quit);
    connect(exitAction, &QAction::triggered, this, &QWidget::close);

    auto* editMenu = menuBar()->addMenu(QStringLiteral("&Edit"));
    auto* findAction = editMenu->addAction(QStringLiteral("&Find..."));
    findAction->setShortcut(QKeySequence::Find);
    connect(findAction, &QAction::triggered, this, [this]() { findReplaceBar_->openFind(); });

    auto* replaceAction = editMenu->addAction(QStringLiteral("&Replace..."));
    replaceAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+H")));
    connect(replaceAction, &QAction::triggered, this,
            [this]() { findReplaceBar_->openReplace(); });

    auto* findNextAction = editMenu->addAction(QStringLiteral("Find &Next"));
    findNextAction->setShortcut(QKeySequence::FindNext);
    connect(findNextAction, &QAction::triggered, this, [this]() {
        if (auto* ed = editorAt(editorTabs_->currentIndex())) {
            ed->findText(findReplaceBar_->query(), findReplaceBar_->isCaseSensitive(), true);
        }
    });

    auto* findPrevAction = editMenu->addAction(QStringLiteral("Find &Previous"));
    findPrevAction->setShortcut(QKeySequence::FindPrevious);
    connect(findPrevAction, &QAction::triggered, this, [this]() {
        if (auto* ed = editorAt(editorTabs_->currentIndex())) {
            ed->findText(findReplaceBar_->query(), findReplaceBar_->isCaseSensitive(), false);
        }
    });

    auto* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    viewMenu->setObjectName(QStringLiteral("ViewMenu"));

    auto* nextTabAction = viewMenu->addAction(QStringLiteral("Next Editor Tab"));
    nextTabAction->setShortcuts(
        {QKeySequence(QStringLiteral("Ctrl+Tab")), QKeySequence(QStringLiteral("Ctrl+PgDown"))});
    connect(nextTabAction, &QAction::triggered, this, &MainWindow::onNextEditorTab);

    auto* prevTabAction = viewMenu->addAction(QStringLiteral("Previous Editor Tab"));
    prevTabAction->setShortcuts({QKeySequence(QStringLiteral("Ctrl+Shift+Tab")),
                                 QKeySequence(QStringLiteral("Ctrl+PgUp"))});
    connect(prevTabAction, &QAction::triggered, this, &MainWindow::onPreviousEditorTab);
    viewMenu->addSeparator();

    auto* runMenu = menuBar()->addMenu(QStringLiteral("&Run"));
    buildAction_ = runMenu->addAction(QStringLiteral("&Build Current File"));
    buildAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+B")));
    connect(buildAction_, &QAction::triggered, this, &MainWindow::onBuildCurrentFileRequested);
    executeAction_ = runMenu->addAction(QStringLiteral("&Run in Terminal"));
    executeAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+R")));
    connect(executeAction_, &QAction::triggered, this, &MainWindow::onRunInTerminalRequested);
    auto* runInPanelAction = runMenu->addAction(QStringLiteral("Run in Output &Panel"));
    runInPanelAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")));
    connect(runInPanelAction, &QAction::triggered, this,
            &MainWindow::onRunBuiltExecutableRequested);
    stopAction_ = runMenu->addAction(QStringLiteral("&Stop"));
    stopAction_->setShortcut(QKeySequence(QStringLiteral("Shift+F5")));
    stopAction_->setEnabled(false);
    connect(stopAction_, &QAction::triggered, this, &MainWindow::onStopAnyActiveJobRequested);
    runMenu->addSeparator();

    debugAction_ = runMenu->addAction(QStringLiteral("Start / &Continue Debugging"));
    debugAction_->setShortcut(QKeySequence(QStringLiteral("F5")));
    connect(debugAction_, &QAction::triggered, this, [this]() {
        if (debuggerAdapter_ &&
            debuggerAdapter_->state() == forge::debugger::DebuggerState::Paused) {
            onContinueDebugRequested();
        } else {
            onStartDebugRequested();
        }
    });

    debugPauseAction_ = runMenu->addAction(QStringLiteral("&Pause Debugger"));
    debugPauseAction_->setShortcut(QKeySequence(QStringLiteral("F6")));
    debugPauseAction_->setEnabled(false);
    connect(debugPauseAction_, &QAction::triggered, this, &MainWindow::onPauseDebugRequested);

    debugStepOverAction_ = runMenu->addAction(QStringLiteral("Step &Over"));
    debugStepOverAction_->setShortcut(QKeySequence(QStringLiteral("F10")));
    debugStepOverAction_->setEnabled(false);
    connect(debugStepOverAction_, &QAction::triggered, this, &MainWindow::onStepOverRequested);

    debugStepIntoAction_ = runMenu->addAction(QStringLiteral("Step &Into"));
    debugStepIntoAction_->setShortcut(QKeySequence(QStringLiteral("F11")));
    debugStepIntoAction_->setEnabled(false);
    connect(debugStepIntoAction_, &QAction::triggered, this, &MainWindow::onStepIntoRequested);

    debugStepOutAction_ = runMenu->addAction(QStringLiteral("Step Ou&t"));
    debugStepOutAction_->setShortcut(QKeySequence(QStringLiteral("Shift+F11")));
    debugStepOutAction_->setEnabled(false);
    connect(debugStepOutAction_, &QAction::triggered, this, &MainWindow::onStepOutRequested);

    toggleBreakpointAction_ = runMenu->addAction(QStringLiteral("Toggle &Breakpoint"));
    toggleBreakpointAction_->setShortcut(QKeySequence(QStringLiteral("F9")));
    connect(toggleBreakpointAction_, &QAction::triggered, this,
            &MainWindow::onToggleBreakpointAtCursorRequested);

    auto* collabMenu = menuBar()->addMenu(QStringLiteral("&Collaborate"));
    hostCollabAction_ = collabMenu->addAction(QStringLiteral("&Host Session..."));
    connect(hostCollabAction_, &QAction::triggered, this,
            [this]() { onHostCollabSessionRequested(true); });
    joinCollabAction_ = collabMenu->addAction(QStringLiteral("&Join Session..."));
    connect(joinCollabAction_, &QAction::triggered, this,
            &MainWindow::onJoinCollabSessionRequested);
    leaveCollabAction_ = collabMenu->addAction(QStringLiteral("&Leave / Stop Session"));
    leaveCollabAction_->setEnabled(false);
    connect(leaveCollabAction_, &QAction::triggered, this,
            &MainWindow::onLeaveCollabSessionRequested);

    auto* toolbar = addToolBar(QStringLiteral("Main Toolbar"));
    toolbar->setObjectName(QStringLiteral("MainToolbar"));
    toolbar->setMovable(false);
    toolbar->addAction(openWorkspaceAction);
    toolbar->addAction(newFileAction_);
    toolbar->addAction(newFolderAction_);
    toolbar->addAction(saveAction_);
    toolbar->addAction(findAction);
    toolbar->addSeparator();
    toolbar->addAction(buildAction_);
    toolbar->addAction(executeAction_);
    toolbar->addAction(stopAction_);
    toolbar->addAction(debugAction_);
    toolbar->addAction(debugPauseAction_);
    toolbar->addAction(debugStepOverAction_);
    toolbar->addAction(debugStepIntoAction_);
    toolbar->addAction(debugStepOutAction_);
    toolbar->addAction(toggleBreakpointAction_);
    toolbar->addSeparator();
    toolbar->addAction(hostCollabAction_);
    toolbar->addAction(joinCollabAction_);
    toolbar->addAction(leaveCollabAction_);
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

    auto* refreshBtn = new QPushButton(QStringLiteral("Refresh"), headerBar);
    refreshBtn->setToolTip(QStringLiteral("Refresh file explorer"));
    refreshBtn->setFlat(true);
    refreshBtn->setStyleSheet(QStringLiteral("padding: 2px 6px; color: #9da5b4;"));

    auto* collapseAllBtn = new QPushButton(QStringLiteral("Collapse"), headerBar);
    collapseAllBtn->setToolTip(QStringLiteral("Collapse all folders"));
    collapseAllBtn->setFlat(true);
    collapseAllBtn->setStyleSheet(QStringLiteral("padding: 2px 6px; color: #9da5b4;"));

    headerLayout->addWidget(workspaceHeaderLabel_, 1);
    headerLayout->addWidget(refreshBtn);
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

    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshExplorer);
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
    auto* centralContainer = new QWidget(this);
    auto* layout = new QVBoxLayout(centralContainer);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    findReplaceBar_ = new editor::FindReplaceBar(centralContainer);
    findReplaceBar_->hide();

    editorTabs_ = new QTabWidget(centralContainer);
    editorTabs_->setTabsClosable(true);
    editorTabs_->setMovable(true);
    editorTabs_->setDocumentMode(true);

    auto* welcome = makeReservedPanelNotice(
        QStringLiteral("FORGE Editor Area"),
        QStringLiteral("Open a workspace via File -> Open Workspace... and double-click a file "
                       "in the Explorer to edit and save it here.\n\n"
                       "Shortcuts: Ctrl+S (Save), Ctrl+F (Find), Ctrl+H (Replace), "
                       "Ctrl+Tab / Ctrl+Shift+Tab (Switch Tabs), Ctrl+W (Close Tab)."),
        editorTabs_);
    editorTabs_->addTab(welcome, QStringLiteral("Welcome"));

    connect(findReplaceBar_, &editor::FindReplaceBar::findRequested, this,
            [this](const QString& query, bool caseSensitive, bool forward) {
                auto* ed = editorAt(editorTabs_->currentIndex());
                if (ed == nullptr) {
                    return;
                }
                if (!ed->findText(query, caseSensitive, forward)) {
                    statusBar()->showMessage(QStringLiteral("No match for '%1'").arg(query), 3000);
                }
            });

    connect(findReplaceBar_, &editor::FindReplaceBar::replaceRequested, this,
            [this](const QString& query, const QString& replacement, bool caseSensitive) {
                auto* ed = editorAt(editorTabs_->currentIndex());
                if (ed == nullptr) {
                    return;
                }
                ed->replaceCurrent(query, replacement, caseSensitive);
            });

    connect(findReplaceBar_, &editor::FindReplaceBar::replaceAllRequested, this,
            [this](const QString& query, const QString& replacement, bool caseSensitive) {
                auto* ed = editorAt(editorTabs_->currentIndex());
                if (ed == nullptr) {
                    return;
                }
                const int count = ed->replaceAll(query, replacement, caseSensitive);
                statusBar()->showMessage(
                    QStringLiteral("Replaced %1 occurrence(s)").arg(count), 3000);
            });

    connect(findReplaceBar_, &editor::FindReplaceBar::closed, this, [this]() {
        if (auto* ed = editorAt(editorTabs_->currentIndex())) {
            ed->focusEditor();
        }
    });

    connect(editorTabs_, &QTabWidget::tabCloseRequested, this,
            &MainWindow::onEditorTabCloseRequested);
    connect(editorTabs_, &QTabWidget::currentChanged, this, &MainWindow::onEditorTabChanged);

    layout->addWidget(findReplaceBar_);
    layout->addWidget(editorTabs_, 1);
    setCentralWidget(centralContainer);
}

void MainWindow::setupBottomPanelDock() {
    bottomDock_ = new QDockWidget(QStringLiteral("Panels"), this);
    bottomDock_->setObjectName(QStringLiteral("BottomPanelDock"));
    bottomDock_->setAllowedAreas(Qt::BottomDockWidgetArea);
    bottomDock_->setMinimumHeight(180);

    bottomTabs_ = new QTabWidget(bottomDock_);
    terminalPanel_ = new terminal::TerminalPanel(bottomTabs_);
    buildOutputWidget_ = new execution::BuildOutputWidget(bottomTabs_);
    runOutputWidget_ = new execution::RunOutputWidget(bottomTabs_);
    bottomTabs_->addTab(terminalPanel_, QStringLiteral("Terminal"));
    bottomTabs_->addTab(buildOutputWidget_, QStringLiteral("Build Output"));
    bottomTabs_->addTab(runOutputWidget_, QStringLiteral("Run Output"));

    connect(buildOutputWidget_, &execution::BuildOutputWidget::buildRequested, this,
            &MainWindow::onBuildCurrentFileRequested);
    connect(buildOutputWidget_, &execution::BuildOutputWidget::cancelRequested, this,
            &MainWindow::onCancelBuildRequested);
    connect(runOutputWidget_, &execution::RunOutputWidget::runRequested, this,
            &MainWindow::onRunBuiltExecutableRequested);
    connect(runOutputWidget_, &execution::RunOutputWidget::stopRequested, this,
            &MainWindow::onStopExecutionRequested);
    connect(runOutputWidget_, &execution::RunOutputWidget::sendStdinRequested, this,
            [this](const QString& text) {
                if (activeExecutionJobId_ != 0) {
                    executionService_->writeStdin(activeExecutionJobId_, text.toStdString());
                }
            });
    connect(runOutputWidget_, &execution::RunOutputWidget::closeStdinRequested, this, [this]() {
        if (activeExecutionJobId_ != 0) {
            executionService_->closeStdin(activeExecutionJobId_);
        }
    });
    debuggerWidget_ = new debugger::DebuggerWidget(bottomTabs_);
    bottomTabs_->addTab(debuggerWidget_, QStringLiteral("Debugger"));

    connect(debuggerWidget_, &debugger::DebuggerWidget::startDebugRequested, this,
            &MainWindow::onStartDebugRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::continueRequested, this,
            &MainWindow::onContinueDebugRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::pauseRequested, this,
            &MainWindow::onPauseDebugRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::stepOverRequested, this,
            &MainWindow::onStepOverRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::stepIntoRequested, this,
            &MainWindow::onStepIntoRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::stepOutRequested, this,
            &MainWindow::onStepOutRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::stopRequested, this,
            &MainWindow::onStopDebugRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::toggleBreakpointRequested, this,
            &MainWindow::onToggleBreakpointAtCursorRequested);
    connect(debuggerWidget_, &debugger::DebuggerWidget::removeBreakpointRequested, this,
            [this](const QString& filePath, quint32 line) {
                toggleBreakpointAt(filePath, line);
            });
    connect(debuggerWidget_, &debugger::DebuggerWidget::breakpointActivated, this,
            [this](const QString& filePath, quint32 line) {
                if (openFileInEditor(filePath)) {
                    if (auto* ed = currentEditor()) {
                        ed->navigateToLine(static_cast<int>(line));
                    }
                }
            });
    connect(debuggerWidget_, &debugger::DebuggerWidget::frameSelected, this,
            [this](int level, const QString& filePath, quint32 line) {
                if (!filePath.isEmpty() && line > 0 && openFileInEditor(filePath)) {
                    if (auto* ed = currentEditor()) {
                        ed->navigateToLine(static_cast<int>(line));
                    }
                }
                if (debuggerAdapter_ &&
                    debuggerAdapter_->state() == forge::debugger::DebuggerState::Paused) {
                    std::string err;
                    if (!debuggerAdapter_->requestLocals(level, err)) {
                        debuggerWidget_->appendLog(QString::fromStdString(err), true);
                    }
                }
            });
    connect(debuggerWidget_, &debugger::DebuggerWidget::evaluateExpressionRequested, this,
            [this](const QString& expression, int frameLevel) {
                if (debuggerAdapter_ &&
                    debuggerAdapter_->state() == forge::debugger::DebuggerState::Paused) {
                    std::string err;
                    if (!debuggerAdapter_->evaluateExpression(expression.toStdString(),
                                                              frameLevel, err)) {
                        debuggerWidget_->appendLog(QString::fromStdString(err), true);
                    }
                }
            });

    gitPanelWidget_ = new git::GitPanelWidget(bottomTabs_);
    bottomTabs_->addTab(gitPanelWidget_, QStringLiteral("Git"));

    collabPanelWidget_ = new collab::CollabPanelWidget(bottomTabs_);
    bottomTabs_->addTab(collabPanelWidget_, QStringLiteral("Collaborators"));

    connect(gitPanelWidget_, &git::GitPanelWidget::refreshRequested, this,
            &MainWindow::refreshGitStatus);
    connect(gitPanelWidget_, &git::GitPanelWidget::diffRequested, this,
            [this](const QString& filePath, bool staged, bool untracked) {
                if (gitRepoRoot_.empty()) {
                    return;
                }
                gitService_->diffFileAsync(
                    gitRepoRoot_, filePath.toStdString(), staged, untracked,
                    [this, filePath](const forge::git::GitOperationResult& res) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, filePath, res]() {
                                if (res.ok) {
                                    gitPanelWidget_->setDiffText(
                                        filePath, QString::fromStdString(res.stdoutText));
                                } else {
                                    gitPanelWidget_->setError(
                                        QString::fromStdString(res.friendlyError));
                                }
                            },
                            Qt::QueuedConnection);
                    });
            });
    connect(gitPanelWidget_, &git::GitPanelWidget::stageRequested, this,
            [this](const QString& filePath) {
                if (gitRepoRoot_.empty()) {
                    return;
                }
                gitService_->stageFileAsync(
                    gitRepoRoot_, filePath.toStdString(),
                    [this](const forge::git::GitOperationResult& res) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, res]() {
                                if (!res.ok) {
                                    gitPanelWidget_->setError(
                                        QString::fromStdString(res.friendlyError));
                                }
                                refreshGitStatus();
                            },
                            Qt::QueuedConnection);
                    });
            });
    connect(gitPanelWidget_, &git::GitPanelWidget::unstageRequested, this,
            [this](const QString& filePath) {
                if (gitRepoRoot_.empty()) {
                    return;
                }
                gitService_->unstageFileAsync(
                    gitRepoRoot_, filePath.toStdString(),
                    [this](const forge::git::GitOperationResult& res) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, res]() {
                                if (!res.ok) {
                                    gitPanelWidget_->setError(
                                        QString::fromStdString(res.friendlyError));
                                }
                                refreshGitStatus();
                            },
                            Qt::QueuedConnection);
                    });
            });
    connect(gitPanelWidget_, &git::GitPanelWidget::commitRequested, this,
            [this](const QString& message) {
                if (gitRepoRoot_.empty()) {
                    return;
                }
                gitService_->commitAsync(
                    gitRepoRoot_, message.toStdString(),
                    [this](const forge::git::GitOperationResult& res) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, res]() {
                                if (!res.ok) {
                                    gitPanelWidget_->setError(
                                        QString::fromStdString(res.friendlyError));
                                } else {
                                    gitPanelWidget_->clearError();
                                    statusBar()->showMessage(QStringLiteral("Git commit succeeded."),
                                                             4000);
                                }
                                refreshGitStatus();
                            },
                            Qt::QueuedConnection);
                    });
            });
    connect(gitPanelWidget_, &git::GitPanelWidget::branchSwitchRequested, this,
            [this](const QString& branchName) {
                if (gitRepoRoot_.empty()) {
                    return;
                }
                gitService_->switchBranchAsync(
                    gitRepoRoot_, branchName.toStdString(),
                    [this, branchName](const forge::git::GitOperationResult& res) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, branchName, res]() {
                                if (!res.ok) {
                                    gitPanelWidget_->setError(
                                        QString::fromStdString(res.friendlyError));
                                } else {
                                    gitPanelWidget_->clearError();
                                    statusBar()->showMessage(
                                        QStringLiteral("Switched to branch %1").arg(branchName),
                                        4000);
                                }
                                refreshGitStatus();
                            },
                            Qt::QueuedConnection);
                    });
            });

    bottomDock_->setWidget(bottomTabs_);
    addDockWidget(Qt::BottomDockWidgetArea, bottomDock_);

    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedRunRequested, this, [this]() {
        if (!collabClient_ || !collabClient_->isAuthenticated()) {
            return;
        }
        const int idx = editorTabs_->currentIndex();
        if (idx < 0 || editorAt(idx) == nullptr) {
            return;
        }
        const std::string docId = relativeDocIdForPath(editorTabs_->tabToolTip(idx));
        collabClient_->startSharedExecution(docId);
    });
    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedCancelRequested, this, [this]() {
        if (collabClient_ && collabClient_->isAuthenticated()) {
            collabClient_->cancelSharedExecution();
        }
    });
    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedDebugStartRequested, this,
            [this]() {
                if (!collabClient_ || !collabClient_->isAuthenticated()) {
                    return;
                }
                const int idx = editorTabs_->currentIndex();
                if (idx < 0 || editorAt(idx) == nullptr) {
                    return;
                }
                const std::string docId = relativeDocIdForPath(editorTabs_->tabToolTip(idx));
                collabClient_->startSharedDebug(docId);
            });
    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedDebugStopRequested, this,
            [this]() {
                if (collabClient_ && collabClient_->isAuthenticated()) {
                    collabClient_->stopSharedDebug();
                }
            });
    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedDebugActionRequested, this,
            [this](const QString& action) {
                if (collabClient_ && collabClient_->isAuthenticated()) {
                    collabClient_->sendSharedDebugAction(action.toStdString());
                }
            });
    connect(collabPanelWidget_, &collab::CollabPanelWidget::sharedDebugTransferRequested, this,
            [this](const QString& targetUserId) {
                if (collabClient_ && collabClient_->isAuthenticated()) {
                    collabClient_->transferSharedDebugControl(targetUserId.toStdString());
                }
            });

    if (auto* viewMenu = menuBar()->findChild<QMenu*>(QStringLiteral("ViewMenu"))) {
        viewMenu->addAction(bottomDock_->toggleViewAction());
    }
}

void MainWindow::setupStatusBar() {
    statusWorkspaceLabel_ = new QLabel(this);
    statusCollabLabel_ = new QLabel(QStringLiteral("Collab: Off"), this);
    statusGitLabel_ = new QLabel(QStringLiteral("Git: -"), this);
    statusJobLabel_ = new QLabel(QStringLiteral("Build/Run: Idle"), this);
    statusCursorLabel_ = new QLabel(QStringLiteral("Ln 1, Col 1"), this);

    statusBar()->addPermanentWidget(statusWorkspaceLabel_, 1);
    statusBar()->addPermanentWidget(statusCollabLabel_);
    statusBar()->addPermanentWidget(statusGitLabel_);
    statusBar()->addPermanentWidget(statusJobLabel_);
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
    const QString initialDir =
        workspaceManager_.isOpen()
            ? QString::fromStdString(workspaceManager_.current().rootPath.string())
            : QDir::homePath();

    QFileDialog dialog(this, QStringLiteral("Open Workspace"), initialDir);
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly, true);
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);

    QList<QUrl> sidebar = dialog.sidebarUrls();
    for (const QString& driveRoot : {QStringLiteral("/mnt/c"), QStringLiteral("/mnt/d")}) {
        if (QFileInfo::exists(driveRoot)) {
            const QUrl url = QUrl::fromLocalFile(driveRoot);
            if (!sidebar.contains(url)) {
                sidebar.append(url);
            }
        }
    }
    dialog.setSidebarUrls(sidebar);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const QStringList selected = dialog.selectedFiles();
    if (selected.isEmpty() || selected.first().isEmpty()) {
        return;
    }

    openWorkspace(forge::workspace::WorkspaceInfo::fromPath(selected.first().toStdString()));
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

    refreshExplorer();
    const QString createdPath = QString::fromStdString(result.path.string());
    explorerTree_->setCurrentIndex(fileModel_->index(createdPath));
    openFileInEditor(createdPath);
    if (collabClient_ && collabClient_->isAuthenticated()) {
        collabClient_->sendFileOp(
            forge::collab::FileOpKind::CreateFile, relativeDocIdForPath(createdPath));
    }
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

    refreshExplorer();
    const QString createdDirPath = QString::fromStdString(result.path.string());
    const QModelIndex createdIndex = fileModel_->index(createdDirPath);
    explorerTree_->setCurrentIndex(createdIndex);
    explorerTree_->expand(createdIndex.parent());
    if (collabClient_ && collabClient_->isAuthenticated()) {
        collabClient_->sendFileOp(
            forge::collab::FileOpKind::CreateDir, relativeDocIdForPath(createdDirPath));
    }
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
        if (auto* ed = editorAt(tabIndex)) {
            ed->configureForFile(updatedPath);
        }
        updateTabTitle(tabIndex);
    }
    refreshExplorer();
    explorerTree_->setCurrentIndex(fileModel_->index(updatedPath));
    statusBar()->showMessage(QStringLiteral("Renamed to %1").arg(updatedPath), 3000);
    if (collabClient_ && collabClient_->isAuthenticated()) {
        collabClient_->sendFileOp(forge::collab::FileOpKind::Rename,
                                  relativeDocIdForPath(targetPath),
                                  relativeDocIdForPath(updatedPath));
    }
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

    for (int i = editorTabs_->count() - 1; i >= 0; --i) {
        const QString tabPath = editorTabs_->tabToolTip(i);
        if (tabPath == targetPath || tabPath.startsWith(targetPath + QLatin1Char('/'))) {
            QWidget* widget = editorTabs_->widget(i);
            editorTabs_->removeTab(i);
            widget->deleteLater();
        }
    }
    refreshExplorer();
    statusBar()->showMessage(QStringLiteral("Deleted %1").arg(info.fileName()), 3000);
    if (collabClient_ && collabClient_->isAuthenticated()) {
        collabClient_->sendFileOp(
            forge::collab::FileOpKind::Delete, relativeDocIdForPath(targetPath));
    }
}

void MainWindow::refreshExplorer() {
    if (!workspaceManager_.isOpen()) {
        return;
    }

    QStringList expandedPaths;
    std::function<void(const QModelIndex&)> collectExpanded = [&](const QModelIndex& parent) {
        const int rows = fileModel_->rowCount(parent);
        for (int r = 0; r < rows; ++r) {
            const QModelIndex idx = fileModel_->index(r, 0, parent);
            if (idx.isValid() && explorerTree_->isExpanded(idx)) {
                expandedPaths.append(fileModel_->filePath(idx));
                collectExpanded(idx);
            }
        }
    };
    collectExpanded(explorerTree_->rootIndex());

    const QString rootPath =
        QString::fromStdString(workspaceManager_.current().rootPath.string());
    auto* oldModel = fileModel_;
    fileModel_ = new QFileSystemModel(this);
    fileModel_->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);
    const QModelIndex rootIndex = fileModel_->setRootPath(rootPath);

    explorerTree_->setModel(fileModel_);
    explorerTree_->setRootIndex(rootIndex);
    for (int col = 1; col < fileModel_->columnCount(); ++col) {
        explorerTree_->hideColumn(col);
    }

    for (const QString& path : expandedPaths) {
        if (QFileInfo::exists(path)) {
            explorerTree_->expand(fileModel_->index(path));
        }
    }

    if (oldModel != nullptr) {
        oldModel->deleteLater();
    }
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

    editor::IEditorView* editor = new editor::QScintillaEditor(editorTabs_);
    editor->configureForFile(filePath);
    editor->setText(QString::fromStdString(readResult.content));
    editor->setModified(false);

    const int tabIndex = editorTabs_->addTab(editor, QFileInfo(filePath).fileName());
    editorTabs_->setTabToolTip(tabIndex, filePath);

    connect(editor, &editor::IEditorView::modificationChanged, this, [this, editor](bool) {
        const int idx = editorTabs_->indexOf(editor);
        if (idx >= 0) {
            updateTabTitle(idx);
        }
    });

    connect(editor, &editor::IEditorView::cursorPositionChanged, this,
            [this, editor, filePath](int line, int column) {
                if (editorTabs_->currentWidget() == editor) {
                    statusCursorLabel_->setText(
                        QStringLiteral("Ln %1, Col %2").arg(line).arg(column));
                }
                if (collabClient_ && collabClient_->isAuthenticated()) {
                    forge::collab::CursorPresence pres;
                    pres.docId = relativeDocIdForPath(filePath);
                    pres.line = line;
                    pres.column = column;
                    editor->getSelectionRange(pres.selStartLine, pres.selStartColumn,
                                              pres.selEndLine, pres.selEndColumn);
                    collabClient_->sendPresence(pres);
                }
            });

    connect(editor, &editor::IEditorView::textEdited, this, [this, editor, filePath]() {
        if (suppressCollabEcho_ || !collabClient_ || !collabClient_->isAuthenticated()) {
            return;
        }
        collabClient_->submitLocalTextChange(
            relativeDocIdForPath(filePath), editor->text().toStdString());
    });

    connect(editor, &editor::IEditorView::breakpointToggleRequested, this,
            [this, filePath](int line) {
                if (line > 0) {
                    toggleBreakpointAt(filePath, static_cast<quint32>(line));
                }
            });

    if (collabClient_ && collabClient_->isAuthenticated()) {
        editor->setReadOnly(collabClient_->role() == forge::collab::ParticipantRole::Viewer);
        collabClient_->openDocument(
            relativeDocIdForPath(filePath), editor->text().toStdString());
    }

    editorTabs_->setCurrentIndex(tabIndex);
    updateTabTitle(tabIndex);
    syncEditorBreakpointMarkers(filePath);
    if (!activeDebugFile_.empty() && activeDebugLine_ > 0) {
        const QFileInfo openInfo(filePath);
        const QFileInfo dbgInfo(QString::fromStdString(activeDebugFile_));
        if (openInfo.canonicalFilePath() == dbgInfo.canonicalFilePath() ||
            filePath == QString::fromStdString(activeDebugFile_)) {
            editor->setExecutionLine(static_cast<int>(activeDebugLine_));
        }
    }
    editor->focusEditor();
    return true;
}

bool MainWindow::saveCurrentFile() {
    return saveEditorTab(editorTabs_->currentIndex());
}

bool MainWindow::saveAllFiles() {
    bool allSaved = true;
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* editor = editorAt(i)) {
            if (editor->isModified() && !saveEditorTab(i)) {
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
    const std::string content = editor->text().toStdString();
    const auto result = workspaceManager_.writeTextFile(filePath.toStdString(), content);
    if (!result.ok) {
        const QString msg = QString::fromStdString(result.error);
        statusBar()->showMessage(msg, 5000);
        QMessageBox::warning(this, QStringLiteral("Save Failed"), msg);
        return false;
    }

    editor->setModified(false);
    updateTabTitle(index);
    refreshGitStatus();
    statusBar()->showMessage(QStringLiteral("Saved %1").arg(QFileInfo(filePath).fileName()), 3000);
    return true;
}

bool MainWindow::confirmDiscardOrSaveTab(int index) {
    auto* editor = editorAt(index);
    if (editor == nullptr || !editor->isModified()) {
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
    const bool dirty = editor->isModified();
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

editor::IEditorView* MainWindow::editorAt(int index) const {
    return qobject_cast<editor::IEditorView*>(editorTabs_->widget(index));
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
            if (ed->isModified()) {
                hasAnyDirty = true;
                break;
            }
        }
    }
    saveAllAction_->setEnabled(hasAnyDirty);

    if (auto* editor = editorAt(index)) {
        saveAction_->setEnabled(editor->isModified());
        statusCursorLabel_->setText(
            QStringLiteral("Ln %1, Col %2").arg(editor->cursorLine()).arg(editor->cursorColumn()));
        if (collabClient_ && collabClient_->isAuthenticated()) {
            collabClient_->sendActiveFile(relativeDocIdForPath(editorTabs_->tabToolTip(index)));
        }
    } else {
        saveAction_->setEnabled(false);
        statusCursorLabel_->setText(QStringLiteral("Ln 1, Col 1"));
    }
}

void MainWindow::onNextEditorTab() {
    const int count = editorTabs_->count();
    if (count > 1) {
        editorTabs_->setCurrentIndex((editorTabs_->currentIndex() + 1) % count);
    }
}

void MainWindow::onPreviousEditorTab() {
    const int count = editorTabs_->count();
    if (count > 1) {
        editorTabs_->setCurrentIndex((editorTabs_->currentIndex() - 1 + count) % count);
    }
}

void MainWindow::onCloseCurrentEditorTab() {
    const int idx = editorTabs_->currentIndex();
    if (idx >= 0) {
        onEditorTabCloseRequested(idx);
    }
}

void MainWindow::onBuildCurrentFileRequested() {
    if (!workspaceManager_.isOpen()) {
        QMessageBox::information(this, QStringLiteral("Build"),
                                 QStringLiteral("Open a workspace first."));
        return;
    }

    const int tabIdx = editorTabs_->currentIndex();
    auto* editor = editorAt(tabIdx);
    if (editor == nullptr) {
        QMessageBox::information(this, QStringLiteral("Build"),
                                 QStringLiteral("Open a C++ source file in the editor to build."));
        return;
    }

    if (editor->isModified() && !saveEditorTab(tabIdx)) {
        return;
    }

    const QString sourcePath = editorTabs_->tabToolTip(tabIdx);
    const QFileInfo srcInfo(sourcePath);

    forge::execution::BuildRequest req;
    req.jobId = nextBuildJobId_++;
    req.toolchain = buildOutputWidget_->selectedToolchain();
    req.workspaceRoot = workspaceManager_.current().rootPath;
    req.sourceFiles = {std::filesystem::path(sourcePath.toStdString())};
    req.outputBinary = std::filesystem::path("build") / srcInfo.completeBaseName().toStdString();
    req.cppStandard = buildOutputWidget_->selectedCppStandard();
    req.debugSymbols = buildOutputWidget_->debugSymbolsEnabled();
    req.extraFlags = {"-Wall", "-Wextra"};

    buildOutputWidget_->clearOutput();
    buildOutputWidget_->setBuildActive(true);
    bottomTabs_->setCurrentWidget(buildOutputWidget_);
    buildAction_->setEnabled(false);
    stopAction_->setEnabled(true);
    statusJobLabel_->setText(QStringLiteral("Building..."));

    forge::execution::BuildCallbacks callbacks;
    callbacks.onCompilerOutput = [this](forge::execution::JobId, std::string_view chunk) {
        const QString text = QString::fromUtf8(chunk.data(), static_cast<qsizetype>(chunk.size()));
        QMetaObject::invokeMethod(
            this, [this, text]() { buildOutputWidget_->appendOutput(text); },
            Qt::QueuedConnection);
    };
    callbacks.onCompleted = [this](const forge::execution::BuildResult& result) {
        QMetaObject::invokeMethod(
            this,
            [this, result]() {
                activeBuildJobId_ = 0;
                buildAction_->setEnabled(true);
                updateDebuggerActionStates();
                buildOutputWidget_->showBuildResult(result);
                if (result.metadata.finalState == forge::execution::JobState::Completed) {
                    lastBuiltExecutable_ = result.outputBinary;
                    refreshExplorer();
                    statusJobLabel_->setText(
                        QStringLiteral("Build: OK (%1 ms)")
                            .arg(result.metadata.duration.count()));
                    statusBar()->showMessage(
                        QStringLiteral("Build succeeded: %1")
                            .arg(QString::fromStdString(result.outputBinary.string())),
                        4000);
                } else {
                    statusJobLabel_->setText(
                        QStringLiteral("Build: %1 (exit %2, %3 ms)")
                            .arg(QString::fromStdString(
                                forge::execution::stateName(result.metadata.finalState)))
                            .arg(result.metadata.exitStatus.exitCode)
                            .arg(result.metadata.duration.count()));
                    statusBar()->showMessage(
                        QStringLiteral("Build failed (%1 diagnostic(s))")
                            .arg(result.diagnostics.size()),
                        4000);
                }
            },
            Qt::QueuedConnection);
    };

    std::string err;
    activeBuildJobId_ = req.jobId;
    if (!buildService_->startBuild(req, std::move(callbacks), err)) {
        activeBuildJobId_ = 0;
        buildAction_->setEnabled(true);
        stopAction_->setEnabled(activeExecutionJobId_ != 0);
        buildOutputWidget_->setBuildActive(false);
        statusJobLabel_->setText(QStringLiteral("Build: Error"));
        buildOutputWidget_->appendOutput(QString::fromStdString(err + "\n"));
        statusBar()->showMessage(QString::fromStdString(err), 4000);
    }
}

void MainWindow::onCancelBuildRequested() {
    if (activeBuildJobId_ != 0) {
        buildService_->cancelBuild(activeBuildJobId_);
    }
}

void MainWindow::onRunInTerminalRequested() {
    if (!workspaceManager_.isOpen() || lastBuiltExecutable_.empty()) {
        QMessageBox::information(this, QStringLiteral("Run in Terminal"),
                                 QStringLiteral("Build a C++ program first (Ctrl+B)."));
        return;
    }

    bottomDock_->show();
    bottomTabs_->setCurrentWidget(terminalPanel_);
    if (auto* term = terminalPanel_->currentOrNewTerminal()) {
        term->runSupervisedProgram(lastBuiltExecutable_, runOutputWidget_->parsedArguments(),
                                   workspaceManager_.current().rootPath);
    }
    statusBar()->showMessage(
        QStringLiteral("Running supervised in terminal: %1")
            .arg(QString::fromStdString(lastBuiltExecutable_.filename().string())),
        4000);
}

void MainWindow::onRunBuiltExecutableRequested() {
    if (!workspaceManager_.isOpen() || lastBuiltExecutable_.empty()) {
        QMessageBox::information(this, QStringLiteral("Run"),
                                 QStringLiteral("Build a C++ program first (Ctrl+B)."));
        return;
    }

    forge::execution::ExecutionRequest req;
    req.jobId = nextBuildJobId_++;
    req.workspaceRoot = workspaceManager_.current().rootPath;
    req.executablePath = lastBuiltExecutable_;
    req.arguments = runOutputWidget_->parsedArguments();
    req.stdinData = runOutputWidget_->stdinText();
    req.interactiveStdin = true;
    req.workingDirectory = workspaceManager_.current().rootPath;

    runOutputWidget_->clearOutput();
    runOutputWidget_->setRunActive(true);
    bottomTabs_->setCurrentWidget(runOutputWidget_);
    executeAction_->setEnabled(false);
    stopAction_->setEnabled(true);
    statusJobLabel_->setText(QStringLiteral("Running..."));

    forge::execution::ExecutionCallbacks callbacks;
    callbacks.onStdout = [this](forge::execution::JobId, std::string_view chunk) {
        const QString text = QString::fromUtf8(chunk.data(), static_cast<qsizetype>(chunk.size()));
        QMetaObject::invokeMethod(
            this, [this, text]() { runOutputWidget_->appendStdout(text); },
            Qt::QueuedConnection);
    };
    callbacks.onStderr = [this](forge::execution::JobId, std::string_view chunk) {
        const QString text = QString::fromUtf8(chunk.data(), static_cast<qsizetype>(chunk.size()));
        QMetaObject::invokeMethod(
            this, [this, text]() { runOutputWidget_->appendStderr(text); },
            Qt::QueuedConnection);
    };
    callbacks.onCompleted = [this](const forge::execution::ExecutionResult& result) {
        QMetaObject::invokeMethod(
            this,
            [this, result]() {
                activeExecutionJobId_ = 0;
                executeAction_->setEnabled(true);
                stopAction_->setEnabled(activeBuildJobId_ != 0);
                runOutputWidget_->showExecutionResult(result);
                statusJobLabel_->setText(
                    QStringLiteral("Run: %1 (exit %2, %3 ms)")
                        .arg(QString::fromStdString(
                            forge::execution::stateName(result.metadata.finalState)))
                        .arg(result.metadata.exitStatus.exitCode)
                        .arg(result.metadata.duration.count()));
                statusBar()->showMessage(
                    QStringLiteral("Program exited with code %1")
                        .arg(result.metadata.exitStatus.exitCode),
                    4000);
            },
            Qt::QueuedConnection);
    };

    std::string err;
    activeExecutionJobId_ = req.jobId;
    if (!executionService_->startExecution(req, std::move(callbacks), err)) {
        activeExecutionJobId_ = 0;
        executeAction_->setEnabled(true);
        stopAction_->setEnabled(activeBuildJobId_ != 0);
        runOutputWidget_->setRunActive(false);
        statusJobLabel_->setText(QStringLiteral("Run: Error"));
        runOutputWidget_->appendStderr(QString::fromStdString(err + "\n"));
        statusBar()->showMessage(QString::fromStdString(err), 4000);
    }
}

void MainWindow::onStopExecutionRequested() {
    if (activeExecutionJobId_ != 0) {
        executionService_->cancelExecution(activeExecutionJobId_);
    }
}

void MainWindow::onStopAnyActiveJobRequested() {
    if (activeBuildJobId_ != 0) {
        onCancelBuildRequested();
    }
    if (activeExecutionJobId_ != 0) {
        onStopExecutionRequested();
    }
    if (isDebuggingActive()) {
        onStopDebugRequested();
    }
}

void MainWindow::onStartDebugRequested() {
    if (!workspaceManager_.isOpen()) {
        QMessageBox::information(this, QStringLiteral("Debugger"),
                                 QStringLiteral("Open a workspace first."));
        return;
    }
    if (isDebuggingActive()) {
        return;
    }

    const int tabIdx = editorTabs_->currentIndex();
    auto* editor = editorAt(tabIdx);
    if (editor == nullptr) {
        if (!lastBuiltExecutable_.empty()) {
            startDebugSessionForExecutable(lastBuiltExecutable_);
            return;
        }
        QMessageBox::information(this, QStringLiteral("Debugger"),
                                 QStringLiteral("Open a C++ source file in the editor to debug."));
        return;
    }

    if (editor->isModified() && !saveEditorTab(tabIdx)) {
        return;
    }

    const QString sourcePath = editorTabs_->tabToolTip(tabIdx);
    const QFileInfo srcInfo(sourcePath);

    forge::execution::BuildRequest req;
    req.jobId = nextBuildJobId_++;
    req.toolchain = buildOutputWidget_->selectedToolchain();
    req.workspaceRoot = workspaceManager_.current().rootPath;
    req.sourceFiles = {std::filesystem::path(sourcePath.toStdString())};
    req.outputBinary =
        std::filesystem::path("build") / (srcInfo.completeBaseName().toStdString() + "_debug");
    req.cppStandard = buildOutputWidget_->selectedCppStandard();
    req.debugSymbols = true;
    req.extraFlags = {"-Wall", "-Wextra", "-O0"};

    debuggerWidget_->clearLog();
    debuggerWidget_->clearErrorBanner();
    debuggerWidget_->setCallStack({});
    debuggerWidget_->setLocals({});
    debuggerWidget_->appendLog(QStringLiteral("Building debug target with symbols (-g -O0)..."));
    bottomTabs_->setCurrentWidget(debuggerWidget_);
    buildAction_->setEnabled(false);
    updateDebuggerActionStates();
    statusJobLabel_->setText(QStringLiteral("Debugger: Building..."));

    forge::execution::BuildCallbacks callbacks;
    callbacks.onCompilerOutput = [this](forge::execution::JobId, std::string_view chunk) {
        const QString text = QString::fromUtf8(chunk.data(), static_cast<qsizetype>(chunk.size()));
        QMetaObject::invokeMethod(
            this, [this, text]() { debuggerWidget_->appendLog(text); }, Qt::QueuedConnection);
    };
    callbacks.onCompleted = [this](const forge::execution::BuildResult& result) {
        QMetaObject::invokeMethod(
            this,
            [this, result]() {
                activeBuildJobId_ = 0;
                buildAction_->setEnabled(true);
                buildOutputWidget_->showBuildResult(result);
                if (result.metadata.finalState == forge::execution::JobState::Completed) {
                    lastBuiltExecutable_ = result.outputBinary;
                    refreshExplorer();
                    startDebugSessionForExecutable(result.outputBinary);
                } else {
                    debuggerWidget_->appendLog(QStringLiteral("Debug build failed."), true);
                    statusJobLabel_->setText(QStringLiteral("Debugger: Build failed"));
                    updateDebuggerActionStates();
                }
            },
            Qt::QueuedConnection);
    };

    std::string errorOut;
    if (!buildService_->startBuild(req, std::move(callbacks), errorOut)) {
        buildAction_->setEnabled(true);
        updateDebuggerActionStates();
        debuggerWidget_->appendLog(QString::fromStdString(errorOut), true);
        QMessageBox::warning(this, QStringLiteral("Debugger Build"),
                             QString::fromStdString(errorOut));
        return;
    }
    activeBuildJobId_ = req.jobId;
    updateDebuggerActionStates();
}

void MainWindow::startDebugSessionForExecutable(const std::filesystem::path& executablePath) {
    forge::debugger::DebugSessionConfig cfg;
    cfg.executablePath = executablePath.string();
    cfg.workingDirectory = workspaceManager_.current().rootPath.string();
    for (auto& bp : breakpoints_) {
        bp.gdbId = -1;
        bp.status = forge::debugger::BreakpointStatus::Pending;
        bp.message.clear();
        cfg.initialBreakpoints.push_back(
            forge::debugger::BreakpointSpec{bp.filePath, bp.line, bp.enabled});
    }
    debuggerWidget_->setBreakpoints(breakpoints_);
    syncAllEditorBreakpointMarkers();

    forge::debugger::DebuggerCallbacks cb;
    cb.onStateChanged = [this](forge::debugger::DebuggerState next,
                               forge::debugger::DebuggerState) {
        QMetaObject::invokeMethod(
            this,
            [this, next]() {
                debuggerWidget_->setState(next);
                updateDebuggerActionStates();
                statusJobLabel_->setText(
                    QStringLiteral("Debugger: %1")
                        .arg(QString::fromUtf8(forge::debugger::toString(next))));
                if (next == forge::debugger::DebuggerState::Ready &&
                    debuggerAdapter_->isActive()) {
                    std::string err;
                    if (!debuggerAdapter_->runTarget(err)) {
                        debuggerWidget_->appendLog(QString::fromStdString(err), true);
                    }
                }
            },
            Qt::QueuedConnection);
    };
    cb.onOutput = [this](std::string_view stream, std::string_view text) {
        const QString line = QStringLiteral("[%1] %2")
                                 .arg(QString::fromUtf8(stream.data(), static_cast<qsizetype>(stream.size())))
                                 .arg(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
        QMetaObject::invokeMethod(
            this, [this, line]() { debuggerWidget_->appendLog(line); }, Qt::QueuedConnection);
    };
    cb.onError = [this](const forge::debugger::DebuggerError& error) {
        const QString msg = QString::fromStdString(error.message);
        QMetaObject::invokeMethod(
            this,
            [this, msg]() {
                debuggerWidget_->setErrorBanner(msg);
                debuggerWidget_->appendLog(msg, true);
                statusBar()->showMessage(msg, 5000);
            },
            Qt::QueuedConnection);
    };
    cb.onCallStackUpdated = [this](const std::vector<forge::debugger::StackFrame>& frames) {
        QMetaObject::invokeMethod(
            this, [this, frames]() { debuggerWidget_->setCallStack(frames); },
            Qt::QueuedConnection);
    };
    cb.onLocalsUpdated = [this](const std::vector<forge::debugger::VariableEntry>& locals) {
        QMetaObject::invokeMethod(
            this, [this, locals]() { debuggerWidget_->setLocals(locals); },
            Qt::QueuedConnection);
    };
    cb.onExpressionEvaluated = [this](const std::string& expr,
                                      const forge::debugger::VariableEntry& result) {
        const QString qExpr = QString::fromStdString(expr);
        QMetaObject::invokeMethod(
            this,
            [this, qExpr, result]() { debuggerWidget_->setExpressionResult(qExpr, result); },
            Qt::QueuedConnection);
    };
    cb.onBreakpointUpdated = [this](const forge::debugger::BreakpointInfo& updated) {
        QMetaObject::invokeMethod(
            this,
            [this, updated]() {
                bool found = false;
                for (auto& bp : breakpoints_) {
                    if (bp.filePath == updated.filePath && bp.line == updated.line) {
                        bp = updated;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    breakpoints_.push_back(updated);
                }
                debuggerWidget_->setBreakpoints(breakpoints_);
                syncEditorBreakpointMarkers(QString::fromStdString(updated.filePath));
            },
            Qt::QueuedConnection);
    };
    cb.onLocationChanged = [this](const forge::debugger::DebugFrameLocation& loc) {
        QMetaObject::invokeMethod(
            this,
            [this, loc]() {
                debuggerWidget_->setLocation(loc);
                if (loc.line == 0 || loc.file.empty()) {
                    clearAllExecutionLineMarkers();
                } else {
                    setExecutionLineInEditors(loc.file, loc.line);
                }
            },
            Qt::QueuedConnection);
    };
    cb.onTargetTerminated = [this](const std::string& reason, int exitCode) {
        const QString qReason = QString::fromStdString(reason);
        const QString msg = QStringLiteral("Target terminated (%1, exit=%2)")
                                .arg(qReason)
                                .arg(exitCode);
        const bool isCrashPause = qReason.startsWith(QStringLiteral("signal-received:"));
        QMetaObject::invokeMethod(
            this,
            [this, msg, isCrashPause]() {
                debuggerWidget_->appendLog(msg, isCrashPause);
                statusBar()->showMessage(msg, 5000);
                if (!isCrashPause) {
                    clearAllExecutionLineMarkers();
                    onStopDebugRequested();
                }
            },
            Qt::QueuedConnection);
    };
    cb.onSessionEnded = [this](int exitCode, int termSignal) {
        const QString msg = QStringLiteral("Debug session ended (exit=%1, signal=%2)")
                                .arg(exitCode)
                                .arg(termSignal);
        QMetaObject::invokeMethod(
            this,
            [this, msg]() {
                clearAllExecutionLineMarkers();
                debuggerWidget_->setLocation(forge::debugger::DebugFrameLocation{});
                debuggerWidget_->appendLog(msg);
                updateDebuggerActionStates();
            },
            Qt::QueuedConnection);
    };

    std::string err;
    if (!debuggerAdapter_->startSession(cfg, std::move(cb), err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
        QMessageBox::warning(this, QStringLiteral("Debugger"), QString::fromStdString(err));
        updateDebuggerActionStates();
    } else {
        bottomTabs_->setCurrentWidget(debuggerWidget_);
        updateDebuggerActionStates();
    }
}

void MainWindow::onContinueDebugRequested() {
    std::string err;
    if (!debuggerAdapter_->continueExecution(err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
    }
}

void MainWindow::onPauseDebugRequested() {
    std::string err;
    if (!debuggerAdapter_->pauseExecution(err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
    }
}

void MainWindow::onStepOverRequested() {
    std::string err;
    if (!debuggerAdapter_->stepOver(err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
    }
}

void MainWindow::onStepIntoRequested() {
    std::string err;
    if (!debuggerAdapter_->stepInto(err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
    }
}

void MainWindow::onStepOutRequested() {
    std::string err;
    if (!debuggerAdapter_->stepOut(err)) {
        debuggerWidget_->appendLog(QString::fromStdString(err), true);
    }
}

void MainWindow::onStopDebugRequested() {
    debuggerAdapter_->stopSession();
    clearAllExecutionLineMarkers();
    debuggerWidget_->setLocation(forge::debugger::DebugFrameLocation{});
    debuggerWidget_->setCallStack({});
    debuggerWidget_->setLocals({});
    updateDebuggerActionStates();
}

void MainWindow::onToggleBreakpointAtCursorRequested() {
    const int tabIdx = editorTabs_->currentIndex();
    auto* editor = editorAt(tabIdx);
    if (editor == nullptr) {
        return;
    }
    const QString filePath = editorTabs_->tabToolTip(tabIdx);
    const int line = editor->cursorLine();
    if (!filePath.isEmpty() && line > 0) {
        toggleBreakpointAt(filePath, static_cast<quint32>(line));
    }
}

void MainWindow::toggleBreakpointAt(const QString& filePath, quint32 line) {
    if (filePath.isEmpty() || line == 0) {
        return;
    }
    const std::string pathStr = filePath.toStdString();
    for (auto it = breakpoints_.begin(); it != breakpoints_.end(); ++it) {
        if (it->filePath == pathStr && it->line == line) {
            breakpoints_.erase(it);
            if (isDebuggingActive()) {
                std::string err;
                if (!debuggerAdapter_->removeBreakpoint(pathStr, line, err)) {
                    debuggerWidget_->appendLog(QString::fromStdString(err), true);
                }
            }
            debuggerWidget_->setBreakpoints(breakpoints_);
            syncEditorBreakpointMarkers(filePath);
            return;
        }
    }

    forge::debugger::BreakpointInfo info;
    info.filePath = pathStr;
    info.line = line;
    info.enabled = true;
    info.status = forge::debugger::BreakpointStatus::Pending;
    breakpoints_.push_back(info);

    if (isDebuggingActive()) {
        std::string err;
        if (!debuggerAdapter_->addBreakpoint(
                forge::debugger::BreakpointSpec{pathStr, line, true}, err)) {
            debuggerWidget_->appendLog(QString::fromStdString(err), true);
        }
    }
    debuggerWidget_->setBreakpoints(breakpoints_);
    syncEditorBreakpointMarkers(filePath);
}

std::vector<forge::debugger::BreakpointInfo> MainWindow::breakpoints() const {
    return breakpoints_;
}

void MainWindow::updateDebuggerActionStates() {
    using State = forge::debugger::DebuggerState;
    const State dbgState = debuggerAdapter_ ? debuggerAdapter_->state() : State::Idle;
    const bool dbgActive = isDebuggingActive();
    const bool paused = (dbgState == State::Paused);
    const bool running = (dbgState == State::Running);

    if (debugAction_) {
        debugAction_->setText(paused ? QStringLiteral("Continue Debugging")
                                     : QStringLiteral("Start / Continue Debugging"));
        debugAction_->setEnabled(!dbgActive || paused);
    }
    if (debugPauseAction_) {
        debugPauseAction_->setEnabled(running);
    }
    if (debugStepOverAction_) {
        debugStepOverAction_->setEnabled(paused);
    }
    if (debugStepIntoAction_) {
        debugStepIntoAction_->setEnabled(paused);
    }
    if (debugStepOutAction_) {
        debugStepOutAction_->setEnabled(paused);
    }
    if (stopAction_) {
        stopAction_->setEnabled(activeBuildJobId_ != 0 || activeExecutionJobId_ != 0 || dbgActive);
    }
}

void MainWindow::syncEditorBreakpointMarkers(const QString& filePath) {
    const int idx = findTabIndexForPath(filePath);
    if (idx < 0) {
        return;
    }
    auto* editor = editorAt(idx);
    if (editor == nullptr) {
        return;
    }
    editor->clearAllBreakpointMarkers();
    const std::string targetPath = filePath.toStdString();
    for (const auto& bp : breakpoints_) {
        if (bp.filePath == targetPath) {
            editor::BreakpointMarkerState markerState = editor::BreakpointMarkerState::Pending;
            switch (bp.status) {
            case forge::debugger::BreakpointStatus::Pending:
                markerState = editor::BreakpointMarkerState::Pending;
                break;
            case forge::debugger::BreakpointStatus::Verified:
                markerState = editor::BreakpointMarkerState::Verified;
                break;
            case forge::debugger::BreakpointStatus::Unresolved:
                markerState = editor::BreakpointMarkerState::Unresolved;
                break;
            case forge::debugger::BreakpointStatus::Invalid:
                markerState = editor::BreakpointMarkerState::Invalid;
                break;
            }
            editor->setBreakpointMarker(static_cast<int>(bp.line), markerState);
        }
    }
}

void MainWindow::syncAllEditorBreakpointMarkers() {
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (editorAt(i) != nullptr) {
            syncEditorBreakpointMarkers(editorTabs_->tabToolTip(i));
        }
    }
}

void MainWindow::clearAllExecutionLineMarkers() {
    activeDebugFile_.clear();
    activeDebugLine_ = 0;
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* ed = editorAt(i)) {
            ed->setExecutionLine(0);
        }
    }
}

void MainWindow::setExecutionLineInEditors(const std::string& filePath, std::uint32_t line) {
    activeDebugFile_ = filePath;
    activeDebugLine_ = line;
    const QString qPath = QString::fromStdString(filePath);
    const QFileInfo targetInfo(qPath);
    const QString canonicalTarget = targetInfo.canonicalFilePath();

    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* ed = editorAt(i)) {
            const QString tabPath = editorTabs_->tabToolTip(i);
            const QFileInfo tabInfo(tabPath);
            if (tabPath == qPath ||
                (!canonicalTarget.isEmpty() && tabInfo.canonicalFilePath() == canonicalTarget)) {
                editorTabs_->setCurrentIndex(i);
                ed->setExecutionLine(static_cast<int>(line));
            } else {
                ed->setExecutionLine(0);
            }
        }
    }
}

editor::IEditorView* MainWindow::currentEditor() const {
    return editorAt(editorTabs_->currentIndex());
}

execution::BuildOutputWidget* MainWindow::buildOutputPanel() const noexcept {
    return buildOutputWidget_;
}

execution::RunOutputWidget* MainWindow::runOutputPanel() const noexcept {
    return runOutputWidget_;
}

debugger::DebuggerWidget* MainWindow::debuggerPanel() const noexcept {
    return debuggerWidget_;
}

git::GitPanelWidget* MainWindow::gitPanel() const noexcept {
    return gitPanelWidget_;
}

collab::CollabPanelWidget* MainWindow::collabPanel() const noexcept {
    return collabPanelWidget_;
}

void MainWindow::applyRemoteFileOp(const forge::collab::CollabFileOp& op) {
    if (!workspaceManager_.isOpen()) {
        return;
    }
    const bool isSelf = collabClient_ && (op.authorUserId == collabClient_->userId());
    if (collabPanelWidget_) {
        collabPanelWidget_->appendLog(
            QStringLiteral("File op: %1 %2%3")
                .arg(QString::fromUtf8(forge::collab::toString(op.kind)))
                .arg(QString::fromStdString(op.path))
                .arg(op.newPath.empty() ? QString()
                                        : QStringLiteral(" -> ") + QString::fromStdString(op.newPath)));
    }
    if (isSelf) {
        return;
    }

    const auto root = workspaceManager_.current().rootPath;
    std::error_code ec;
    const auto absPath = root / std::filesystem::path(op.path);

    if (op.kind == forge::collab::FileOpKind::CreateFile) {
        if (!std::filesystem::exists(absPath, ec)) {
            (void)workspaceManager_.createFile(absPath.parent_path(),
                                               absPath.filename().string());
            refreshExplorer();
        }
    } else if (op.kind == forge::collab::FileOpKind::CreateDir) {
        if (!std::filesystem::exists(absPath, ec)) {
            (void)workspaceManager_.createDirectory(absPath.parent_path(),
                                                    absPath.filename().string());
            refreshExplorer();
        }
    } else if (op.kind == forge::collab::FileOpKind::Rename) {
        const auto absNew = root / std::filesystem::path(op.newPath);
        if (std::filesystem::exists(absPath, ec) && !std::filesystem::exists(absNew, ec)) {
            std::filesystem::create_directories(absNew.parent_path(), ec);
            std::filesystem::rename(absPath, absNew, ec);
            if (!ec) {
                const QString oldQ = QString::fromStdString(absPath.string());
                const QString newQ = QString::fromStdString(absNew.string());
                const int tabIdx = findTabIndexForPath(oldQ);
                if (tabIdx >= 0) {
                    editorTabs_->setTabToolTip(tabIdx, newQ);
                    if (auto* ed = editorAt(tabIdx)) {
                        ed->configureForFile(newQ);
                    }
                    updateTabTitle(tabIdx);
                }
                refreshExplorer();
            }
        }
    } else if (op.kind == forge::collab::FileOpKind::Delete) {
        const QString targetQ = QString::fromStdString(absPath.string());
        const int tabIdx = findTabIndexForPath(targetQ);
        if (tabIdx >= 0) {
            if (auto* ed = editorAt(tabIdx); ed && ed->isModified()) {
                if (collabPanelWidget_) {
                    collabPanelWidget_->appendLog(
                        QStringLiteral("Preserved unsaved local changes for remotely deleted file: %1")
                            .arg(QString::fromStdString(op.path)),
                        true);
                }
                return;
            }
            QWidget* widget = editorTabs_->widget(tabIdx);
            editorTabs_->removeTab(tabIdx);
            widget->deleteLater();
        }
        if (std::filesystem::exists(absPath, ec)) {
            (void)workspaceManager_.deleteEntry(absPath);
            refreshExplorer();
        }
    }
}

forge::collab::CollabClient* MainWindow::collabClient() const noexcept {
    return collabClient_.get();
}

forge::collab::CollabServer* MainWindow::collabServer() const noexcept {
    return collabServer_.get();
}

QString MainWindow::hostedWorkspaceId() const {
    return hostedWorkspaceId_;
}

QString MainWindow::hostedEditorInviteToken() const {
    return hostedEditorToken_;
}

QString MainWindow::hostedViewerInviteToken() const {
    return hostedViewerToken_;
}

void MainWindow::onHostCollabSessionRequested(bool showDialog) {
    if (!workspaceManager_.isOpen()) {
        if (showDialog) {
            QMessageBox::information(this, QStringLiteral("Host Collaboration Session"),
                                     QStringLiteral("Open a workspace first."));
        }
        return;
    }

    if (!collabServer_->isListening() && !collabServer_->start(QHostAddress::LocalHost, 0)) {
        if (showDialog) {
            QMessageBox::warning(this, QStringLiteral("Host Collaboration Session"),
                                 QStringLiteral("Failed to start WebSocket collaboration server."));
        }
        return;
    }

    const std::string dirName = workspaceManager_.current().rootPath.filename().string();
    const std::string wsName = dirName.empty() ? "FORGE Workspace" : dirName;
    const auto wsRes = collabServer_->sessionManager().createWorkspace(wsName, "Host");
    if (!wsRes.ok) {
        return;
    }

    const auto hostInv = collabServer_->sessionManager().createInvitation(
        wsRes.workspaceId, wsRes.ownerUserId, forge::collab::ParticipantRole::Host,
        std::chrono::seconds(3600));
    const auto editorInv = collabServer_->sessionManager().createInvitation(
        wsRes.workspaceId, wsRes.ownerUserId, forge::collab::ParticipantRole::Editor,
        std::chrono::seconds(3600));
    const auto viewerInv = collabServer_->sessionManager().createInvitation(
        wsRes.workspaceId, wsRes.ownerUserId, forge::collab::ParticipantRole::Viewer,
        std::chrono::seconds(3600));
    if (!hostInv.ok || !editorInv.ok || !viewerInv.ok) {
        return;
    }

    hostedWorkspaceId_ = QString::fromStdString(wsRes.workspaceId);
    hostedEditorToken_ = QString::fromStdString(editorInv.invitation.token);
    hostedViewerToken_ = QString::fromStdString(viewerInv.invitation.token);
    collabServer_->sessionManager().setWorkspaceRoot(
        wsRes.workspaceId, workspaceManager_.current().rootPath);

    joinCollabSession(collabServer_->url(), wsRes.workspaceId, hostInv.invitation.token,
                      "Host", wsRes.ownerUserId);
    if (leaveCollabAction_) {
        leaveCollabAction_->setEnabled(true);
    }

    if (showDialog) {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Collaboration Session Hosted"));
        auto* layout = new QVBoxLayout(&dlg);
        auto* info = new QPlainTextEdit(&dlg);
        info->setReadOnly(true);
        info->setPlainText(
            QStringLiteral("Server URL: %1\nWorkspace ID: %2\n\nEditor Invite Token:\n%3\n\n"
                           "Viewer Invite Token:\n%4")
                .arg(collabServer_->url().toString(), hostedWorkspaceId_,
                     hostedEditorToken_, hostedViewerToken_));
        info->setMinimumSize(480, 180);
        layout->addWidget(info);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dlg);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        layout->addWidget(buttons);
        dlg.exec();
    }
}

void MainWindow::onJoinCollabSessionRequested() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Join Collaboration Session"));
    auto* form = new QFormLayout(&dlg);

    auto* urlEdit = new QLineEdit(QStringLiteral("ws://127.0.0.1:"), &dlg);
    auto* wsEdit = new QLineEdit(&dlg);
    auto* tokenEdit = new QLineEdit(&dlg);
    auto* nameEdit = new QLineEdit(QStringLiteral("Collaborator"), &dlg);

    form->addRow(QStringLiteral("Server URL:"), urlEdit);
    form->addRow(QStringLiteral("Workspace ID:"), wsEdit);
    form->addRow(QStringLiteral("Invite Token:"), tokenEdit);
    form->addRow(QStringLiteral("Display Name:"), nameEdit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        joinCollabSession(QUrl(urlEdit->text().trimmed()),
                          wsEdit->text().trimmed().toStdString(),
                          tokenEdit->text().trimmed().toStdString(),
                          nameEdit->text().trimmed().toStdString());
        if (leaveCollabAction_) {
            leaveCollabAction_->setEnabled(true);
        }
    }
}

void MainWindow::onLeaveCollabSessionRequested() {
    if (collabClient_) {
        collabClient_->disconnectFromSession();
    }
    if (collabServer_ && collabServer_->isListening()) {
        collabServer_->stop();
    }
    for (int i = 0; i < editorTabs_->count(); ++i) {
        if (auto* ed = editorAt(i)) {
            ed->setReadOnly(false);
            ed->clearRemoteCursorIndicators();
        }
    }
    if (leaveCollabAction_) {
        leaveCollabAction_->setEnabled(false);
    }
    if (statusCollabLabel_) {
        statusCollabLabel_->setText(QStringLiteral("Collab: Off"));
    }
    statusBar()->showMessage(QStringLiteral("Left collaboration session."), 3000);
}

void MainWindow::joinCollabSession(const QUrl& serverUrl,
                                   const std::string& workspaceId,
                                   const std::string& inviteToken,
                                   const std::string& displayName,
                                   const std::string& userIdHint) {
    if (collabClient_) {
        collabClient_->connectAndJoin(serverUrl, workspaceId, inviteToken, displayName, userIdHint);
    }
}

std::string MainWindow::relativeDocIdForPath(const QString& filePath) const {
    if (!workspaceManager_.isOpen()) {
        return QFileInfo(filePath).fileName().toStdString();
    }
    std::error_code ec;
    const auto rel = std::filesystem::relative(
        std::filesystem::path(filePath.toStdString()),
        workspaceManager_.current().rootPath, ec);
    if (ec || rel.empty()) {
        return QFileInfo(filePath).fileName().toStdString();
    }
    return rel.generic_string();
}

void MainWindow::refreshGitStatus() {
    if (!workspaceManager_.isOpen() || !gitService_ || !gitPanelWidget_) {
        gitRepoRoot_.clear();
        if (statusGitLabel_) {
            statusGitLabel_->setText(QStringLiteral("Git: -"));
        }
        return;
    }

    const auto root = workspaceManager_.current().rootPath;
    gitService_->refreshStatusAsync(root, [this](const forge::git::GitRepoStatus& status) {
        QMetaObject::invokeMethod(
            this,
            [this, status]() {
                if (status.isRepository) {
                    gitRepoRoot_ = std::filesystem::path(status.repoRoot);
                    const QString branchText = status.branch.empty()
                                                   ? QStringLiteral("(initial)")
                                                   : QString::fromStdString(status.branch);
                    statusGitLabel_->setText(QStringLiteral("Git: %1").arg(branchText));
                } else {
                    gitRepoRoot_.clear();
                    statusGitLabel_->setText(QStringLiteral("Git: none"));
                }
                gitPanelWidget_->setRepoStatus(status);
            },
            Qt::QueuedConnection);
    });
}

bool MainWindow::isBuildActive() const noexcept {
    return activeBuildJobId_ != 0;
}

bool MainWindow::isExecutionActive() const noexcept {
    return activeExecutionJobId_ != 0;
}

bool MainWindow::isDebuggingActive() const noexcept {
    return debuggerAdapter_ && debuggerAdapter_->isActive();
}

const std::filesystem::path& MainWindow::lastBuiltExecutable() const noexcept {
    return lastBuiltExecutable_;
}

} // namespace forge::app
