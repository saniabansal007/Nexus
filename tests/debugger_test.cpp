#include "debugger/GdbMiAdapter.hpp"
#include "debugger/GdbMiParser.hpp"

#include <QtTest/QtTest>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <condition_variable>
#include <mutex>
#include <vector>

using namespace forge::debugger;

namespace {

bool waitUntil(std::mutex& mtx, std::condition_variable& cv,
               const std::function<bool()>& pred,
               std::chrono::milliseconds timeout = std::chrono::milliseconds(3000)) {
    std::unique_lock<std::mutex> lock(mtx);
    return cv.wait_for(lock, timeout, pred);
}

} // namespace

class ForgeDebuggerTest : public QObject {
    Q_OBJECT

private slots:
    void parsesResultDoneAndNestedTupleList();
    void parsesResultErrorAndUnescapesCString();
    void parsesAsyncStoppedAndRunningRecords();
    void parsesNotifyStatusAndStreamRecords();
    void rejectsMalformedMiLinesGracefully();
    void adapterFailsCleanlyOnMissingExecutableOrGdb();
    void adapterAsyncSessionLifecycleWithMiResponder();
    void adapterReportsSymbolLoadError();
    void liveGdbSessionLoadsSymbolsHitsBreakpointAndStops();
};

void ForgeDebuggerTest::parsesResultDoneAndNestedTupleList() {
    const std::string line =
        "42^done,stack=[frame={level=\"0\",addr=\"0x0000555555555169\",func=\"main\","
        "file=\"main.cpp\",fullname=\"/workspace/main.cpp\",line=\"12\"}]";

    MiRecord rec;
    std::string err;
    QVERIFY2(GdbMiParser::parseLine(line, rec, err), qPrintable(QString::fromStdString(err)));
    QCOMPARE(rec.kind, MiRecordKind::Result);
    QVERIFY(rec.token.has_value());
    QCOMPARE(*rec.token, std::uint64_t{42});
    QCOMPARE(rec.recordClass, std::string("done"));

    const MiValue* stack = rec.findResult("stack");
    QVERIFY(stack != nullptr);
    QCOMPARE(stack->kind, MiValue::Kind::List);
    QCOMPARE(stack->listItems.size(), std::size_t{1});

    const MiValue* frame = stack->listItems[0].findField("frame");
    QVERIFY(frame != nullptr);
    QCOMPARE(frame->getStringField("func").value_or(""), std::string("main"));
    QCOMPARE(frame->getStringField("line").value_or(""), std::string("12"));
    QCOMPARE(frame->getStringField("fullname").value_or(""), std::string("/workspace/main.cpp"));
}

void ForgeDebuggerTest::parsesResultErrorAndUnescapesCString() {
    const std::string line =
        "7^error,msg=\"No symbol table is loaded.  Use the \\\"file\\\" command.\"";

    MiRecord rec;
    std::string err;
    QVERIFY2(GdbMiParser::parseLine(line, rec, err), qPrintable(QString::fromStdString(err)));
    QCOMPARE(rec.kind, MiRecordKind::Result);
    QCOMPARE(*rec.token, std::uint64_t{7});
    QCOMPARE(rec.recordClass, std::string("error"));
    QCOMPARE(rec.getStringResult("msg").value_or(""),
             std::string("No symbol table is loaded.  Use the \"file\" command."));
}

void ForgeDebuggerTest::parsesAsyncStoppedAndRunningRecords() {
    const std::string stoppedLine =
        "*stopped,reason=\"breakpoint-hit\",disp=\"keep\",bkptno=\"1\","
        "frame={addr=\"0x401122\",func=\"foo\",args=[{name=\"x\",value=\"42\"}],"
        "file=\"a.cpp\",line=\"5\"},thread-id=\"1\",stopped-threads=\"all\"";

    MiRecord rec;
    std::string err;
    QVERIFY2(GdbMiParser::parseLine(stoppedLine, rec, err), qPrintable(QString::fromStdString(err)));
    QCOMPARE(rec.kind, MiRecordKind::ExecAsync);
    QVERIFY(!rec.token.has_value());
    QCOMPARE(rec.recordClass, std::string("stopped"));
    QCOMPARE(rec.getStringResult("reason").value_or(""), std::string("breakpoint-hit"));
    QCOMPARE(rec.getStringResult("bkptno").value_or(""), std::string("1"));

    const MiValue* frame = rec.findResult("frame");
    QVERIFY(frame != nullptr);
    QCOMPARE(frame->getStringField("func").value_or(""), std::string("foo"));
    const MiValue* args = frame->findField("args");
    QVERIFY(args != nullptr);
    QCOMPARE(args->kind, MiValue::Kind::List);
    QCOMPARE(args->listItems.size(), std::size_t{1});
    QCOMPARE(args->listItems[0].getStringField("name").value_or(""), std::string("x"));
    QCOMPARE(args->listItems[0].getStringField("value").value_or(""), std::string("42"));

    MiRecord runningRec;
    QVERIFY(GdbMiParser::parseLine("*running,thread-id=\"all\"", runningRec, err));
    QCOMPARE(runningRec.kind, MiRecordKind::ExecAsync);
    QCOMPARE(runningRec.recordClass, std::string("running"));
    QCOMPARE(runningRec.getStringResult("thread-id").value_or(""), std::string("all"));
}

