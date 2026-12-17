#pragma once

#include "debugger/DebuggerTypes.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace forge::debugger {

/// Persistent line buffer for asynchronous GDB/MI stdout/stderr streams.
/// Accumulates arbitrary byte chunks and emits only complete newline-terminated lines,
/// preserving incomplete trailing fragments (e.g. a split token like "3") for the next read.
class GdbMiLineBuffer {
public:
    void append(std::string_view chunk);
    [[nodiscard]] std::vector<std::string> takeCompleteLines();
    [[nodiscard]] std::string_view pendingData() const noexcept;
    void clear() noexcept;

private:
    std::string buffer_;
};

/// Stateless parser for GDB Machine Interface (GDB/MI) output lines.
class GdbMiParser {
public:
    /// Parses a single GDB/MI line (without requiring a trailing newline).
    /// Returns true on success and populates |out|. Returns false with a diagnostic
    /// message in |errorOut| if the line is empty or malformed.
    [[nodiscard]] static bool parseLine(std::string_view line, MiRecord& out,
                                        std::string& errorOut);

    /// Quotes a string as a GDB/MI C-string literal ("...").
    [[nodiscard]] static std::string quoteCString(std::string_view text);
};

} // namespace forge::debugger
