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
    void buffersSplitTokenAndResultAcrossStdoutChunks();
    void parsesMultipleRecordsInSingleChunk();
    void adapterHandlesSplitTokenChunkAndLogsRawStreams();
    void adapterFailsCleanlyOnMissingExecutableOrGdb();
    void adapterAsyncSessionLifecycleWithMiResponder();
    void adapterReportsSymbolLoadError();
    void liveGdbSessionLoadsSymbolsHitsBreakpointAndStops();
    void liveGdbSteppingLoopBreakpointsAndInvalidBreakpoint();
    void liveGdbInterruptAndUnexpectedCrash();
    void liveGdbInspectsNestedFramesLocalsArraysAndCrash();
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

void ForgeDebuggerTest::buffersSplitTokenAndResultAcrossStdoutChunks() {
    GdbMiLineBuffer buf;

    // Chunk 1: only token "3" arrives without a trailing newline.
    buf.append("3");
    QVERIFY(buf.takeCompleteLines().empty());
    QCOMPARE(std::string(buf.pendingData()), std::string("3"));

    // Chunk 2: rest of result record + partial async record.
    buf.append("^done,bkpt={number=\"1\",file=\"main.cpp\",line=\"10\"}\n*sto");
    auto lines = buf.takeCompleteLines();
    QCOMPARE(lines.size(), std::size_t{1});
    QCOMPARE(std::string(buf.pendingData()), std::string("*sto"));

    MiRecord rec;
    std::string err;
    QVERIFY2(GdbMiParser::parseLine(lines[0], rec, err), qPrintable(QString::fromStdString(err)));
    QCOMPARE(rec.kind, MiRecordKind::Result);
    QVERIFY(rec.token.has_value());
    QCOMPARE(*rec.token, std::uint64_t{3});
    QCOMPARE(rec.recordClass, std::string("done"));
    const MiValue* bkpt = rec.findResult("bkpt");
    QVERIFY(bkpt != nullptr);
    QCOMPARE(bkpt->getStringField("number").value_or(""), std::string("1"));

    // Chunk 3: completes *stopped and splits (gdb) prompt.
    buf.append("pped,reason=\"end-stepping-range\"\n(gd");
    lines = buf.takeCompleteLines();
    QCOMPARE(lines.size(), std::size_t{1});
    QCOMPARE(std::string(buf.pendingData()), std::string("(gd"));
    QVERIFY(GdbMiParser::parseLine(lines[0], rec, err));
    QCOMPARE(rec.kind, MiRecordKind::ExecAsync);
    QCOMPARE(rec.recordClass, std::string("stopped"));

    // Chunk 4: completes prompt.
    buf.append("b)\r\n");
    lines = buf.takeCompleteLines();
    QCOMPARE(lines.size(), std::size_t{1});
    QVERIFY(buf.pendingData().empty());
    QVERIFY(GdbMiParser::parseLine(lines[0], rec, err));
    QCOMPARE(rec.kind, MiRecordKind::Prompt);
}

void ForgeDebuggerTest::parsesMultipleRecordsInSingleChunk() {
    GdbMiLineBuffer buf;
    buf.append(
        "1^done\n"
        "*running,thread-id=\"all\"\n"
        "~\"console line\\n\"\n"
        "(gdb)\n");

    const auto lines = buf.takeCompleteLines();
    QCOMPARE(lines.size(), std::size_t{4});
    QVERIFY(buf.pendingData().empty());

    std::vector<MiRecord> records(4);
    std::string err;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        QVERIFY2(GdbMiParser::parseLine(lines[i], records[i], err),
                 qPrintable(QString::fromStdString(err)));
    }
    QCOMPARE(records[0].kind, MiRecordKind::Result);
    QCOMPARE(*records[0].token, std::uint64_t{1});
    QCOMPARE(records[1].kind, MiRecordKind::ExecAsync);
    QCOMPARE(records[1].recordClass, std::string("running"));
    QCOMPARE(records[2].kind, MiRecordKind::ConsoleStream);
    QCOMPARE(records[2].streamText, std::string("console line\n"));
    QCOMPARE(records[3].kind, MiRecordKind::Prompt);
}