void ForgeDebuggerTest::parsesNotifyStatusAndStreamRecords() {
    MiRecord rec;
    std::string err;

    QVERIFY(GdbMiParser::parseLine("=thread-group-added,id=\"i1\"", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::NotifyAsync);
    QCOMPARE(rec.recordClass, std::string("thread-group-added"));
    QCOMPARE(rec.getStringResult("id").value_or(""), std::string("i1"));

    QVERIFY(GdbMiParser::parseLine("+download,{section=\".text\",section-size=\"1024\"}", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::StatusAsync);
    QCOMPARE(rec.recordClass, std::string("download"));
    const MiValue* status = rec.findResult("status");
    QVERIFY(status != nullptr);
    QCOMPARE(status->getStringField("section").value_or(""), std::string(".text"));

    QVERIFY(GdbMiParser::parseLine("~\"Hello\\nWorld\\t!\\n\"", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::ConsoleStream);
    QCOMPARE(rec.streamText, std::string("Hello\nWorld\t!\n"));

    QVERIFY(GdbMiParser::parseLine("@\"target out\\n\"", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::TargetStream);
    QCOMPARE(rec.streamText, std::string("target out\n"));

    QVERIFY(GdbMiParser::parseLine("&\"log msg\\n\"", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::LogStream);
    QCOMPARE(rec.streamText, std::string("log msg\n"));

    QVERIFY(GdbMiParser::parseLine("(gdb)  \r\n", rec, err));
    QCOMPARE(rec.kind, MiRecordKind::Prompt);
}

void ForgeDebuggerTest::rejectsMalformedMiLinesGracefully() {
    MiRecord rec;
    std::string err;

    QVERIFY(!GdbMiParser::parseLine("", rec, err));
    QVERIFY(!err.empty());

    QVERIFY(!GdbMiParser::parseLine("42^done,msg=\"unterminated", rec, err));
    QVERIFY(!err.empty());

    QVERIFY(!GdbMiParser::parseLine("^done,missing_equals", rec, err));
    QVERIFY(!err.empty());

    QVERIFY(!GdbMiParser::parseLine("?unknown", rec, err));
    QVERIFY(!err.empty());
}

void ForgeDebuggerTest::adapterFailsCleanlyOnMissingExecutableOrGdb() {
    GdbMiAdapter adapter;
    std::string err;

    DebugSessionConfig missingExe;
    missingExe.gdbPath = FORGE_MOCK_GDB_PATH;
    missingExe.executablePath = "/nonexistent/forge_missing_binary";
    QVERIFY(!adapter.startSession(missingExe, DebuggerCallbacks{}, err));
    QVERIFY(!err.empty());
    QCOMPARE(adapter.state(), DebuggerState::Idle);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dummyExe = tmp.filePath("app");
    QFile f(dummyExe);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();

    DebugSessionConfig missingGdb;
    missingGdb.gdbPath = "/nonexistent/gdb_binary";
    missingGdb.executablePath = dummyExe.toStdString();
    QVERIFY(!adapter.startSession(missingGdb, DebuggerCallbacks{}, err));
    QVERIFY(!err.empty());
    QCOMPARE(adapter.state(), DebuggerState::Idle);
}

void ForgeDebuggerTest::adapterAsyncSessionLifecycleWithMiResponder() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dummyExe = tmp.filePath("hello_debug");
    QFile f(dummyExe);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("elf");
    f.close();

    std::mutex mtx;
    std::condition_variable cv;
    std::vector<DebuggerState> states;
    std::vector<DebuggerError> errors;
    std::string targetOutput;
    bool ended = false;
    int exitCode = -1;

    DebuggerCallbacks callbacks;
    callbacks.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        states.push_back(next);
        cv.notify_all();
    };
    callbacks.onError = [&](const DebuggerError& err) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(err);
        cv.notify_all();
    };
    callbacks.onOutput = [&](std::string_view stream, std::string_view text) {
        if (stream == "target") {
            std::lock_guard<std::mutex> lock(mtx);
            targetOutput += text;
            cv.notify_all();
        }
    };
    callbacks.onSessionEnded = [&](int code, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        exitCode = code;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = FORGE_MOCK_GDB_PATH;
    cfg.executablePath = dummyExe.toStdString();
    cfg.workingDirectory = tmp.path().toStdString();
    cfg.programArgs = {"--arg1", "hello world"};
    cfg.initialBreakpoints = {BreakpointSpec{"main.cpp", 5, true}};

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(callbacks), err), qPrintable(QString::fromStdString(err)));

    QVERIFY(waitUntil(mtx, cv, [&] {
        return std::find(states.begin(), states.end(), DebuggerState::Ready) != states.end();
    }));

    QVERIFY2(adapter.runTarget(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return std::find(states.begin(), states.end(), DebuggerState::Paused) != states.end();
    }));
    QCOMPARE(targetOutput, std::string("program output\n"));

    std::uint64_t tok = 0;
    QVERIFY(adapter.sendRawCommand("-bad-command", tok, err));
    QVERIFY(waitUntil(mtx, cv, [&] { return !errors.empty(); }));
    QCOMPARE(errors.front().message, std::string("Undefined MI command: bad-command"));

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }));
    QCOMPARE(exitCode, 0);
    QVERIFY(!adapter.isActive());
    QCOMPARE(adapter.state(), DebuggerState::Idle);
}

