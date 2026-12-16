#include "execution/ExecutionTypes.hpp"
#include "execution/RequestValidator.hpp"
#include "process/ProcessRunner.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {

class ScopedScratchDir {
public:
    explicit ScopedScratchDir(std::uint64_t jobId) {
        std::error_code ec;
        path_ = std::filesystem::temp_directory_path(ec) /
                ("forge-execd-" + std::to_string(::getpid()) + "-" + std::to_string(jobId));
        std::filesystem::create_directories(path_, ec);
        if (!ec) {
            ::chmod(path_.c_str(), 0700);
        }
    }

    ~ScopedScratchDir() {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }

    ScopedScratchDir(const ScopedScratchDir&) = delete;
    ScopedScratchDir& operator=(const ScopedScratchDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

bool writeLine(int fd, std::mutex& writeMutex, const nlohmann::json& msg) {
    const std::string line = msg.dump() + "\n";
    std::scoped_lock lock(writeMutex);
    std::size_t written = 0;
    while (written < line.size()) {
        const ssize_t n = ::write(fd, line.data() + written, line.size() - written);
        if (n > 0) {
            written += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

bool readLineFromFd(int fd, std::string& buffer, std::string& outLine) {
    for (;;) {
        const auto nl = buffer.find('\n');
        if (nl != std::string::npos) {
            outLine = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            return true;
        }
        char chunk[4096];
        const ssize_t n = ::read(fd, chunk, sizeof(chunk));
        if (n > 0) {
            buffer.append(chunk, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

} // namespace

int main(int argc, char* argv[]) {
    int ipcFd = -1;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--ipc-fd") {
            ipcFd = std::atoi(argv[i + 1]);
        }
    }
    if (ipcFd < 0) {
        std::cerr << "Usage: forge-execd --ipc-fd <fd>\n";
        return EXIT_FAILURE;
    }

    std::mutex ipcWriteMutex;
    std::string readBuf;
    std::string firstLine;
    if (!readLineFromFd(ipcFd, readBuf, firstLine)) {
        return EXIT_FAILURE;
    }

    nlohmann::json reqJson;
    try {
        reqJson = nlohmann::json::parse(firstLine);
    } catch (const std::exception& ex) {
        writeLine(ipcFd, ipcWriteMutex,
                  {{"type", "completed"},
                   {"finalState", static_cast<int>(forge::execution::JobState::Failed)},
                   {"stderr", std::string("Invalid worker request JSON: ") + ex.what()}});
        return EXIT_FAILURE;
    }

    forge::execution::ExecutionRequest req;
    req.jobId = reqJson.value("jobId", forge::execution::JobId{0});
    req.workspaceRoot = reqJson.value("workspaceRoot", std::string{});
    req.executablePath = reqJson.value("executablePath", std::string{});
    req.arguments = reqJson.value("arguments", std::vector<std::string>{});
    req.stdinData = reqJson.value("stdinData", std::string{});
    req.interactiveStdin = reqJson.value("interactiveStdin", false);
    req.workingDirectory = reqJson.value("workingDirectory", std::string{});
    req.maxCapturedBytes = reqJson.value("maxCapturedBytes", std::size_t{1024ULL * 1024ULL});
    req.requireCgroups = reqJson.value("requireCgroups", false);
    req.limits.timeout = std::chrono::milliseconds(reqJson.value("timeoutMs", 5000LL));
    req.limits.maxMemoryBytes =
        reqJson.value("maxMemoryBytes", std::uint64_t{512ULL * 1024ULL * 1024ULL});
    req.limits.maxCpuSeconds = reqJson.value("maxCpuSeconds", std::uint64_t{15});
    req.limits.maxFileSizeBytes =
        reqJson.value("maxFileSizeBytes", std::uint64_t{16ULL * 1024ULL * 1024ULL});
    req.limits.maxOpenFiles = reqJson.value("maxOpenFiles", std::uint32_t{64});
    req.limits.maxProcesses = reqJson.value("maxProcesses", std::uint32_t{0});
    req.limits.maxTotalOutputBytes =
        reqJson.value("maxTotalOutputBytes", std::size_t{4ULL * 1024ULL * 1024ULL});

    auto sendFailure = [&](const std::string& msg) {
        writeLine(ipcFd, ipcWriteMutex,
                  {{"type", "completed"},
                   {"jobId", req.jobId},
                   {"finalState", static_cast<int>(forge::execution::JobState::Failed)},
                   {"exitCode", -1},
                   {"termSignal", 0},
                   {"exitedNormally", false},
                   {"timedOut", false},
                   {"cancelled", false},
                   {"outputFlooded", false},
                   {"stdout", ""},
                   {"stderr", msg},
                   {"stdoutTruncated", false},
                   {"stderrTruncated", false},
                   {"durationMs", 0}});
    };

    const auto val = forge::execution::RequestValidator::validateExecutionRequest(req);
    if (!val.ok) {
        sendFailure(val.error);
        return EXIT_FAILURE;
    }

    forge::workspace::WorkspaceManager ws;
    const auto openRes = ws.open(forge::workspace::WorkspaceInfo::fromPath(req.workspaceRoot));
    if (!openRes.ok) {
        sendFailure(openRes.error);
        return EXIT_FAILURE;
    }

    const auto resolvedExe = ws.resolveInsideWorkspace(req.executablePath);
    std::error_code ec;
    if (!resolvedExe.ok || !std::filesystem::exists(resolvedExe.path, ec) ||
        !std::filesystem::is_regular_file(resolvedExe.path, ec) ||
        ::access(resolvedExe.path.c_str(), X_OK) != 0) {
        sendFailure("Executable missing or not runnable: " + req.executablePath.string());
        return EXIT_FAILURE;
    }

    std::filesystem::path cwd = ws.current().rootPath;
    if (!req.workingDirectory.empty()) {
        const auto resolvedCwd = ws.resolveInsideWorkspace(req.workingDirectory);
        if (!resolvedCwd.ok || !std::filesystem::is_directory(resolvedCwd.path, ec)) {
            sendFailure("Invalid working directory: " + req.workingDirectory.string());
            return EXIT_FAILURE;
        }
        cwd = resolvedCwd.path;
    }

    const ScopedScratchDir scratchDir(req.jobId);

    const auto relExe = std::filesystem::relative(resolvedExe.path, ws.current().rootPath, ec);
    const std::filesystem::path exeInSandbox =
        std::filesystem::path("/workspace") / (ec ? resolvedExe.path.filename() : relExe);
    auto relCwd = std::filesystem::relative(cwd, ws.current().rootPath, ec);
    if (ec) {
        relCwd = ".";
    }

    std::vector<std::string> childArgv;
    childArgv.reserve(1 + req.arguments.size());
    childArgv.push_back(exeInSandbox.string());
    for (const auto& arg : req.arguments) {
        childArgv.push_back(arg);
    }

    forge::process::ProcessRunRequest procReq;
    procReq.executable = exeInSandbox.string();
    procReq.argv = std::move(childArgv);
    procReq.workingDirectory = cwd;
    procReq.stdinData = req.stdinData;
    procReq.timeout = req.limits.timeout;
    procReq.maxCapturedBytes = req.maxCapturedBytes;
    procReq.limits = req.limits;

    // Fail-closed sandbox: always enabled in forge-execd.
    procReq.sandbox.enabled = true;
    procReq.sandbox.workspaceRoot = ws.current().rootPath;
    procReq.sandbox.workspaceReadOnly = true;
    procReq.sandbox.workingSubdir = relCwd;
    procReq.sandbox.allowNetwork = false;
    procReq.sandbox.enableSeccomp = true;
    procReq.sandbox.applyResourceLimits = true;
    procReq.sandbox.requireCgroups = req.requireCgroups;

    std::atomic<bool> cancelFlag{false};
    forge::process::StdinChannel stdinChannel;

    std::jthread controlReader([&](std::stop_token) {
        std::string line;
        while (readLineFromFd(ipcFd, readBuf, line)) {
            try {
                const auto msg = nlohmann::json::parse(line);
                const std::string type = msg.value("type", std::string{});
                if (type == "stdin") {
                    stdinChannel.write(msg.value("data", std::string{}));
                } else if (type == "eof") {
                    stdinChannel.closeEof();
                } else if (type == "cancel") {
                    cancelFlag.store(true, std::memory_order_release);
                }
            } catch (...) {
                // Ignore malformed control messages.
            }
        }
    });

    const auto startedAt = std::chrono::steady_clock::now();
    const auto procRes = forge::process::ProcessRunner::run(
        procReq, &cancelFlag,
        [&](std::string_view chunk) {
            writeLine(ipcFd, ipcWriteMutex,
                      {{"type", "stdout"}, {"data", std::string(chunk)}});
        },
        [&](std::string_view chunk) {
            writeLine(ipcFd, ipcWriteMutex,
                      {{"type", "stderr"}, {"data", std::string(chunk)}});
        },
        req.interactiveStdin ? &stdinChannel : nullptr);
    const auto finishedAt = std::chrono::steady_clock::now();
    const auto durationMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(finishedAt - startedAt).count();

    forge::execution::JobState finalState = forge::execution::JobState::Completed;
    std::string stderrText = procRes.stderrText;
    if (!procRes.launched) {
        finalState = forge::execution::JobState::Failed;
        stderrText = "Isolation/launch failed closed: " + procRes.launchError;
    } else if (procRes.cancelled) {
        finalState = forge::execution::JobState::Cancelled;
    } else if (procRes.outputFlooded) {
        finalState = forge::execution::JobState::Failed;
        stderrText.append("\n[FORGE] Execution terminated: output flood limit exceeded.\n");
    } else if (procRes.timedOut) {
        finalState = forge::execution::JobState::TimedOut;
    } else if (!procRes.exitedNormally || procRes.exitCode != 0) {
        finalState = forge::execution::JobState::Failed;
    }

    writeLine(ipcFd, ipcWriteMutex,
              {{"type", "completed"},
               {"jobId", req.jobId},
               {"finalState", static_cast<int>(finalState)},
               {"exitCode", procRes.exitCode},
               {"termSignal", procRes.termSignal},
               {"exitedNormally", procRes.exitedNormally},
               {"timedOut", procRes.timedOut},
               {"cancelled", procRes.cancelled},
               {"outputFlooded", procRes.outputFlooded},
               {"stdout", procRes.stdoutText},
               {"stderr", stderrText},
               {"stdoutTruncated", procRes.stdoutTruncated},
               {"stderrTruncated", procRes.stderrTruncated},
               {"durationMs", durationMs}});

    ::shutdown(ipcFd, SHUT_RDWR);
    ::close(ipcFd);
    return EXIT_SUCCESS;
}
