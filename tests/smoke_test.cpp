#include "collab/CollabTypes.hpp"
#include "debugger/DebuggerTypes.hpp"
#include "execution/ExecutionTypes.hpp"
#include "process/ProcessTypes.hpp"
#include "terminal/TerminalConfig.hpp"
#include "workspace/WorkspaceInfo.hpp"

#include <QtTest/QtTest>

class ForgeSmokeTest final : public QObject {
    Q_OBJECT

private slots:
    void moduleVersionsAreSet() {
        QCOMPARE(forge::workspace::moduleVersion(), std::string("0.1.0"));
        QCOMPARE(forge::process::moduleVersion(), std::string("0.1.0"));
        QCOMPARE(forge::execution::moduleVersion(), std::string("0.1.0"));
        QCOMPARE(forge::terminal::moduleVersion(), std::string("0.1.0"));
        QCOMPARE(forge::debugger::moduleVersion(), std::string("0.1.0"));
        QCOMPARE(forge::collab::moduleVersion(), std::string("0.1.0"));
    }

    void workspaceRootValidation() {
        forge::workspace::WorkspaceInfo emptyWorkspace{};
        QVERIFY(!emptyWorkspace.hasValidRoot());

        forge::workspace::WorkspaceInfo validWorkspace =
            forge::workspace::WorkspaceInfo::fromPath("/tmp");
        QVERIFY(validWorkspace.hasValidRoot());
        QCOMPARE(validWorkspace.name, std::string("tmp"));

        forge::workspace::WorkspaceInfo windowsPathWorkspace =
            forge::workspace::WorkspaceInfo::fromExternalPath("D:\\ide");
        QCOMPARE(windowsPathWorkspace.rootPath, std::filesystem::path("/mnt/d/ide"));
        QCOMPARE(windowsPathWorkspace.name, std::string("ide"));
    }

    void defaultLimitsAndConfigs() {
        const forge::process::ResourceLimits limits{};
        QVERIFY(limits.timeout.count() > 0);
        QVERIFY(limits.maxMemoryBytes > 0);
        QVERIFY(limits.maxTotalOutputBytes > 0);

        const forge::terminal::TerminalConfig terminal{};
        QCOMPARE(terminal.columns, static_cast<std::uint16_t>(80));
        QCOMPARE(terminal.rows, static_cast<std::uint16_t>(24));

        const forge::debugger::BreakpointSpec bp{.filePath = "main.cpp", .line = 12};
        QCOMPARE(bp.line, static_cast<std::uint32_t>(12));
        QVERIFY(bp.enabled);

        QCOMPARE(forge::execution::JobState::Queued, forge::execution::JobState::Queued);
        QCOMPARE(forge::collab::ParticipantRole::Viewer, forge::collab::ParticipantRole::Viewer);
    }
};

QTEST_MAIN(ForgeSmokeTest)
#include "smoke_test.moc"
