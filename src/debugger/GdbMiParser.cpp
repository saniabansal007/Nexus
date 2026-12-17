#include "debugger/GdbMiParser.hpp"

#include <cctype>
#include <charconv>

namespace forge::debugger {
namespace {

class Cursor {
public:
    explicit Cursor(std::string_view input) : input_(input) {}

    [[nodiscard]] bool eof() const noexcept { return pos_ >= input_.size(); }
    [[nodiscard]] char peek() const noexcept { return eof() ? '\0' : input_[pos_]; }
    [[nodiscard]] std::size_t pos() const noexcept { return pos_; }
    [[nodiscard]] std::string_view rest() const noexcept { return input_.substr(pos_); }

    char advance() noexcept {
        if (eof()) {
            return '\0';
        }
        return input_[pos_++];
    }

    void skipHorizontalSpace() noexcept {
        while (!eof() && (input_[pos_] == ' ' || input_[pos_] == '\t')) {
            ++pos_;
        }
    }

    bool consume(char expected) noexcept {
        if (peek() == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

private:
    std::string_view input_;
    std::size_t pos_{0};
};

bool isIdentifierChar(char ch) noexcept {
    const auto uch = static_cast<unsigned char>(ch);
    return std::isalnum(uch) != 0 || ch == '-' || ch == '_';
}

bool parseCString(Cursor& cur, std::string& out, std::string& errorOut) {
    if (!cur.consume('"')) {
        errorOut = "Expected opening '\"' for GDB/MI C-string.";
        return false;
    }
    out.clear();
    while (!cur.eof()) {
        const char ch = cur.advance();
        if (ch == '"') {
            return true;
        }
        if (ch != '\\') {
            out.push_back(ch);
            continue;
        }
        if (cur.eof()) {
            errorOut = "Unterminated escape sequence in GDB/MI C-string.";
            return false;
        }
        const char esc = cur.advance();
        switch (esc) {
        case '"':
            out.push_back('"');
            break;
        case '\\':
            out.push_back('\\');
            break;
        case 'n':
            out.push_back('\n');
            break;
        case 'r':
            out.push_back('\r');
            break;
        case 't':
            out.push_back('\t');
            break;
        case 'a':
            out.push_back('\a');
            break;
        case 'b':
            out.push_back('\b');
            break;
        case 'f':
            out.push_back('\f');
            break;
        case 'v':
            out.push_back('\v');
            break;
        case 'x': {
            unsigned int hexVal = 0;
            int digits = 0;
            while (digits < 2 && !cur.eof() &&
                   std::isxdigit(static_cast<unsigned char>(cur.peek())) != 0) {
                const char d = cur.advance();
                hexVal *= 16;
                if (d >= '0' && d <= '9') {
                    hexVal += static_cast<unsigned int>(d - '0');
                } else if (d >= 'a' && d <= 'f') {
                    hexVal += static_cast<unsigned int>(10 + (d - 'a'));
                } else {
                    hexVal += static_cast<unsigned int>(10 + (d - 'A'));
                }
                ++digits;
            }
            if (digits == 0) {
                errorOut = "Invalid \\x escape in GDB/MI C-string.";
                return false;
            }
            out.push_back(static_cast<char>(hexVal));
            break;
        }
        default:
            if (esc >= '0' && esc <= '7') {
                unsigned int octVal = static_cast<unsigned int>(esc - '0');
                for (int i = 0; i < 2 && !cur.eof(); ++i) {
                    const char next = cur.peek();
                    if (next < '0' || next > '7') {
                        break;
                    }
                    octVal = octVal * 8 + static_cast<unsigned int>(cur.advance() - '0');
                }
                out.push_back(static_cast<char>(octVal));
            } else {
                out.push_back(esc);
            }
            break;
        }
    }
    errorOut = "Unterminated GDB/MI C-string literal.";
    return false;
}

bool parseIdentifierDirect(Cursor& cur, std::string& out, std::string& errorOut) {
    out.clear();
    while (!cur.eof() && isIdentifierChar(cur.peek())) {
        out.push_back(cur.advance());
    }
    if (out.empty()) {
        errorOut = "Expected GDB/MI identifier.";
        return false;
    }
    return true;
}

bool parseValue(Cursor& cur, MiValue& out, std::string& errorOut);

bool parseResultPair(Cursor& cur, std::pair<std::string, MiValue>& out, std::string& errorOut) {
    if (!parseIdentifierDirect(cur, out.first, errorOut)) {
        return false;
    }
    if (!cur.consume('=')) {
        errorOut = "Expected '=' after GDB/MI variable '" + out.first + "'.";
        return false;
    }
    return parseValue(cur, out.second, errorOut);
}

bool parseTuple(Cursor& cur, MiValue& out, std::string& errorOut) {
    if (!cur.consume('{')) {
        errorOut = "Expected '{' for GDB/MI tuple.";
        return false;
    }
    out = MiValue{};
    out.kind = MiValue::Kind::Tuple;
    if (cur.consume('}')) {
        return true;
    }
    while (true) {
        std::pair<std::string, MiValue> pair;
        if (!parseResultPair(cur, pair, errorOut)) {
            return false;
        }
        out.tupleFields.push_back(std::move(pair));
        if (cur.consume(',')) {
            continue;
        }
        if (cur.consume('}')) {
            return true;
        }
        errorOut = "Expected ',' or '}' inside GDB/MI tuple.";
        return false;
    }
}

bool parseList(Cursor& cur, MiValue& out, std::string& errorOut) {
    if (!cur.consume('[')) {
        errorOut = "Expected '[' for GDB/MI list.";
        return false;
    }
    out = MiValue{};
    out.kind = MiValue::Kind::List;
    if (cur.consume(']')) {
        return true;
    }
    while (true) {
        const char ch = cur.peek();
        if (ch == '"' || ch == '{' || ch == '[') {
            MiValue item;
            if (!parseValue(cur, item, errorOut)) {
                return false;
            }
            out.listItems.push_back(std::move(item));
        } else {
            // Lists in GDB/MI can also contain result pairs like frames=[frame={...}]
            std::pair<std::string, MiValue> pair;
            if (!parseResultPair(cur, pair, errorOut)) {
                return false;
            }
            MiValue wrapper;
            wrapper.kind = MiValue::Kind::Tuple;
            wrapper.tupleFields.push_back(std::move(pair));
            out.listItems.push_back(std::move(wrapper));
        }
        if (cur.consume(',')) {
            continue;
        }
        if (cur.consume(']')) {
            return true;
        }
        errorOut = "Expected ',' or ']' inside GDB/MI list.";
        return false;
    }
}

bool parseValue(Cursor& cur, MiValue& out, std::string& errorOut) {
    const char ch = cur.peek();
    if (ch == '"') {
        out = MiValue{};
        out.kind = MiValue::Kind::String;
        return parseCString(cur, out.stringValue, errorOut);
    }
    if (ch == '{') {
        return parseTuple(cur, out, errorOut);
    }
    if (ch == '[') {
        return parseList(cur, out, errorOut);
    }
    errorOut = "Expected GDB/MI value ('\"', '{', or '[').";
    return false;
}

} // namespace

bool GdbMiParser::parseLine(std::string_view line, MiRecord& out, std::string& errorOut) {
    errorOut.clear();
    out = MiRecord{};

    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        line.remove_prefix(1);
    }
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
        line.remove_suffix(1);
    }