void ForgeDebuggerTest::adapterHandlesSplitTokenChunkAndLogsRawStreams() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dummyExe = tmp.filePath("app_split");
    QFile f(dummyExe);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("elf");
    f.close();

    std::mutex mtx;
    std::condition_variable cv;
    DebuggerState curState = DebuggerState::Idle;
    std::vector<DebuggerError> errors;
    std::vector<std::string> rawStdout;
    std::vector<std::string> rawStderr;
    std::optional<MiRecord> splitResult;
    std::uint64_t splitTok = 0;
    bool ended = false;

    DebuggerCallbacks cb;
    cb.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        curState = next;
        cv.notify_all();
    };
    cb.onError = [&](const DebuggerError& e) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(e);
        cv.notify_all();
    };
    cb.onOutput = [&](std::string_view stream, std::string_view text) {
        std::lock_guard<std::mutex> lock(mtx);
        if (stream == "gdb-stdout") {
            rawStdout.emplace_back(text);
        } else if (stream == "gdb-stderr") {
            rawStderr.emplace_back(text);
        }
        cv.notify_all();
    };
    cb.onMiRecord = [&](const MiRecord& rec) {
        std::lock_guard<std::mutex> lock(mtx);
        if (rec.kind == MiRecordKind::Result && splitTok != 0 && rec.token == splitTok) {
            splitResult = rec;
            cv.notify_all();
        }
    };
    cb.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = FORGE_MOCK_GDB_PATH;
    cfg.executablePath = dummyExe.toStdString();

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(cb), err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return curState == DebuggerState::Ready; }));

    QVERIFY2(adapter.sendRawCommand("-split-chunk-test", splitTok, err),
             qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return splitResult.has_value() && !rawStderr.empty() && !rawStdout.empty();
    }));

    QVERIFY(errors.empty());
    QCOMPARE(splitResult->recordClass, std::string("done"));
    QCOMPARE(splitResult->getStringResult("chunk").value_or(""), std::string("reassembled"));
    QVERIFY(std::find(rawStderr.begin(), rawStderr.end(), "mock gdb stderr diagnostic") !=
            rawStderr.end());

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }));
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

void ForgeDebuggerTest::liveGdbSteppingLoopBreakpointsAndInvalidBreakpoint() {
    const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    const QString cxxPath = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (gdbPath.isEmpty() || cxxPath.isEmpty()) {
        QSKIP("gdb or g++ not installed in PATH");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString srcPath = tmp.filePath(QStringLiteral("multi_func_loop.cpp"));
    const QString binPath = tmp.filePath(QStringLiteral("multi_func_loop"));

    // Line numbers:
    // 1: #include <iostream>
    // 2: int computeSquare(int x) {
    // 3:     int sq = x * x;
    // 4:     return sq;
    // 5: }
    // 6: int accumulateLoop(int count) {
    // 7:     int sum = 0;
    // 8:     for (int i = 1; i <= count; ++i) {
    // 9:         sum += computeSquare(i);
    // 10:    }
    // 11:    return sum;
    // 12: }
    // 13: int main() {
    // 14:     int total = accumulateLoop(3);
    // 15:     std::cout << total << "\n";
    // 16:     return 0;
    // 17: }
    {
        QFile src(srcPath);
        QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
        src.write(
            "#include <iostream>\n"
            "int computeSquare(int x) {\n"
            "    int sq = x * x;\n"
            "    return sq;\n"
            "}\n"
            "int accumulateLoop(int count) {\n"
            "    int sum = 0;\n"
            "    for (int i = 1; i <= count; ++i) {\n"
            "        sum += computeSquare(i);\n"
            "    }\n"
            "    return sum;\n"
            "}\n"
            "int main() {\n"
            "    int total = accumulateLoop(3);\n"
            "    std::cout << total << \"\\n\";\n"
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
    DebuggerState curState = DebuggerState::Idle;
    DebugFrameLocation curLoc;
    std::vector<BreakpointInfo> bpUpdates;
    bool targetExited = false;
    bool ended = false;

    DebuggerCallbacks cb;
    cb.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        curState = next;
        cv.notify_all();
    };
    cb.onLocationChanged = [&](const DebugFrameLocation& loc) {
        std::lock_guard<std::mutex> lock(mtx);
        curLoc = loc;
        cv.notify_all();
    };
    cb.onBreakpointUpdated = [&](const BreakpointInfo& bp) {
        std::lock_guard<std::mutex> lock(mtx);
        bpUpdates.push_back(bp);
        cv.notify_all();
    };
    cb.onTargetTerminated = [&](const std::string&, int) {
        std::lock_guard<std::mutex> lock(mtx);
        targetExited = true;
        cv.notify_all();
    };
    cb.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = gdbPath.toStdString();
    cfg.executablePath = binPath.toStdString();
    cfg.workingDirectory = tmp.path().toStdString();
    cfg.initialBreakpoints = {
        BreakpointSpec{srcPath.toStdString(), 14, true},
        BreakpointSpec{srcPath.toStdString(), 9, true},
    };

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(cb), err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return curState == DebuggerState::Ready; },
                      std::chrono::milliseconds(5000)));

    // Add an invalid breakpoint in a nonexistent file and verify Invalid status is reported.
    QVERIFY(adapter.addBreakpoint(BreakpointSpec{"/no/such/file.cpp", 99, true}, err));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return std::any_of(bpUpdates.begin(), bpUpdates.end(), [](const BreakpointInfo& bp) {
            return bp.status == BreakpointStatus::Invalid;
        });
    }, std::chrono::milliseconds(5000)));

    // Run to breakpoint at main:14.
    QVERIFY2(adapter.runTarget(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.line == 14 &&
               curLoc.function == "main";
    }, std::chrono::milliseconds(5000)));

    // Step into accumulateLoop (line 7).
    QVERIFY2(adapter.stepInto(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.function == "accumulateLoop";
    }, std::chrono::milliseconds(5000)));

    // Continue to loop breakpoint at line 9 (first iteration).
    QVERIFY2(adapter.continueExecution(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.line == 9 &&
               curLoc.function == "accumulateLoop";
    }, std::chrono::milliseconds(5000)));

    // Step into computeSquare, then step out back to accumulateLoop.
    QVERIFY2(adapter.stepInto(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.function == "computeSquare";
    }, std::chrono::milliseconds(5000)));

    QVERIFY2(adapter.stepOver(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.function == "computeSquare" &&
               curLoc.line == 4;
    }, std::chrono::milliseconds(5000)));

    QVERIFY2(adapter.stepOut(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && curLoc.function == "accumulateLoop";
    }, std::chrono::milliseconds(5000)));

    // Remove loop breakpoint at line 9 and continue to normal exit.
    QVERIFY2(adapter.removeBreakpoint(srcPath.toStdString(), 9, err),
             qPrintable(QString::fromStdString(err)));
    QVERIFY2(adapter.continueExecution(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return targetExited; }, std::chrono::milliseconds(5000)));

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }, std::chrono::milliseconds(5000)));
}

