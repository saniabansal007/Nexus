#pragma once

#include "debugger/DebuggerTypes.hpp"

#include <string>
#include <string_view>

namespace forge::debugger {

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
