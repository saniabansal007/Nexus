#pragma once

#include "execution/ExecutionTypes.hpp"

#include <string_view>
#include <vector>

namespace forge::execution {

/// Parses GCC and Clang diagnostic lines into structured CompilerDiagnostic entries.
class DiagnosticParser {
public:
    [[nodiscard]] static std::vector<CompilerDiagnostic> parse(std::string_view stderrText);
};

} // namespace forge::execution