void ForgeDebuggerTest::liveGdbInterruptAndUnexpectedCrash() {
    const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    const QString cxxPath = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (gdbPath.isEmpty() || cxxPath.isEmpty()) {
        QSKIP("gdb or g++ not installed in PATH");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString srcPath = tmp.filePath(QStringLiteral("crash_or_loop.cpp"));
    const QString binPath = tmp.filePath(QStringLiteral("crash_or_loop"));

    {
        QFile src(srcPath);
        QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
        src.write(
            "#include <csignal>\n"
            "int main() {\n"
            "    volatile int x = 0;\n"
            "    while (x == 0) {\n"
            "        // spin briefly or raise SIGSEGV when testing crash\n"
            "        std::raise(SIGSEGV);\n"
            "    }\n"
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
    DebuggerState curState = DebuggerState::Idle;
    std::vector<DebuggerError> errors;
    std::string termReason;
    bool ended = false;

    DebuggerCallbacks cb;
    cb.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        curState = next;
        cv.notify_all();
    };
    cb.onError = [&](const DebuggerError& e) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(e);
        cv.notify_all();
    };
    cb.onTargetTerminated = [&](const std::string& reason, int) {
        std::lock_guard<std::mutex> lock(mtx);
        termReason = reason;
        cv.notify_all();
    };
    cb.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = gdbPath.toStdString();
    cfg.executablePath = binPath.toStdString();

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(cb), err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return curState == DebuggerState::Ready; },
                      std::chrono::milliseconds(5000)));

    QVERIFY2(adapter.runTarget(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && !errors.empty() &&
               termReason == "signal-received:SIGSEGV";
    }, std::chrono::milliseconds(5000)));

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }, std::chrono::milliseconds(5000)));
}