    if (line.empty()) {
        errorOut = "Empty GDB/MI line.";
        return false;
    }

    out.rawLine = std::string(line);

    if (line == "(gdb)") {
        out.kind = MiRecordKind::Prompt;
        return true;
    }

    Cursor cur(line);

    // Optional numeric token prefix (e.g., 42^done,...)
    std::string tokenDigits;
    while (!cur.eof() && std::isdigit(static_cast<unsigned char>(cur.peek())) != 0) {
        tokenDigits.push_back(cur.advance());
    }
    if (!tokenDigits.empty()) {
        std::uint64_t parsedToken = 0;
        const auto res = std::from_chars(tokenDigits.data(),
                                         tokenDigits.data() + tokenDigits.size(),
                                         parsedToken);
        if (res.ec != std::errc{}) {
            errorOut = "GDB/MI command token out of range.";
            return false;
        }
        out.token = parsedToken;
    }

    if (cur.eof()) {
        errorOut = "Unexpected end of line after GDB/MI token.";
        return false;
    }

    const char prefix = cur.advance();
    switch (prefix) {
    case '^':
        out.kind = MiRecordKind::Result;
        break;
    case '*':
        out.kind = MiRecordKind::ExecAsync;
        break;
    case '+':
        out.kind = MiRecordKind::StatusAsync;
        break;
    case '=':
        out.kind = MiRecordKind::NotifyAsync;
        break;
    case '~':
        out.kind = MiRecordKind::ConsoleStream;
        break;
    case '@':
        out.kind = MiRecordKind::TargetStream;
        break;
    case '&':
        out.kind = MiRecordKind::LogStream;
        break;
    default:
        errorOut = std::string("Unexpected GDB/MI record prefix '") + prefix + "'.";
        return false;
    }

