#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace forge::debugger {

/// Represents a source-level breakpoint location.
struct BreakpointSpec {
    std::string filePath;
    std::uint32_t line{1};
    bool enabled{true};
};

/// Resolution status of a debugger breakpoint.
enum class BreakpointStatus {
    Pending,
    Verified,
    Unresolved,
    Invalid
};

[[nodiscard]] const char* toString(BreakpointStatus status) noexcept;

/// Runtime status of a tracked breakpoint.
struct BreakpointInfo {
    std::string filePath;
    std::uint32_t line{1};
    bool enabled{true};
    int gdbId{-1};
    BreakpointStatus status{BreakpointStatus::Pending};
    std::string message;
};

/// Source location reported when the target pauses.
struct DebugFrameLocation {
    std::string file;
    std::uint32_t line{0};
    std::string function;
    std::string address;
};

/// Single call stack frame returned by GDB/MI (-stack-list-frames).
struct StackFrame {
    int level{0};
    std::string function;
    std::string file;
    std::uint32_t line{0};
    std::string address;
};

/// Local variable or evaluated expression value returned by GDB/MI.
struct VariableEntry {
    std::string name;
    std::string type;
    std::string value;
    bool unavailable{false};
    bool truncated{false};
};

/// High-level lifecycle states of an asynchronous debugger session.
enum class DebuggerState {
    Idle,
    Starting,
    LoadingSymbols,
    Ready,
    Running,
    Paused,
    Stopping,
    Error
};

[[nodiscard]] const char* toString(DebuggerState state) noexcept;

/// Configuration for launching a GDB/MI debug session.
struct DebugSessionConfig {
    std::string gdbPath{"gdb"};
    std::string executablePath;
    std::string workingDirectory;
    std::vector<std::string> programArgs;
    std::vector<BreakpointSpec> initialBreakpoints;
    std::chrono::milliseconds stopTimeout{3000};

    // Sandbox configuration (mandatory for collaborative debugging).
    bool useSandbox{false};
    std::string workerExecutable;
    std::string workspaceRoot;
    std::uint64_t maxMemoryBytes{1024ULL * 1024ULL * 1024ULL};
    std::uint64_t maxCpuSeconds{30};
    std::uint64_t maxFileSizeBytes{16ULL * 1024ULL * 1024ULL};
    std::uint32_t maxOpenFiles{128};
};

/// Structured debugger error reported asynchronously or synchronously.
struct DebuggerError {
    std::string message;
    std::string miCode;
};

/// Recursive value representation for GDB/MI results (c-string, tuple, list).
struct MiValue {
    enum class Kind {
        String,
        Tuple,
        List
    };

    Kind kind{Kind::String};
    std::string stringValue;
    std::vector<std::pair<std::string, MiValue>> tupleFields;
    std::vector<MiValue> listItems;

    [[nodiscard]] const MiValue* findField(std::string_view key) const noexcept;
    [[nodiscard]] std::optional<std::string> getStringField(std::string_view key) const;
};

/// Kind of a parsed GDB/MI output line.
enum class MiRecordKind {
    Result,        // ^
    ExecAsync,     // *
    StatusAsync,   // +
    NotifyAsync,   // =
    ConsoleStream, // ~
    TargetStream,  // @
    LogStream,     // &
    Prompt         // (gdb)
};

/// Parsed representation of a single GDB/MI output record.
struct MiRecord {
    std::optional<std::uint64_t> token;
    MiRecordKind kind{MiRecordKind::Result};
    std::string recordClass;
    std::vector<std::pair<std::string, MiValue>> results;
    std::string streamText;
    std::string rawLine;

    [[nodiscard]] const MiValue* findResult(std::string_view key) const noexcept;
    [[nodiscard]] std::optional<std::string> getStringResult(std::string_view key) const;
};

/// Asynchronous callbacks invoked off the UI thread by IDebuggerAdapter.
struct DebuggerCallbacks {
    std::function<void(DebuggerState newState, DebuggerState oldState)> onStateChanged;
    std::function<void(const MiRecord& record)> onMiRecord;
    std::function<void(std::string_view stream, std::string_view text)> onOutput;
    std::function<void(const DebuggerError& error)> onError;
    std::function<void(const BreakpointInfo& breakpoint)> onBreakpointUpdated;
    std::function<void(const DebugFrameLocation& location)> onLocationChanged;
    std::function<void(const std::vector<StackFrame>& frames)> onCallStackUpdated;
    std::function<void(const std::vector<VariableEntry>& locals)> onLocalsUpdated;
    std::function<void(const std::string& expression, const VariableEntry& result)>
        onExpressionEvaluated;
    std::function<void(const std::string& reason, int exitCode)> onTargetTerminated;
    std::function<void(int exitCode, int termSignal)> onSessionEnded;
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::debugger
