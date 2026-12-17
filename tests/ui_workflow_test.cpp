#include "app/MainWindow.hpp"
#include "app/collab/CollabPanelWidget.hpp"
#include "app/debugger/DebuggerWidget.hpp"
#include "app/editor/IEditorView.hpp"
#include "app/execution/BuildOutputWidget.hpp"
#include "app/execution/RunOutputWidget.hpp"
#include "app/git/GitPanelWidget.hpp"
#include "collab/CollabServer.hpp"

#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <filesystem>
#include <fstream>

class ForgeUiWorkflowTest final : public QObject {
    Q_OBJECT

private slots:
    void fullOpenBuildFixRunWithInputWorkflow() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        const auto mainCpp = root / "main.cpp";
        {
            std::ofstream out(mainCpp);
            out << "#include <iostream>\n"
                   "int main() {\n"
                   "    int broken = ;\n"
                   "    return 0;\n"
                   "}\n";
        }

        forge::app::MainWindow window;
        QVERIFY(window.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(root)));
        QVERIFY(window.openFileInEditor(QString::fromStdString(mainCpp.string())));
        QVERIFY(window.currentEditor() != nullptr);

        // 1. Build with syntax error and verify structured diagnostics + failure status.
        window.onBuildCurrentFileRequested();
        QVERIFY(QTest::qWaitFor([&]() { return !window.isBuildActive(); }, 15'000));

        QVERIFY(window.buildOutputPanel()->diagnosticCount() >= 1);
        QVERIFY(window.buildOutputPanel()->statusText().contains(QStringLiteral("FAILED")));
        QVERIFY(window.lastBuiltExecutable().empty());

        // 2. Fix the code in the editor, save it, and rebuild.
        window.currentEditor()->setText(QStringLiteral(
            "#include <iostream>\n"
            "#include <string>\n"
            "int main() {\n"
            "    std::cout << \"NAME?> \" << std::flush;\n"
            "    std::string name;\n"
            "    if (std::getline(std::cin, name)) {\n"
            "        std::cout << \"GREETING:\" << name << \"\\n\";\n"
            "    }\n"
            "    return 0;\n"
            "}\n"));
        QVERIFY(window.saveCurrentFile());

        window.onBuildCurrentFileRequested();
        QVERIFY(QTest::qWaitFor([&]() { return !window.isBuildActive(); }, 15'000));

        QCOMPARE(window.buildOutputPanel()->diagnosticCount(), 0);
        QVERIFY(window.buildOutputPanel()->statusText().contains(QStringLiteral("Build succeeded (exit 0")));
        QVERIFY(std::filesystem::exists(window.lastBuiltExecutable()));

        // 3. Run the built program, provide interactive stdin, and verify output.
        window.onRunBuiltExecutableRequested();
        QVERIFY(QTest::qWaitFor(
            [&]() {
                return window.runOutputPanel()->outputText().contains(QStringLiteral("NAME?> "));
            },
            5'000));

        window.runOutputPanel()->submitStdinText(QStringLiteral("FORGE_UI"));
        QVERIFY(QTest::qWaitFor([&]() { return !window.isExecutionActive(); }, 5'000));

        const QString runOut = window.runOutputPanel()->outputText();
        QVERIFY(runOut.contains(QStringLiteral("GREETING:FORGE_UI")));
        QVERIFY(window.runOutputPanel()->statusText().contains(QStringLiteral("exit 0")));
    }

    void debugMultiFunctionLoopWorkflow() {
        if (QStandardPaths::findExecutable(QStringLiteral("gdb")).isEmpty()) {
            QSKIP("gdb binary not installed in PATH");
        }

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        const auto mainCpp = root / "loop_debug.cpp";
        {
            std::ofstream out(mainCpp);
            out << "#include <iostream>\n"
                   "int doubleVal(int v) {\n"
                   "    int r = v * 2;\n"
                   "    return r;\n"
                   "}\n"
                   "int sumLoop(int n) {\n"
                   "    int acc = 0;\n"
                   "    for (int i = 1; i <= n; ++i) {\n"
                   "        acc += doubleVal(i);\n"
                   "    }\n"
                   "    return acc;\n"
                   "}\n"
                   "int main() {\n"
                   "    int ans = sumLoop(3);\n"
                   "    std::cout << ans << \"\\n\";\n"
                   "    return 0;\n"
                   "}\n";
        }

        forge::app::MainWindow window;
        QVERIFY(window.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(root)));
        const QString filePath = QString::fromStdString(mainCpp.string());
        QVERIFY(window.openFileInEditor(filePath));

        // Toggle breakpoints at line 14 (main) and line 9 (loop body), plus an invalid line 999.
        window.toggleBreakpointAt(filePath, 14);
        window.toggleBreakpointAt(filePath, 9);
        window.toggleBreakpointAt(filePath, 999);
        QCOMPARE(window.debuggerPanel()->breakpointCount(), 3);

        window.onStartDebugRequested();
        const bool bpsReady = QTest::qWaitFor([&]() {
            const auto bps = window.breakpoints();
            bool hasVerified = false;
            bool hasInvalid = false;
            for (const auto& bp : bps) {
                if (bp.line == 14 && bp.status == forge::debugger::BreakpointStatus::Verified) {
                    hasVerified = true;
                }
                if (bp.line == 999 && bp.status == forge::debugger::BreakpointStatus::Invalid) {
                    hasInvalid = true;
                }
            }
            return hasVerified && hasInvalid;
        }, 15'000);
        QVERIFY2(bpsReady, qPrintable(QStringLiteral("Debugger log:\n%1\nBuild status: %2")
                                          .arg(window.debuggerPanel()->logText())
                                          .arg(window.buildOutputPanel()->statusText())));

        // Should pause at main:14 first.
        QVERIFY(QTest::qWaitFor([&]() {
            return window.currentEditor() != nullptr && window.currentEditor()->cursorLine() == 14;
        }, 5'000));

        // Step into sumLoop.
        window.onStepIntoRequested();
        QVERIFY(QTest::qWaitFor([&]() {
            return window.currentEditor()->cursorLine() >= 6 &&
                   window.currentEditor()->cursorLine() <= 8;
        }, 5'000));

        // Continue to loop breakpoint at line 9, then step into doubleVal (lines 2-4).
        window.onContinueDebugRequested();
        QVERIFY(QTest::qWaitFor([&]() {
            return window.currentEditor()->cursorLine() == 9;
        }, 5'000));

        window.onStepIntoRequested();
        QVERIFY(QTest::qWaitFor([&]() {
            return window.currentEditor()->cursorLine() >= 2 &&
                   window.currentEditor()->cursorLine() <= 4;
        }, 5'000));

        // Step out back to sumLoop, then stop debugging cleanly.
        window.onStepOutRequested();
        QVERIFY(QTest::qWaitFor([&]() {
            return window.currentEditor()->cursorLine() >= 8 &&
                   window.currentEditor()->cursorLine() <= 10;
        }, 5'000));

        window.onStopDebugRequested();
        QVERIFY(QTest::qWaitFor([&]() { return !window.isDebuggingActive(); }, 5'000));
    }

    void debugInspectionNestedFramesArraysAndCrashWorkflow() {
        if (QStandardPaths::findExecutable(QStringLiteral("gdb")).isEmpty()) {
            QSKIP("gdb binary not installed in PATH");
        }

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());
        const auto mainCpp = root / "inspect_ui.cpp";
        {
            std::ofstream out(mainCpp);
            out << "#include <csignal>\n"
                   "int leaf(int n) {\n"
                   "    int arr[3] = {7, 8, 9};\n"
                   "    int total = arr[0] + n;\n"
                   "    std::raise(SIGSEGV);\n"
                   "    return total;\n"
                   "}\n"
                   "int caller(int x) {\n"
                   "    int scaled = x * 2;\n"
                   "    return leaf(scaled);\n"
                   "}\n"
                   "int main() {\n"
                   "    return caller(5);\n"
                   "}\n";
        }

        forge::app::MainWindow window;
        QVERIFY(window.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(root)));
        const QString filePath = QString::fromStdString(mainCpp.string());
        QVERIFY(window.openFileInEditor(filePath));

        // Break at line 5 inside leaf(int) before SIGSEGV.
        window.toggleBreakpointAt(filePath, 5);
        window.onStartDebugRequested();

        // Wait for pause at leaf:5 and verify call stack, locals, array, and location.
        QVERIFY(QTest::qWaitFor([&]() {
            return window.debuggerPanel()->callStackCount() >= 3 &&
                   window.debuggerPanel()->localsCount() >= 3 &&
                   window.debuggerPanel()->locationText().contains(QStringLiteral("leaf"));
        }, 15'000));

        QCOMPARE(window.debuggerPanel()->frameFunctionAt(0), QStringLiteral("leaf"));
        QCOMPARE(window.debuggerPanel()->frameFunctionAt(1), QStringLiteral("caller"));
        QCOMPARE(window.debuggerPanel()->frameFunctionAt(2), QStringLiteral("main"));
        QVERIFY(window.debuggerPanel()->localValueFor(QStringLiteral("arr"))
                    .contains(QStringLiteral("7, 8, 9")));
        QCOMPARE(window.debuggerPanel()->localValueFor(QStringLiteral("total")),
                 QStringLiteral("17"));

        // Evaluate selected variable/array element and an unavailable variable.
        window.debuggerPanel()->submitExpression(QStringLiteral("arr[1]"));
        QVERIFY(QTest::qWaitFor([&]() {
            return window.debuggerPanel()->selectedValueText().contains(
                QStringLiteral("arr[1] = 8"));
        }, 5'000));

        window.debuggerPanel()->submitExpression(QStringLiteral("nonexistent_var"));
        QVERIFY(QTest::qWaitFor([&]() {
            return window.debuggerPanel()->selectedValueText().contains(
                QStringLiteral("[Unavailable]"));
        }, 5'000));

        // Continue into SIGSEGV crash and verify error banner + state are shown.
        window.onContinueDebugRequested();
        QVERIFY(QTest::qWaitFor([&]() {
            return window.debuggerPanel()->errorText().contains(QStringLiteral("SIGSEGV"));
        }, 5'000));

        window.onStopDebugRequested();
        QVERIFY(QTest::qWaitFor([&]() { return !window.isDebuggingActive(); }, 5'000));
    }

    void gitEditDiffStageCommitWorkflow() {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git executable not installed in PATH");
        }

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto runGit = [&](const QStringList& args) {
            QProcess p;
            p.setWorkingDirectory(tempDir.path());
            p.start(QStringLiteral("git"), args);
            return p.waitForFinished(10'000) && p.exitCode() == 0;
        };

        QVERIFY(runGit({"init", "-b", "main"}));
        QVERIFY(runGit({"config", "user.name", "FORGE UI"}));
        QVERIFY(runGit({"config", "user.email", "ui@forge.local"}));

        const std::filesystem::path root(tempDir.path().toStdString());
        const auto fileCpp = root / "sample.cpp";
        {
            std::ofstream out(fileCpp);
            out << "int value() { return 1; }\n";
        }
        QVERIFY(runGit({"add", "sample.cpp"}));
        QVERIFY(runGit({"commit", "-m", "initial ui commit"}));

        forge::app::MainWindow window;
        QVERIFY(window.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(root)));
        QVERIFY(QTest::qWaitFor([&]() {
            return window.gitPanel()->branchText().contains(QStringLiteral("main")) &&
                   window.gitPanel()->commitCount() == 1;
        }, 5'000));

        // Edit sample.cpp in editor and save it -> Git panel updates with M indicator.
        const QString qFile = QString::fromStdString(fileCpp.string());
        QVERIFY(window.openFileInEditor(qFile));
        window.currentEditor()->setText(QStringLiteral("int value() { return 42; }\n"));
        QVERIFY(window.saveCurrentFile());

        QVERIFY(QTest::qWaitFor([&]() {
            return window.gitPanel()->changeCount() == 1 &&
                   window.gitPanel()->fileStatusSummary(QStringLiteral("sample.cpp")) ==
                       QStringLiteral(" M");
        }, 5'000));

        // View diff for sample.cpp.
        window.gitPanel()->requestDiffFile(QStringLiteral("sample.cpp"), false, false);
        QVERIFY(QTest::qWaitFor([&]() {
            return window.gitPanel()->diffText().contains(QStringLiteral("+int value() { return 42; }"));
        }, 5'000));

        // Stage sample.cpp -> staged indicator M .
        emit window.gitPanel()->stageRequested(QStringLiteral("sample.cpp"));
        QVERIFY(QTest::qWaitFor([&]() {
            return window.gitPanel()->fileStatusSummary(QStringLiteral("sample.cpp")) ==
                   QStringLiteral("M ");
        }, 5'000));

        // Commit with a message -> clean working tree & new commit in History.
        window.gitPanel()->submitCommit(QStringLiteral("return 42 from value"));
        QVERIFY(QTest::qWaitFor([&]() {
            return window.gitPanel()->changeCount() == 0 &&
                   window.gitPanel()->commitCount() == 2 &&
                   window.gitPanel()->latestCommitSubject() ==
                       QStringLiteral("return 42 from value");
        }, 5'000));
    }

    void twoForgeWindowsEditSameFileCollaboratively() {
        forge::collab::CollabServer server;
        QVERIFY(server.start(QHostAddress::LocalHost, 0));
        const auto ws = server.sessionManager().createWorkspace("Two-Window WS", "Alice");
        const auto inv = server.sessionManager().createInvitation(
            ws.workspaceId, ws.ownerUserId, forge::collab::ParticipantRole::Editor,
            std::chrono::seconds(300));
        QVERIFY(inv.ok);

        QTemporaryDir dirA;
        QTemporaryDir dirB;
        QVERIFY(dirA.isValid() && dirB.isValid());
        const auto fileA = std::filesystem::path(dirA.path().toStdString()) / "shared.cpp";
        const auto fileB = std::filesystem::path(dirB.path().toStdString()) / "shared.cpp";
        {
            std::ofstream outA(fileA);
            outA << "int shared() {\n    return 1;\n}\n";
            std::ofstream outB(fileB);
            outB << "int shared() {\n    return 1;\n}\n";
        }

        forge::app::MainWindow winA;
        forge::app::MainWindow winB;
        QVERIFY(winA.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirA.path().toStdString())));
        QVERIFY(winB.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirB.path().toStdString())));

        QVERIFY(winA.openFileInEditor(QString::fromStdString(fileA.string())));
        winA.joinCollabSession(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
        QVERIFY(QTest::qWaitFor([&]() { return winA.collabClient()->isAuthenticated(); }, 5'000));

        QVERIFY(winB.openFileInEditor(QString::fromStdString(fileB.string())));
        winB.joinCollabSession(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
        QVERIFY(QTest::qWaitFor([&]() { return winB.collabClient()->isAuthenticated(); }, 5'000));

        // Edit in winA's editor and verify winB's editor receives the update.
        winA.currentEditor()->setText(QStringLiteral("// Edited by Alice\nint shared() {\n    return 1;\n}\n"));
        QVERIFY(QTest::qWaitFor([&]() {
            return winB.currentEditor()->text().contains(QStringLiteral("// Edited by Alice"));
        }, 5'000));

        // Edit in winB's editor and verify both FORGE windows converge to identical text.
        winB.currentEditor()->setText(winB.currentEditor()->text() + QStringLiteral("// Edited by Bob\n"));
        QVERIFY(QTest::qWaitFor([&]() {
            return winA.currentEditor()->text() == winB.currentEditor()->text() &&
                   winA.currentEditor()->text().contains(QStringLiteral("// Edited by Bob"));
        }, 5'000));
    }

    void hostAndLeaveCollabSessionFromMainWindow() {
        QTemporaryDir dirHost;
        QTemporaryDir dirPeer;
        QVERIFY(dirHost.isValid() && dirPeer.isValid());
        const auto fileHost = std::filesystem::path(dirHost.path().toStdString()) / "live.cpp";
        const auto filePeer = std::filesystem::path(dirPeer.path().toStdString()) / "live.cpp";
        {
            std::ofstream outH(fileHost);
            outH << "int live = 0;\n";
            std::ofstream outP(filePeer);
            outP << "int live = 0;\n";
        }

        forge::app::MainWindow hostWin;
        QVERIFY(hostWin.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirHost.path().toStdString())));
        QVERIFY(hostWin.openFileInEditor(QString::fromStdString(fileHost.string())));
        hostWin.onHostCollabSessionRequested(false);
        QVERIFY(QTest::qWaitFor([&]() {
            return hostWin.collabServer()->isListening() &&
                   hostWin.collabClient()->isAuthenticated() &&
                   !hostWin.hostedEditorInviteToken().isEmpty();
        }, 5'000));

        forge::app::MainWindow peerWin;
        QVERIFY(peerWin.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirPeer.path().toStdString())));
        QVERIFY(peerWin.openFileInEditor(QString::fromStdString(filePeer.string())));
        peerWin.joinCollabSession(
            hostWin.collabServer()->url(),
            hostWin.hostedWorkspaceId().toStdString(),
            hostWin.hostedEditorInviteToken().toStdString(),
            "Peer");
        QVERIFY(QTest::qWaitFor([&]() { return peerWin.collabClient()->isAuthenticated(); }, 5'000));

        hostWin.currentEditor()->setText(QStringLiteral("int live = 99;\n"));
        QVERIFY(QTest::qWaitFor([&]() {
            return peerWin.currentEditor()->text() == QStringLiteral("int live = 99;\n");
        }, 5'000));

        hostWin.onLeaveCollabSessionRequested();
        QVERIFY(!hostWin.collabServer()->isListening());
        QVERIFY(!hostWin.collabClient()->isAuthenticated());
    }

    void collaboratorPanelShowsNamesOnlineStatusAndDistinctCursorColorsInUi() {
        QTemporaryDir dirHost;
        QTemporaryDir dirPeer;
        QVERIFY(dirHost.isValid() && dirPeer.isValid());
        const auto fileHost = std::filesystem::path(dirHost.path().toStdString()) / "one.cpp";
        const auto filePeer = std::filesystem::path(dirPeer.path().toStdString()) / "one.cpp";
        {
            std::ofstream outH(fileHost);
            outH << "int one = 1;\n";
            std::ofstream outP(filePeer);
            outP << "int one = 1;\n";
        }

        forge::app::MainWindow hostWin;
        QVERIFY(hostWin.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirHost.path().toStdString())));
        QVERIFY(hostWin.openFileInEditor(QString::fromStdString(fileHost.string())));
        hostWin.onHostCollabSessionRequested(false);
        QVERIFY(QTest::qWaitFor([&]() {
            return hostWin.collabClient()->isAuthenticated();
        }, 5'000));

        forge::app::MainWindow peerWin;
        QVERIFY(peerWin.openWorkspace(forge::workspace::WorkspaceInfo::fromPath(dirPeer.path().toStdString())));
        QVERIFY(peerWin.openFileInEditor(QString::fromStdString(filePeer.string())));
        peerWin.joinCollabSession(
            hostWin.collabServer()->url(),
            hostWin.hostedWorkspaceId().toStdString(),
            hostWin.hostedEditorInviteToken().toStdString(),
            "PeerUser");

        QVERIFY(QTest::qWaitFor([&]() {
            return hostWin.collabPanel()->collaboratorCount() >= 2 &&
                   peerWin.collabPanel()->collaboratorCount() >= 2;
        }, 5'000));

        QCOMPARE(hostWin.collabPanel()->collaboratorStatus(QStringLiteral("Host")),
                 QStringLiteral("Online"));
        QCOMPARE(hostWin.collabPanel()->collaboratorStatus(QStringLiteral("PeerUser")),
                 QStringLiteral("Online"));

        const QString hostColor = hostWin.collabPanel()->collaboratorColorHex(QStringLiteral("Host"));
        const QString peerColor =
            hostWin.collabPanel()->collaboratorColorHex(QStringLiteral("PeerUser"));
        QVERIFY(!hostColor.isEmpty() && !peerColor.isEmpty());
        QVERIFY(hostColor != peerColor);

        // Verify active file + cursor presence show in UI.
        hostWin.collabClient()->sendActiveFile("one.cpp");
        forge::collab::CursorPresence pres;
        pres.docId = "one.cpp";
        pres.line = 1;
        pres.column = 5;
        pres.selStartLine = 1;
        pres.selStartColumn = 5;
        pres.selEndLine = 1;
        pres.selEndColumn = 8;
        hostWin.collabClient()->sendPresence(pres);
        const bool gotPresence = QTest::qWaitFor([&]() {
            return peerWin.collabPanel()->collaboratorActiveFile(QStringLiteral("Host")) ==
                       QStringLiteral("one.cpp") &&
                   peerWin.collabPanel()->collaboratorCursorText(QStringLiteral("Host"))
                       .contains(QStringLiteral("sel 1:5-1:8"));
        }, 5'000);
        QVERIFY2(gotPresence, qPrintable(QStringLiteral("active=%1 cursor=%2 log=\n%3")
                                             .arg(peerWin.collabPanel()->collaboratorActiveFile(QStringLiteral("Host")))
                                             .arg(peerWin.collabPanel()->collaboratorCursorText(QStringLiteral("Host")))
                                             .arg(peerWin.collabPanel()->activityLogText())));

        // Verify remote delete does not overwrite/discard unsaved local edits in PeerUser.
        peerWin.currentEditor()->setText(QStringLiteral("// unsaved local work\n"));
        QVERIFY(peerWin.currentEditor()->isModified());
        hostWin.collabClient()->sendFileOp(forge::collab::FileOpKind::CreateFile, "one.cpp");
        hostWin.collabClient()->sendFileOp(forge::collab::FileOpKind::Delete, "one.cpp");
        QVERIFY(QTest::qWaitFor([&]() {
            return peerWin.collabPanel()->activityLogText().contains(
                QStringLiteral("Preserved unsaved local changes"));
        }, 5'000));
        QCOMPARE(peerWin.currentEditor()->text(), QStringLiteral("// unsaved local work\n"));

        hostWin.onLeaveCollabSessionRequested();
    }
};

QTEST_MAIN(ForgeUiWorkflowTest)
#include "ui_workflow_test.moc"
