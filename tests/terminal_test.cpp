#include "terminal/PtySession.hpp"

#include <QtTest/QtTest>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>

namespace {

struct SessionCapture {
    std::mutex mutex;
    std::condition_variable cv;
    std::string output;
    bool exited{false};
    forge::terminal::PtyExitInfo exitInfo{};

    bool waitForOutput(std::string_view needle, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() {
            return output.find(needle) != std::string::npos;
        });
    }

    bool waitForExit(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, timeout, [&]() { return exited; });
    }
};

std::size_t countOpenFileDescriptors() {
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ec)) {
        (void)entry;
        ++count;
    }
    return count;
}

std::vector<pid_t> parsePids(const std::string& output) {
    std::vector<pid_t> pids;
    const auto pos = output.find("PIDS:");
    if (pos == std::string::npos) {
        return pids;
    }
    const auto end = output.find_first_of("\r\n", pos);
    const std::string slice =
        output.substr(pos + 5, end == std::string::npos ? std::string::npos : end - (pos + 5));
    std::stringstream ss(slice);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        if (!tok.empty()) {
            pids.push_back(static_cast<pid_t>(std::stol(tok)));
        }
    }
    return pids;
}

} // namespace

class ForgeTerminalTest final : public QObject {
    Q_OBJECT

private slots:
    void discoversAvailableShells() {
        const auto shells = forge::terminal::TerminalConfig::availableShells();
        QVERIFY(!shells.empty());
        QVERIFY(forge::terminal::TerminalConfig::isExecutableShell(shells.front()));
        QVERIFY(!forge::terminal::TerminalConfig::isExecutableShell("/nonexistent/shell"));
    }

    void interactiveCommandAndWorkingDirectory() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";
        cfg.workingDirectory = "/tmp";
        cfg.columns = 80;
        cfg.rows = 24;

