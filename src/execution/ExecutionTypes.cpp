#include "execution/ExecutionTypes.hpp"

namespace forge::execution {

bool isTerminalState(JobState state) noexcept {
    switch (state) {
    case JobState::Completed:
    case JobState::Failed:
    case JobState::TimedOut:
    case JobState::Cancelled:
        return true;
    case JobState::Queued:
    case JobState::Building:
    case JobState::Running:
        return false;
    }
    return true;
}

bool canTransition(JobState from, JobState to) noexcept {
    if (isTerminalState(from) || from == to) {
        return false;
    }

    switch (from) {
    case JobState::Queued:
        return to == JobState::Building || to == JobState::Running ||
               to == JobState::Cancelled || to == JobState::Failed;
    case JobState::Building:
        return to == JobState::Running || to == JobState::Completed ||
               to == JobState::Failed || to == JobState::TimedOut ||
               to == JobState::Cancelled;
    case JobState::Running:
        return to == JobState::Completed || to == JobState::Failed ||
               to == JobState::TimedOut || to == JobState::Cancelled;
    case JobState::Completed:
    case JobState::Failed:
    case JobState::TimedOut:
    case JobState::Cancelled:
        return false;
    }
    return false;
}

std::string stateName(JobState state) {
    switch (state) {
    case JobState::Queued:
        return "QUEUED";
    case JobState::Building:
        return "BUILDING";
    case JobState::Running:
        return "RUNNING";
    case JobState::Completed:
        return "COMPLETED";
    case JobState::Failed:
        return "FAILED";
    case JobState::TimedOut:
        return "TIMED_OUT";
    case JobState::Cancelled:
        return "CANCELLED";
    }
    return "UNKNOWN";
}

std::string toolchainName(CompilerToolchain toolchain) {
    switch (toolchain) {
    case CompilerToolchain::Gcc:
        return "g++";
    case CompilerToolchain::Clang:
        return "clang++";
    }
    return "g++";
}

JobStateMachine::JobStateMachine(JobId jobId, Timestamp queuedAt)
    : jobId_(jobId), queuedAt_(queuedAt) {}

JobId JobStateMachine::jobId() const noexcept {
    return jobId_;
}

JobState JobStateMachine::state() const noexcept {
    return state_;
}

Timestamp JobStateMachine::queuedAt() const noexcept {
    return queuedAt_;
}

std::optional<Timestamp> JobStateMachine::startedAt() const noexcept {
    return startedAt_;
}

std::optional<Timestamp> JobStateMachine::finishedAt() const noexcept {
    return finishedAt_;
}

bool JobStateMachine::transitionTo(JobState nextState, std::string& errorOut, Timestamp at) {
    if (!canTransition(state_, nextState)) {
        errorOut = "Invalid job state transition from " + stateName(state_) + " to " +
                   stateName(nextState);
        return false;
    }

    state_ = nextState;
    if ((nextState == JobState::Building || nextState == JobState::Running) &&
        !startedAt_.has_value()) {
        startedAt_ = at;
    }
    if (isTerminalState(nextState)) {
        finishedAt_ = at;
    }
    errorOut.clear();
    return true;
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::execution
