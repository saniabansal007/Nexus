#pragma once

#include "process/ProcessTypes.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace forge::execution {

using JobId = std::uint64_t;
using Timestamp = std::chrono::system_clock::time_point;

enum class CompilerToolchain {
    Gcc,
    Clang
};

/// Lifecycle states for build and execution jobs.
enum class JobState {
    Queued,
    Building,
    Running,
    Completed,
    Failed,
    TimedOut,
    Cancelled
};

enum class DiagnosticSeverity {
    Note,
    Warning,
    Error,
    FatalError
};

struct CompilerDiagnostic {
    std::filesystem::path file;
    std::uint32_t line{0};
    std::uint32_t column{0};
    DiagnosticSeverity severity{DiagnosticSeverity::Error};
    std::string message;
    std::string optionFlag;
};

struct ExitStatus {
    bool exitedNormally{false};
    int exitCode{-1};
    int termSignal{0};
    bool timedOut{false};
    bool cancelled{false};
};

struct ExecutionMetadata {
    JobId jobId{0};
    JobState finalState{JobState::Queued};
    Timestamp queuedAt{};
    std::optional<Timestamp> startedAt;
    std::optional<Timestamp> finishedAt;
    std::chrono::milliseconds duration{0};
    std::uint64_t peakMemoryBytes{0};
    pid_t rootPid{-1};
    pid_t processGroupId{-1};
    ExitStatus exitStatus{};
};

struct BuildRequest {
    JobId jobId{0};
    CompilerToolchain toolchain{CompilerToolchain::Gcc};
    std::filesystem::path workspaceRoot;
    std::vector<std::filesystem::path> sourceFiles;
    std::filesystem::path outputBinary;
    std::string cppStandard{"c++20"};
    bool debugSymbols{true};
    bool enableSandbox{true};
    std::vector<std::string> extraFlags;
    std::filesystem::path compilerOverride;
    std::chrono::milliseconds timeout{30'000};
};

struct BuildResult {
    ExecutionMetadata metadata;
    std::filesystem::path outputBinary;
    std::vector<CompilerDiagnostic> diagnostics;
    std::string stdoutText;
    std::string stderrText;
};

struct ExecutionRequest {
    JobId jobId{0};
    std::filesystem::path workspaceRoot;
    std::filesystem::path executablePath;
    std::vector<std::string> arguments;
    std::string stdinData;
    bool interactiveStdin{false};
    bool enableSandbox{true};
    bool requireCgroups{false};
    std::filesystem::path workingDirectory;
    std::vector<std::filesystem::path> cleanupPaths;
    forge::process::ResourceLimits limits{};
    std::size_t maxCapturedBytes{1024ULL * 1024ULL};
};

struct ExecutionResult {
    ExecutionMetadata metadata;
    std::string stdoutText;
    std::string stderrText;
    bool stdoutTruncated{false};
    bool stderrTruncated{false};
    bool outputFlooded{false};
};

[[nodiscard]] bool isTerminalState(JobState state) noexcept;
[[nodiscard]] bool canTransition(JobState from, JobState to) noexcept;
[[nodiscard]] std::string stateName(JobState state);
[[nodiscard]] std::string toolchainName(CompilerToolchain toolchain);

/// Enforces valid job state transitions and records lifecycle timestamps.
class JobStateMachine {
public:
    explicit JobStateMachine(JobId jobId, Timestamp queuedAt = std::chrono::system_clock::now());

    [[nodiscard]] JobId jobId() const noexcept;
    [[nodiscard]] JobState state() const noexcept;
    [[nodiscard]] Timestamp queuedAt() const noexcept;
    [[nodiscard]] std::optional<Timestamp> startedAt() const noexcept;
    [[nodiscard]] std::optional<Timestamp> finishedAt() const noexcept;

    bool transitionTo(JobState nextState, std::string& errorOut,
                      Timestamp at = std::chrono::system_clock::now());

private:
    JobId jobId_{0};
    JobState state_{JobState::Queued};
    Timestamp queuedAt_{};
    std::optional<Timestamp> startedAt_;
    std::optional<Timestamp> finishedAt_;
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::execution
