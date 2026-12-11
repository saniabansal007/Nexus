#include "execution/ExecutionTypes.hpp"
#include "execution/RequestValidator.hpp"

#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <chrono>

class ForgeExecutionApiTest final : public QObject {
    Q_OBJECT

private slots:
    void validatesBuildRequestsAndRejectsUnsafeInputs() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        forge::execution::BuildRequest valid;
        valid.jobId = 1;
        valid.toolchain = forge::execution::CompilerToolchain::Gcc;
        valid.workspaceRoot = root;
        valid.sourceFiles = {"main.cpp"};
        valid.outputBinary = "build/app";
        valid.cppStandard = "c++20";
        valid.extraFlags = {"-Wall", "-Wextra", "-O2"};
        QVERIFY(forge::execution::RequestValidator::validateBuildRequest(valid).ok);

        const auto argv = forge::execution::RequestValidator::buildCompilerArgv(valid);
        QCOMPARE(argv.front(), std::string("g++"));
        QVERIFY(std::find(argv.begin(), argv.end(), std::string("-std=c++20")) != argv.end());
        QCOMPARE(argv.back(), std::string("build/app"));

        // Clang toolchain argv.
        auto clangReq = valid;
        clangReq.toolchain = forge::execution::CompilerToolchain::Clang;
        QCOMPARE(forge::execution::RequestValidator::buildCompilerArgv(clangReq).front(),
                 std::string("clang++"));

        // Reject zero jobId.
        auto zeroId = valid;
        zeroId.jobId = 0;
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(zeroId).ok);

        // Reject empty sources.
        auto noSources = valid;
        noSources.sourceFiles.clear();
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(noSources).ok);

        // Reject path traversal in sourceFiles and outputBinary.
        auto escapeSrc = valid;
        escapeSrc.sourceFiles = {"../secret.cpp"};
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(escapeSrc).ok);

        auto escapeOut = valid;
        escapeOut.outputBinary = "/tmp/outside_bin";
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(escapeOut).ok);

        // Reject non-C/C++ extension.
        auto badExt = valid;
        badExt.sourceFiles = {"script.sh"};
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(badExt).ok);

        // Reject unsupported C++ standard.
        auto badStd = valid;
        badStd.cppStandard = "c++98";
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(badStd).ok);

        // Reject shell injection / whitespace / non-dash compiler flags.
        auto badFlag1 = valid;
        badFlag1.extraFlags = {"-O2;rm -rf /"};
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(badFlag1).ok);

        auto badFlag2 = valid;
        badFlag2.extraFlags = {"not_a_flag"};
        QVERIFY(!forge::execution::RequestValidator::validateBuildRequest(badFlag2).ok);
    }

    void validatesExecutionRequests() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        forge::execution::ExecutionRequest valid;
        valid.jobId = 42;
        valid.workspaceRoot = root;
        valid.executablePath = "build/app";
        valid.arguments = {"--verbose", "input.txt"};
        valid.stdinData = "hello\n";
        valid.workingDirectory = ".";
        QVERIFY(forge::execution::RequestValidator::validateExecutionRequest(valid).ok);

        auto escapeExe = valid;
        escapeExe.executablePath = "/bin/sh";
        QVERIFY(!forge::execution::RequestValidator::validateExecutionRequest(escapeExe).ok);

        auto escapeCwd = valid;
        escapeCwd.workingDirectory = "../..";
        QVERIFY(!forge::execution::RequestValidator::validateExecutionRequest(escapeCwd).ok);

        auto zeroTimeout = valid;
        zeroTimeout.limits.timeout = std::chrono::milliseconds(0);
        QVERIFY(!forge::execution::RequestValidator::validateExecutionRequest(zeroTimeout).ok);

        auto nulArg = valid;
        nulArg.arguments = {std::string("bad\0arg", 7)};
        QVERIFY(!forge::execution::RequestValidator::validateExecutionRequest(nulArg).ok);
    }

    void enforcesJobStateTransitionsAndTimestamps() {
        using namespace forge::execution;
        const auto t0 = std::chrono::system_clock::time_point{std::chrono::seconds{100}};
        const auto t1 = t0 + std::chrono::seconds{1};
        const auto t2 = t0 + std::chrono::seconds{2};
        const auto t3 = t0 + std::chrono::seconds{3};

        JobStateMachine sm(1001, t0);
        QCOMPARE(sm.state(), JobState::Queued);
        QVERIFY(!sm.startedAt().has_value());
        QVERIFY(!sm.finishedAt().has_value());

        std::string err;
        QVERIFY(!sm.transitionTo(JobState::Queued, err, t1));
        QVERIFY(!err.empty());

        QVERIFY(sm.transitionTo(JobState::Building, err, t1));
        QCOMPARE(sm.state(), JobState::Building);
        QCOMPARE(*sm.startedAt(), t1);
        QVERIFY(!sm.finishedAt().has_value());

        QVERIFY(sm.transitionTo(JobState::Running, err, t2));
        QCOMPARE(sm.state(), JobState::Running);
        QCOMPARE(*sm.startedAt(), t1);

        QVERIFY(sm.transitionTo(JobState::Completed, err, t3));
        QCOMPARE(sm.state(), JobState::Completed);
        QCOMPARE(*sm.finishedAt(), t3);
        QVERIFY(isTerminalState(sm.state()));

        // Terminal states cannot transition further.
        QVERIFY(!sm.transitionTo(JobState::Running, err, t3));
        QVERIFY(!sm.transitionTo(JobState::Cancelled, err, t3));

        // Direct Queued -> Cancelled and Building -> TimedOut are valid.
        JobStateMachine cancelSm(1002, t0);
        QVERIFY(cancelSm.transitionTo(JobState::Cancelled, err, t1));
        QVERIFY(isTerminalState(cancelSm.state()));

        JobStateMachine timeoutSm(1003, t0);
        QVERIFY(timeoutSm.transitionTo(JobState::Building, err, t1));
        QVERIFY(timeoutSm.transitionTo(JobState::TimedOut, err, t2));
        QCOMPARE(stateName(timeoutSm.state()), std::string("TIMED_OUT"));
    }
};

QTEST_MAIN(ForgeExecutionApiTest)
#include "execution_api_test.moc"
