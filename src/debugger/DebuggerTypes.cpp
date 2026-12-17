#include "debugger/DebuggerTypes.hpp"

namespace forge::debugger {

const char* toString(BreakpointStatus status) noexcept {
    switch (status) {
    case BreakpointStatus::Pending:
        return "Pending";
    case BreakpointStatus::Verified:
        return "Verified";
    case BreakpointStatus::Unresolved:
        return "Unresolved";
    case BreakpointStatus::Invalid:
        return "Invalid";
    }
    return "Unknown";
}

const char* toString(DebuggerState state) noexcept {
    switch (state) {
    case DebuggerState::Idle:
        return "Idle";
    case DebuggerState::Starting:
        return "Starting";
    case DebuggerState::LoadingSymbols:
        return "LoadingSymbols";
    case DebuggerState::Ready:
        return "Ready";
    case DebuggerState::Running:
        return "Running";
    case DebuggerState::Paused:
        return "Paused";
    case DebuggerState::Stopping:
        return "Stopping";
    case DebuggerState::Error:
        return "Error";
    }
    return "Unknown";
}

const MiValue* MiValue::findField(std::string_view key) const noexcept {
    if (kind != Kind::Tuple) {
        return nullptr;
    }
    for (const auto& [fieldKey, fieldVal] : tupleFields) {
        if (fieldKey == key) {
            return &fieldVal;
        }
    }
    return nullptr;
}

std::optional<std::string> MiValue::getStringField(std::string_view key) const {
    const MiValue* val = findField(key);
    if (!val || val->kind != Kind::String) {
        return std::nullopt;
    }
    return val->stringValue;
}

const MiValue* MiRecord::findResult(std::string_view key) const noexcept {
    for (const auto& [fieldKey, fieldVal] : results) {
        if (fieldKey == key) {
            return &fieldVal;
        }
    }
    return nullptr;
}

std::optional<std::string> MiRecord::getStringResult(std::string_view key) const {
    const MiValue* val = findResult(key);
    if (!val || val->kind != MiValue::Kind::String) {
        return std::nullopt;
    }
    return val->stringValue;
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::debugger
