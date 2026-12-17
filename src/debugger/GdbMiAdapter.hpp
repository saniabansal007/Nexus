#pragma once

#include "debugger/IDebuggerAdapter.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <thread>
#include <unordered_map>

namespace forge::debugger {

/// Asynchronous GDB Machine Interface (GDB/MI) adapter.
/// Spawns `gdb --interpreter=mi3 --quiet` over pipes and reads/parses MI records
/// on a dedicated background thread using poll().
class GdbMiAdapter final : public IDebuggerAdapter {
public:
    GdbMiAdapter() = default;
    ~GdbMiAdapter() override;

    GdbMiAdapter(const GdbMiAdapter&) = delete;
    GdbMiAdapter& operator=(const GdbMiAdapter&) = delete;

    [[nodiscard]] bool startSession(const DebugSessionConfig& config,
                                    DebuggerCallbacks callbacks,
                                    std::string& errorOut) override;
    [[nodiscard]] bool loadSymbols(std::string_view executablePath,
                                   std::string& errorOut) override;
    [[nodiscard]] bool runTarget(std::string& errorOut) override;
    [[nodiscard]] bool continueExecution(std::string& errorOut) override;
    [[nodiscard]] bool pauseExecution(std::string& errorOut) override;
    [[nodiscard]] bool stepOver(std::string& errorOut) override;
    [[nodiscard]] bool stepInto(std::string& errorOut) override;
    [[nodiscard]] bool stepOut(std::string& errorOut) override;
    [[nodiscard]] bool addBreakpoint(const BreakpointSpec& breakpoint,
                                     std::string& errorOut) override;
    [[nodiscard]] bool removeBreakpoint(const std::string& filePath,
                                        std::uint32_t line,
                                        std::string& errorOut) override;
    [[nodiscard]] bool requestCallStack(std::string& errorOut) override;
    [[nodiscard]] bool requestLocals(int frameLevel, std::string& errorOut) override;
    [[nodiscard]] bool evaluateExpression(std::string_view expression,
                                          int frameLevel,
                                          std::string& errorOut) override;
    bool stopSession() override;
    [[nodiscard]] bool sendRawCommand(std::string_view miCommand,
                                      std::uint64_t& tokenOut,
                                      std::string& errorOut) override;

    [[nodiscard]] DebuggerState state() const noexcept override;
    [[nodiscard]] bool isActive() const noexcept override;

private:
    enum class PendingKind {
        LoadSymbols,
        SetArgs,
        SetInferiorTty,
        BreakInsert,
        BreakDelete,
        StackListFrames,
        StackSelectFrame,
        StackListVariables,
        EvalExpression,
        ExecRun,
        ExecContinue,
        ExecInterrupt,
        ExecStep,
        GdbExit,
        Raw
    };

    struct PendingCommand {
        PendingKind kind{PendingKind::Raw};
        BreakpointSpec breakpoint;
        int gdbId{-1};
        std::string expression;
    };

    void readerLoop(std::stop_token stopToken, std::chrono::milliseconds stopTimeout);
    void handleStdoutLine(std::string_view line);
    void handleMiRecord(const MiRecord& record);
    void setState(DebuggerState nextState);
    bool sendCommandLocked(PendingKind kind, std::string_view commandBody,
                           std::uint64_t& tokenOut, std::string& errorOut,
                           BreakpointSpec breakpoint = {}, int gdbId = -1,
                           std::string expression = {});
    bool sendExecutionControlCommand(PendingKind kind, std::string_view commandBody,
                                     DebuggerState requiredState, const char* actionName,
                                     std::string& errorOut);
    bool writeAllLocked(std::string_view data, std::string& errorOut);
    void closePipeFds() noexcept;
    void terminateAndReapChild(std::chrono::milliseconds waitTimeout,
                               int& exitCodeOut, int& termSignalOut) noexcept;

    mutable std::mutex stateMutex_;
    DebuggerState state_{DebuggerState::Idle};
    DebuggerCallbacks callbacks_;
    std::unordered_map<std::uint64_t, PendingCommand> pendingCommands_;
    std::vector<BreakpointInfo> breakpoints_;
    std::uint64_t nextToken_{1};

    std::mutex writeMutex_;
    int stdinWriteFd_{-1};
    int stdoutReadFd_{-1};
    int stderrReadFd_{-1};
    int inferiorPtyMasterFd_{-1};
    int wakeupPipe_[2]{-1, -1};

    std::atomic<pid_t> childPid_{-1};
    std::atomic<bool> active_{false};
    std::atomic<bool> stopRequested_{false};

    std::jthread readerThread_;
};

} // namespace forge::debugger