    if (out.kind == MiRecordKind::ConsoleStream ||
        out.kind == MiRecordKind::TargetStream ||
        out.kind == MiRecordKind::LogStream) {
        if (!parseCString(cur, out.streamText, errorOut)) {
            return false;
        }
        cur.skipHorizontalSpace();
        if (!cur.eof()) {
            errorOut = "Unexpected trailing characters after GDB/MI stream record.";
            return false;
        }
        return true;
    }

    if (!parseIdentifierDirect(cur, out.recordClass, errorOut)) {
        return false;
    }

    while (cur.consume(',')) {
        if (cur.peek() == '{') {
            // Some status records (+download,{...}) use an anonymous tuple after ','.
            MiValue anon;
            if (!parseTuple(cur, anon, errorOut)) {
                return false;
            }
            out.results.emplace_back("status", std::move(anon));
        } else {
            std::pair<std::string, MiValue> pair;
            if (!parseResultPair(cur, pair, errorOut)) {
                return false;
            }
            out.results.push_back(std::move(pair));
        }
    }

    cur.skipHorizontalSpace();
    if (!cur.eof()) {
        errorOut = "Unexpected trailing characters in GDB/MI record.";
        return false;
    }

    return true;
}

std::string GdbMiParser::quoteCString(std::string_view text) {
    std::string quoted;
    quoted.reserve(text.size() + 2);
    quoted.push_back('"');
    for (const char ch : text) {
        switch (ch) {
        case '"':
            quoted += "\\\"";
            break;
        case '\\':
            quoted += "\\\\";
            break;
        case '\n':
            quoted += "\\n";
            break;
        case '\r':
            quoted += "\\r";
            break;
        case '\t':
            quoted += "\\t";
            break;
        default:
            quoted.push_back(ch);
            break;
        }
    }
    quoted.push_back('"');
    return quoted;
}

void GdbMiLineBuffer::append(std::string_view chunk) {
    buffer_.append(chunk);
}

std::vector<std::string> GdbMiLineBuffer::takeCompleteLines() {
    std::vector<std::string> lines;
    std::size_t searchFrom = 0;
    while (true) {
        const std::size_t nl = buffer_.find('\n', searchFrom);
        if (nl == std::string::npos) {
            break;
        }
        std::size_t lineEnd = nl;
        if (lineEnd > searchFrom && buffer_[lineEnd - 1] == '\r') {
            --lineEnd;
        }
        lines.emplace_back(buffer_.data() + searchFrom, lineEnd - searchFrom);
        searchFrom = nl + 1;
    }
    if (searchFrom > 0) {
        buffer_.erase(0, searchFrom);
    }
    return lines;
}

std::string_view GdbMiLineBuffer::pendingData() const noexcept {
    return buffer_;
}

void GdbMiLineBuffer::clear() noexcept {
    buffer_.clear();
}

} // namespace forge::debugger