        std::string err;
        const bool started = session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err);
        QVERIFY2(started, err.c_str());
        QVERIFY(session.isRunning());

        QVERIFY(session.writeInput("echo FORGE_PTY_HELLO\n"));
        QVERIFY(cap.waitForOutput("FORGE_PTY_HELLO", std::chrono::milliseconds(3000)));

        QVERIFY(session.writeInput("pwd\n"));
        QVERIFY(cap.waitForOutput("/tmp", std::chrono::milliseconds(3000)));

        session.stop();
        QVERIFY(!session.isRunning());
    }

    void interactivePromptAndAnsiSequences() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(session.writeInput(
            "bash -c 'printf \"NAME?> \"; IFS= read -r n; printf \"\\033[32mHI:%s\\033[0m\\n\" \"$n\"'\n"));
        QVERIFY(cap.waitForOutput("NAME?> ", std::chrono::milliseconds(3000)));

        QVERIFY(session.writeInput("FORGE_USER\n"));
        QVERIFY(cap.waitForOutput("HI:FORGE_USER", std::chrono::milliseconds(3000)));
        QVERIFY(cap.waitForOutput("\x1b[32m", std::chrono::milliseconds(1000)));

        session.stop();
    }

    void terminalResizeUpdatesKernelWinsize() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";
        cfg.columns = 80;
        cfg.rows = 24;

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(session.resize(120, 40));
        QVERIFY(session.writeInput("stty size\n"));
        QVERIFY(cap.waitForOutput("40 120", std::chrono::milliseconds(3000)));

        session.stop();
    }

    void ctrlCInterruptsForegroundCommand() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(session.writeInput("sleep 30\n"));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        QVERIFY(session.writeInput("\x03"));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        QVERIFY(session.writeInput("echo AFTER_SIGINT\n"));
        QVERIFY(cap.waitForOutput("AFTER_SIGINT", std::chrono::milliseconds(3000)));

        session.stop();
    }

    void shellExitAndReapsWithoutZombie() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t pid = session.childPid();
        QVERIFY(pid > 0);

        QVERIFY(session.writeInput("exit 7\n"));
        QVERIFY(cap.waitForExit(std::chrono::milliseconds(3000)));
        QCOMPARE(cap.exitInfo.exitCode, 7);
        QCOMPARE(cap.exitInfo.termSignal, 0);

        int status = 0;
        const pid_t leftover = ::waitpid(pid, &status, WNOHANG);
        QCOMPARE(leftover, -1);
        QCOMPARE(errno, ECHILD);
    }

    void unexpectedSigkillTerminationAndCleanup() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/sh";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t pid = session.childPid();
        QVERIFY(pid > 0);
        QCOMPARE(::kill(pid, SIGKILL), 0);

        QVERIFY(cap.waitForExit(std::chrono::milliseconds(3000)));
        QCOMPARE(cap.exitInfo.termSignal, SIGKILL);
        QVERIFY(!session.isRunning());

        int status = 0;
        const pid_t leftover = ::waitpid(pid, &status, WNOHANG);
        QCOMPARE(leftover, -1);
        QCOMPARE(errno, ECHILD);
    }

    void supervisedCommandTimeoutTerminatesCleanly() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.commandArgs = {"/bin/sh", "-c", "sleep 10"};
        cfg.timeout = std::chrono::milliseconds(200);

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t pid = session.childPid();
        QVERIFY(pid > 0);
        QVERIFY(cap.waitForExit(std::chrono::milliseconds(3000)));
        QVERIFY(cap.exitInfo.timedOut);
        QVERIFY(!session.isRunning());

        int status = 0;
        QCOMPARE(::waitpid(pid, &status, WNOHANG), -1);
        QCOMPARE(errno, ECHILD);
    }

    void supervisedCommandKillsForkedChildrenOnStop() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.commandArgs = {
            "/bin/sh", "-c",
            "sleep 30 & p1=$!; sleep 30 & p2=$!; echo \"PIDS:$p1,$p2\"; sleep 30"};
        cfg.timeout = std::chrono::milliseconds(10'000);

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        QVERIFY(cap.waitForOutput("PIDS:", std::chrono::milliseconds(3000)));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto pids = parsePids(cap.output);
        QCOMPARE(pids.size(), static_cast<std::size_t>(2));

        session.stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        for (const pid_t childPid : pids) {
            QCOMPARE(::kill(childPid, 0), -1);
            QCOMPARE(errno, ESRCH);
        }
    }

    void foregroundTimeoutKeepsBashAliveForSubsequentCommands() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";
        cfg.workingDirectory = "/tmp";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t shellPid = session.childPid();
        QVERIFY(shellPid > 0);

        std::mutex fgMutex;
        std::condition_variable fgCv;
        bool fgDone = false;
        forge::terminal::ForegroundJobResult fgRes{};

        // Run `sleep 100` with a 5-second timeout in the persistent Bash session.
        QVERIFY(session.runForegroundCommand(
            "sleep 100", std::chrono::milliseconds(5000),
            [&](const forge::terminal::ForegroundJobResult& res) {
                {
                    std::scoped_lock lock(fgMutex);
                    fgDone = true;
                    fgRes = res;
                }
                fgCv.notify_all();
            }));

        {
            std::unique_lock lock(fgMutex);
            QVERIFY(fgCv.wait_for(lock, std::chrono::milliseconds(8000), [&]() { return fgDone; }));
        }
        QVERIFY(fgRes.timedOut);
        QVERIFY(!fgRes.cancelled);
        QVERIFY(session.isRunning());
        QCOMPARE(session.childPid(), shellPid);

        // Verify subsequent commands work in the exact same Bash session.
        QVERIFY(session.writeInput("echo hello\n"));
        QVERIFY(cap.waitForOutput("hello", std::chrono::milliseconds(3000)));

        QVERIFY(session.writeInput("pwd\n"));
        QVERIFY(cap.waitForOutput("/tmp", std::chrono::milliseconds(3000)));

        session.stop();
    }

    void foregroundCancelKillsForkedChildrenWithoutKillingBash() {
        forge::terminal::PtySession session;
        SessionCapture cap;

        forge::terminal::TerminalConfig cfg;
        cfg.shellPath = "/bin/bash";

        std::string err;
        QVERIFY(session.start(
            cfg,
            [&](std::string_view bytes) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.output.append(bytes);
                }
                cap.cv.notify_all();
            },
            [&](const forge::terminal::PtyExitInfo& info) {
                {
                    std::scoped_lock lock(cap.mutex);
                    cap.exited = true;
                    cap.exitInfo = info;
                }
                cap.cv.notify_all();
            },
            err));

        const pid_t shellPid = session.childPid();
        std::mutex fgMutex;
        std::condition_variable fgCv;
        bool fgDone = false;
        forge::terminal::ForegroundJobResult fgRes{};

        QVERIFY(session.runForegroundCommand(
            "sh -c 'sleep 30 & p1=$!; sleep 30 & p2=$!; printf \"%s:%s,%s\\n\" PIDS \"$p1\" \"$p2\"; sleep 30'",
            std::chrono::milliseconds(20'000),
            [&](const forge::terminal::ForegroundJobResult& res) {
                {
                    std::scoped_lock lock(fgMutex);
                    fgDone = true;
                    fgRes = res;
                }
                fgCv.notify_all();
            }));

        QVERIFY(cap.waitForOutput("PIDS:", std::chrono::milliseconds(3000)));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::string capturedCopy;
        {
            std::scoped_lock lock(cap.mutex);
            capturedCopy = cap.output;
        }
        const auto pids = parsePids(capturedCopy);
        QCOMPARE(pids.size(), static_cast<std::size_t>(2));

        QVERIFY(session.cancelForegroundCommand());
        {
            std::unique_lock lock(fgMutex);
            QVERIFY(fgCv.wait_for(lock, std::chrono::milliseconds(3000), [&]() { return fgDone; }));
        }
        QVERIFY(fgRes.cancelled);
        QVERIFY(session.isRunning());
        QCOMPARE(session.childPid(), shellPid);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        for (const pid_t childPid : pids) {
            QCOMPARE(::kill(childPid, 0), -1);
            QCOMPARE(errno, ESRCH);
        }

        QVERIFY(session.writeInput("echo STILL_ALIVE\n"));
        QVERIFY(cap.waitForOutput("STILL_ALIVE", std::chrono::milliseconds(3000)));
        session.stop();
    }

    void repeatedStartStopLeaksZeroFileDescriptors() {
        const std::size_t baselineFds = countOpenFileDescriptors();
        QVERIFY(baselineFds > 0);

        for (int i = 0; i < 5; ++i) {
            forge::terminal::PtySession session;
            SessionCapture cap;
            forge::terminal::TerminalConfig cfg;
            cfg.shellPath = "/bin/sh";

            std::string err;
            QVERIFY(session.start(
                cfg,
                [&](std::string_view bytes) {
                    {
                        std::scoped_lock lock(cap.mutex);
                        cap.output.append(bytes);
                    }
                    cap.cv.notify_all();
                },
                [&](const forge::terminal::PtyExitInfo&) {}, err));
            QVERIFY(session.writeInput("echo FD_CHECK\n"));
            QVERIFY(cap.waitForOutput("FD_CHECK", std::chrono::milliseconds(3000)));
            session.stop();
        }

        QCOMPARE(countOpenFileDescriptors(), baselineFds);
    }
};

QTEST_MAIN(ForgeTerminalTest)
#include "terminal_test.moc"
