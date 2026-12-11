#include "execution/DiagnosticParser.hpp"

#include <regex>
#include <sstream>
#include <string>

namespace forge::execution {

namespace {

DiagnosticSeverity parseSeverity(std::string_view text) noexcept {
    if (text == "warning") {
        return DiagnosticSeverity::Warning;
    }
    if (text == "note") {
        return DiagnosticSeverity::Note;
    }
    if (text == "fatal error") {
        return DiagnosticSeverity::FatalError;
    }
    return DiagnosticSeverity::Error;
}

} // namespace

std::vector<CompilerDiagnostic> DiagnosticParser::parse(std::string_view stderrText) {
    std::vector<CompilerDiagnostic> diagnostics;
    static const std::regex kPattern(
        R"(^(.+?):([0-9]+):([0-9]+):\s+(fatal error|error|warning|note):\s+(.+?)(?:\s+\[([^\]]+)\])?\r?$)");

    std::istringstream stream{std::string(stderrText)};
    std::string line;
    while (std::getline(stream, line)) {
        std::smatch match;
        if (std::regex_match(line, match, kPattern)) {
            CompilerDiagnostic diag;
            diag.file = match[1].str();
            diag.line = static_cast<std::uint32_t>(std::stoul(match[2].str()));
            diag.column = static_cast<std::uint32_t>(std::stoul(match[3].str()));
            diag.severity = parseSeverity(match[4].str());
            diag.message = match[5].str();
            if (match.size() > 6 && match[6].matched) {
                diag.optionFlag = match[6].str();
            }
            diagnostics.push_back(std::move(diag));
        }
    }
    return diagnostics;
}

} // namespace forge::execution