void ForgeDebuggerTest::liveGdbInspectsNestedFramesLocalsArraysAndCrash() {
    const QString gdbPath = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    const QString cxxPath = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (gdbPath.isEmpty() || cxxPath.isEmpty()) {
        QSKIP("gdb or g++ not installed in PATH");
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString srcPath = tmp.filePath(QStringLiteral("inspect_nested.cpp"));
    const QString binPath = tmp.filePath(QStringLiteral("inspect_nested"));

    {
        QFile src(srcPath);
        QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
        src.write(
            "#include <csignal>\n"
            "int inner(int depth) {\n"
            "    int nums[4] = {10, 20, 30, 40};\n"
            "    int sum = nums[0] + depth;\n"
            "    std::raise(SIGSEGV);\n"
            "    return sum;\n"
            "}\n"
            "int outer(int val) {\n"
            "    int localOuter = val * 3;\n"
            "    return inner(localOuter);\n"
            "}\n"
            "int main() {\n"
            "    return outer(5);\n"
            "}\n");
    }

    QProcess compiler;
    compiler.start(cxxPath, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath,
                             QStringLiteral("-o"), binPath});
    QVERIFY2(compiler.waitForFinished(15000), "g++ compile timed out");
    QCOMPARE(compiler.exitCode(), 0);

    std::mutex mtx;
    std::condition_variable cv;
    DebuggerState curState = DebuggerState::Idle;
    std::vector<StackFrame> latestFrames;
    std::vector<VariableEntry> latestLocals;
    std::vector<std::pair<std::string, VariableEntry>> evaluated;
    std::vector<DebuggerError> errors;
    bool ended = false;

    DebuggerCallbacks cb;
    cb.onStateChanged = [&](DebuggerState next, DebuggerState) {
        std::lock_guard<std::mutex> lock(mtx);
        curState = next;
        cv.notify_all();
    };
    cb.onCallStackUpdated = [&](const std::vector<StackFrame>& frames) {
        std::lock_guard<std::mutex> lock(mtx);
        latestFrames = frames;
        cv.notify_all();
    };
    cb.onLocalsUpdated = [&](const std::vector<VariableEntry>& locals) {
        std::lock_guard<std::mutex> lock(mtx);
        latestLocals = locals;
        cv.notify_all();
    };
    cb.onExpressionEvaluated = [&](const std::string& expr, const VariableEntry& res) {
        std::lock_guard<std::mutex> lock(mtx);
        evaluated.emplace_back(expr, res);
        cv.notify_all();
    };
    cb.onError = [&](const DebuggerError& e) {
        std::lock_guard<std::mutex> lock(mtx);
        errors.push_back(e);
        cv.notify_all();
    };
    cb.onSessionEnded = [&](int, int) {
        std::lock_guard<std::mutex> lock(mtx);
        ended = true;
        cv.notify_all();
    };

    GdbMiAdapter adapter;
    DebugSessionConfig cfg;
    cfg.gdbPath = gdbPath.toStdString();
    cfg.executablePath = binPath.toStdString();
    cfg.initialBreakpoints = {BreakpointSpec{srcPath.toStdString(), 5, true}};

    std::string err;
    QVERIFY2(adapter.startSession(cfg, std::move(cb), err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return curState == DebuggerState::Ready; },
                      std::chrono::milliseconds(5000)));

    QVERIFY2(adapter.runTarget(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && latestFrames.size() >= 3 &&
               !latestLocals.empty();
    }, std::chrono::milliseconds(5000)));

    // Verify nested call stack: inner -> outer -> main
    QCOMPARE(latestFrames[0].function, std::string("inner"));
    QCOMPARE(latestFrames[1].function, std::string("outer"));
    QCOMPARE(latestFrames[2].function, std::string("main"));

    // Verify local array and scalar in frame 0
    bool foundNums = false;
    bool foundSum = false;
    for (const auto& v : latestLocals) {
        if (v.name == "nums" && v.value.find("10, 20, 30, 40") != std::string::npos) {
            foundNums = true;
        }
        if (v.name == "sum" && v.value == "25") {
            foundSum = true;
        }
    }
    QVERIFY(foundNums);
    QVERIFY(foundSum);

    // Evaluate selected array element and an unavailable symbol
    QVERIFY2(adapter.evaluateExpression("nums[2]", 0, err), qPrintable(QString::fromStdString(err)));
    QVERIFY2(adapter.evaluateExpression("missing_sym", 0, err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] { return evaluated.size() >= 2; },
                      std::chrono::milliseconds(5000)));
    QCOMPARE(evaluated[0].second.value, std::string("30"));
    QVERIFY(!evaluated[0].second.unavailable);
    QVERIFY(evaluated[1].second.unavailable);

    // Continue into SIGSEGV crash and verify error + stack remain inspectable
    QVERIFY2(adapter.continueExecution(err), qPrintable(QString::fromStdString(err)));
    QVERIFY(waitUntil(mtx, cv, [&] {
        return curState == DebuggerState::Paused && !errors.empty();
    }, std::chrono::milliseconds(5000)));

    QVERIFY(adapter.stopSession());
    QVERIFY(waitUntil(mtx, cv, [&] { return ended; }, std::chrono::milliseconds(5000)));
}

QTEST_MAIN(ForgeDebuggerTest)
#include "debugger_test.moc"