void ForgeDebuggerTest::adapterReportsSymbolLoadError() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString badExe = tmp.filePath("bad_symbols");
    QFile f(badExe);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("elf");
    f.close();

    std::mutex mtx;
    std::condition_variable cv;
    DebuggerState currentState = DebuggerState::Idle;
    std::vector<DebuggerError> errors;
    bool ended = false;

    DebuggerCallbacks callbacks;
    callbacks.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        currentState = next;
        cv.notify_all();
    };
    callbacks.onError = [&](const DebuggerError& err) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(err);
        cv.notify_all();
    };
    callbacks.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = FORGE_MOCK_GDB_PATH;
    cfg.executablePath = badExe.toStdString();

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(callbacks), err), qPrintable(QString::fromStdString(err)));

    QVERIFY(waitUntil(mtx, cv, [&] {
        return !errors.empty() && currentState == DebuggerState::Error;
    }));
    QCOMPARE(errors.front().miCode, std::string("no-symbols"));

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }));
}

void ForgeDebuggerTest::liveGdbSessionLoadsSymbolsHitsBreakpointAndStops() {
    const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    if (gdbPath.isEmpty()) {
        QSKIP("gdb binary not installed in PATH");
    }
    const QString cxxPath = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (cxxPath.isEmpty()) {
        QSKIP("g++ compiler not installed in PATH");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString srcPath = tmp.filePath(QStringLiteral("debug_target.cpp"));
    const QString binPath = tmp.filePath(QStringLiteral("debug_target"));

    {
        QFile src(srcPath);
        QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
        src.write(
            "#include <iostream>\n"
            "int main() {\n"
            "    int value = 42;\n"
            "    std::cout << value << std::endl;\n"
            "    return 0;\n"
            "}\n");
    }

    QProcess compiler;
    compiler.start(cxxPath, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath,
                             QStringLiteral("-o"), binPath});
    QVERIFY2(compiler.waitForFinished(15000), "g++ compile timed out");
    QCOMPARE(compiler.exitCode(), 0);

    std::mutex mtx;
    std::condition_variable cv;
    std::vector<DebuggerState> states;
    std::vector<DebuggerError> errors;
    bool hitBreakpoint = false;
    bool ended = false;

    DebuggerCallbacks callbacks;
    callbacks.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        states.push_back(next);
        cv.notify_all();
    };
    callbacks.onMiRecord = [&](const MiRecord& rec) {
        if (rec.kind == MiRecordKind::ExecAsync && rec.recordClass == "stopped") {
            const auto reason = rec.getStringResult("reason");
            if (reason && *reason == "breakpoint-hit") {
                std::lock_guard<std::mutex> lock(mtx);
                hitBreakpoint = true;
                cv.notify_all();
            }
        }
    };
    callbacks.onError = [&](const DebuggerError& err) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(err);
        cv.notify_all();
    };
    callbacks.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = gdbPath.toStdString();
    cfg.executablePath = binPath.toStdString();
    cfg.workingDirectory = tmp.path().toStdString();
    cfg.initialBreakpoints = {BreakpointSpec{srcPath.toStdString(), 4, true}};

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(callbacks), err), qPrintable(QString::fromStdString(err)));

    QVERIFY(waitUntil(mtx, cv, [&] {
        return std::find(states.begin(), states.end(), DebuggerState::Ready) != states.end();
    }, std::chrono::milliseconds(5000)));

    QVERIFY2(adapter.runTarget(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return hitBreakpoint &&
               std::find(states.begin(), states.end(), DebuggerState::Paused) != states.end();
    }, std::chrono::milliseconds(5000)));
    QVERIFY(errors.empty());

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }, std::chrono::milliseconds(5000)));
    QVERIFY(!adapter.isActive());
    QCOMPARE(adapter.state(), DebuggerState::Idle);
}

QTEST_MAIN(ForgeDebuggerTest)
#include "debugger_test.moc"
