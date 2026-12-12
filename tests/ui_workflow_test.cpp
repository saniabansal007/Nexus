#include "app/MainWindow.hpp"
#include "app/editor/IEditorView.hpp"
#include "app/execution/BuildOutputWidget.hpp"
#include "app/execution/RunOutputWidget.hpp"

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
};

QTEST_MAIN(ForgeUiWorkflowTest)
#include "ui_workflow_test.moc"
