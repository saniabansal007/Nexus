#include "app/MainWindow.hpp"
#include "app/debugger/DebuggerWidget.hpp"
#include "app/editor/IEditorView.hpp"
#include "app/execution/BuildOutputWidget.hpp"
#include "app/execution/RunOutputWidget.hpp"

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
};

QTEST_MAIN(ForgeUiWorkflowTest)
#include "ui_workflow_test.moc"
