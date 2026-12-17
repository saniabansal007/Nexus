#pragma once

#include "debugger/DebuggerTypes.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace forge::debugger {

/// Abstract interface for asynchronous debugger backends (such as GDB/MI).
/// Keeps debugger protocol details isolated from UI components.
class IDebuggerAdapter {
public:
    virtual ~IDebuggerAdapter() = default;

    /// Launches the debugger asynchronously for the configured executable and loads symbols.
    [[nodiscard]] virtual bool startSession(const DebugSessionConfig& config,
                                            DebuggerCallbacks callbacks,
                                            std::string& errorOut) = 0;

    /// Loads or reloads debug symbols for |executablePath| in the active session.
    [[nodiscard]] virtual bool loadSymbols(std::string_view executablePath,
                                           std::string& errorOut) = 0;

    /// Starts (or restarts) inferior execution inside the active session (-exec-run).
    [[nodiscard]] virtual bool runTarget(std::string& errorOut) = 0;

    /// Resumes execution after a pause (-exec-continue).
    [[nodiscard]] virtual bool continueExecution(std::string& errorOut) = 0;

    /// Interrupts a running inferior (-exec-interrupt / SIGINT).
    [[nodiscard]] virtual bool pauseExecution(std::string& errorOut) = 0;

    /// Steps over the next source line (-exec-next).
    [[nodiscard]] virtual bool stepOver(std::string& errorOut) = 0;

    /// Steps into a function call (-exec-step).
    [[nodiscard]] virtual bool stepInto(std::string& errorOut) = 0;

    /// Steps out of the current function (-exec-finish).
    [[nodiscard]] virtual bool stepOut(std::string& errorOut) = 0;

    /// Inserts a breakpoint in the active session (-break-insert).
    [[nodiscard]] virtual bool addBreakpoint(const BreakpointSpec& breakpoint,
                                             std::string& errorOut) = 0;

    /// Removes a breakpoint at |filePath|:|line| (-break-delete).
    [[nodiscard]] virtual bool removeBreakpoint(const std::string& filePath,
                                                std::uint32_t line,
                                                std::string& errorOut) = 0;

    /// Queries the current call stack frames (-stack-list-frames).
    [[nodiscard]] virtual bool requestCallStack(std::string& errorOut) = 0;

    /// Queries local variables and arguments for |frameLevel| (-stack-list-variables).
    [[nodiscard]] virtual bool requestLocals(int frameLevel, std::string& errorOut) = 0;

    /// Evaluates an expression/variable in |frameLevel| (-data-evaluate-expression).
    [[nodiscard]] virtual bool evaluateExpression(std::string_view expression,
                                                  int frameLevel,
                                                  std::string& errorOut) = 0;

    /// Stops the debug session cleanly, terminating any leftover debugger process if needed.
    virtual bool stopSession() = 0;

    /// Sends a raw GDB/MI command asynchronously, returning the assigned command token.
    [[nodiscard]] virtual bool sendRawCommand(std::string_view miCommand,
                                              std::uint64_t& tokenOut,
                                              std::string& errorOut) = 0;

    [[nodiscard]] virtual DebuggerState state() const noexcept = 0;
    [[nodiscard]] virtual bool isActive() const noexcept = 0;
};

} // namespace forge::debugger
