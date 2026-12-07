#include "lexer.hpp"
#include <cctype>
#include <limits>

namespace kith {
Lexer::Lexer(std::string file, std::string source, Diagnostics& diagnostics,
             int baseLine, int baseColumn)
    : file_(std::move(file)), source_(std::move(source)),
      diagnostics_(diagnostics), baseLine_(baseLine), baseColumn_(baseColumn) {}

char Lexer::peek(int lookahead) const {
    const auto at = current_ + static_cast<std::size_t>(lookahead);
    return at < source_.size() ? source_[at] : '\0';
}

char Lexer::advance() {
    const char c = peek();
    if (c == '\n') { ++line_; column_ = 1; }
    else { ++column_; }
    if (current_ < source_.size()) ++current_;
    return c;
}

bool Lexer::match(char expected) {
    if (peek() != expected) return false;
    advance();
    return true;
}

Token Lexer::make(TokenKind kind, std::string text, SourcePos pos) {
    return Token{kind, std::move(text), std::move(pos), 0};
}

Token Lexer::operatorOrCompound(TokenKind kind, std::string text, SourcePos pos) {
    if (match('=')) return make(TokenKind::CompoundAssign, std::move(text), std::move(pos));
    return make(kind, std::move(text), std::move(pos));
}

void Lexer::skipComment() {
    while (peek() != '\0' && peek() != '\n') advance();
}

void Lexer::skipBlockComment() {
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};
    advance(); advance();
    int depth = 1;
    while (peek() != '\0') {
        if (peek() == '/' && peek(1) == '*') { advance(); advance(); ++depth; continue; }
        if (peek() == '*' && peek(1) == '/') {
            advance(); advance();
            if (--depth == 0) return;
            continue;
        }
        advance();
    }
    diagnostics_.error(pos, "K012", "Unterminated block comment.",
                       "Close the comment with */.");
}

Token Lexer::identifier() {
    const std::size_t start = current_;
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};
    while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')
        advance();
    const std::string word = source_.substr(start, current_ - start);
    if (word == "func") return make(TokenKind::Func, word, pos);
    if (word == "struct") return make(TokenKind::Struct, word, pos);
    if (word == "fixed") return make(TokenKind::Fixed, word, pos);
    if (word == "if") return make(TokenKind::If, word, pos);
    if (word == "elif") return make(TokenKind::Elif, word, pos);
    if (word == "else") return make(TokenKind::Else, word, pos);
    if (word == "while") return make(TokenKind::While, word, pos);
    if (word == "for") return make(TokenKind::For, word, pos);
    if (word == "repeat") return make(TokenKind::Repeat, word, pos);
    if (word == "match") return make(TokenKind::Match, word, pos);
    if (word == "global") return make(TokenKind::Global, word, pos);
    if (word == "free") return make(TokenKind::Free, word, pos);
    if (word == "break") return make(TokenKind::Break, word, pos);
    if (word == "continue") return make(TokenKind::Continue, word, pos);
    if (word == "return") return make(TokenKind::Return, word, pos);
    if (word == "true") return make(TokenKind::True, word, pos);
    if (word == "false") return make(TokenKind::False, word, pos);
    return make(TokenKind::Identifier, word, pos);
}

std::string Lexer::digits(bool (*isDigit)(char)) {
    std::string clean;
    while (true) {
        if (isDigit(peek())) {
            clean.push_back(advance());
        } else if (peek() == '_' && !clean.empty() && isDigit(peek(1))) {
            advance();
        } else {
            break;
        }
    }
    return clean;
}

namespace {
bool isDecimalDigit(char c) { return c >= '0' && c <= '9'; }
bool isHexDigit(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }
bool isBinaryDigit(char c) { return c == '0' || c == '1'; }
}

Token Lexer::number() {
    const std::size_t start = current_;
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};

    const char radixMark = peek() == '0' ? static_cast<char>(std::tolower(
        static_cast<unsigned char>(peek(1)))) : '\0';
    if (radixMark == 'x' || radixMark == 'b') {
        advance(); advance();
        const bool hex = radixMark == 'x';
        const std::string clean = digits(hex ? isHexDigit : isBinaryDigit);
        Token token = make(TokenKind::Integer, source_.substr(start, current_ - start), pos);
        if (clean.empty()) {
            diagnostics_.error(pos, "K007", hex
                ? "Hexadecimal literal requires at least one digit."
                : "Binary literal requires at least one digit.",
                hex ? "Write a value such as 0x100 or 0xFF." : "Write a value such as 0b1010.");
        } else if (std::isalnum(static_cast<unsigned char>(peek()))) {
            diagnostics_.error(pos, "K007", std::string("Invalid digit '") + peek() +
                (hex ? "' in hexadecimal literal." : "' in binary literal."),
                hex ? "Hexadecimal digits are 0-9 and A-F." : "Binary digits are 0 and 1.");
            while (std::isalnum(static_cast<unsigned char>(peek()))) advance();
        } else {
            try {
                token.integer = static_cast<std::int64_t>(std::stoull(clean, nullptr, hex ? 16 : 2));
            } catch (...) {
                diagnostics_.error(pos, "K002", "Numeric literal does not fit in 64 bits.",
                                   "Use at most 16 hexadecimal or 64 binary digits.");
            }
        }
        return token;
    }

    std::string clean = digits(isDecimalDigit);
    bool isFloat = false;
    if (peek() == '.' && isDecimalDigit(peek(1))) {
        // 127.0.0.1 stays one host string; 1.5 stays a float.
        std::size_t look = current_ + 1;
        while (look < source_.size() && isDecimalDigit(source_[look])) ++look;
        if (look < source_.size() && source_[look] == '.' && look + 1 < source_.size() &&
            isDecimalDigit(source_[look + 1])) {
            clean.push_back(advance());
            clean += digits(isDecimalDigit);
            while (peek() == '.' && isDecimalDigit(peek(1))) {
                clean.push_back(advance());
                clean += digits(isDecimalDigit);
            }
            return make(TokenKind::String, source_.substr(start, current_ - start), pos);
        }
        isFloat = true;
        clean.push_back(advance());
        clean += digits(isDecimalDigit);
    }
    const char exponentSign = peek(1);
    if ((peek() == 'e' || peek() == 'E') &&
        (isDecimalDigit(exponentSign) ||
         ((exponentSign == '+' || exponentSign == '-') && isDecimalDigit(peek(2))))) {
        isFloat = true;
        clean.push_back(advance());
        if (peek() == '+' || peek() == '-') clean.push_back(advance());
        clean += digits(isDecimalDigit);
    }
    if (peek() == '_') {
        if (source_.compare(current_, 3, "_ms") == 0 ||
            source_.compare(current_, 3, "_ns") == 0) {
            advance(); advance(); advance();
        } else if (source_.compare(current_, 2, "_s") == 0) {
            advance(); advance();
        }
    }
    Token token = make(isFloat ? TokenKind::Float : TokenKind::Integer,
                       source_.substr(start, current_ - start), pos);
    try {
        if (isFloat) token.floating = std::stod(clean);
        else token.integer = std::stoll(clean);
    } catch (...) {
        diagnostics_.error(pos, "K002", "Numeric literal is outside the supported range.",
                           "Use a representable 64-bit integer or finite decimal value.");
    }
    return token;
}

bool Lexer::decodeEscape(const std::string& raw, std::size_t& at, std::string& out) {
    if (at + 1 >= raw.size() || raw[at] != '\\') return false;
    const char escaped = raw[at + 1];
    char byte = 0;
    switch (escaped) {
        case 'n': byte = '\n'; break;
        case 'r': byte = '\r'; break;
        case 't': byte = '\t'; break;
        case '"': case '\\': case '{': case '}': byte = escaped; break;
        case 'x': {
            if (at + 3 >= raw.size() || !std::isxdigit(static_cast<unsigned char>(raw[at + 2])) ||
                !std::isxdigit(static_cast<unsigned char>(raw[at + 3])))
                return false;
            byte = static_cast<char>(std::stoi(raw.substr(at + 2, 2), nullptr, 16));
            out.push_back(byte);
            at += 4;
            return true;
        }
        default: return false;
    }
    out.push_back(byte);
    at += 2;
    return true;
}

Token Lexer::stringLiteral() {
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};
    advance();
    std::string raw;
    int depth = 0;
    while (peek() != '\0' && (peek() != '"' || depth > 0)) {
        if (peek() == '\n') {
            diagnostics_.error(pos, "K003", "Text in quotes cannot continue on the next line.",
                               "Close the quote on this line, or write \\n inside the text for a new line.");
            break;
        }
        if (depth > 0) {
            if (peek() == '{') ++depth;
            else if (peek() == '}') --depth;
            else if (peek() == '"') {
                raw.push_back(advance());
                while (peek() != '\0' && peek() != '\n' && peek() != '"') {
                    if (peek() == '\\') raw.push_back(advance());
                    if (peek() != '\0' && peek() != '\n') raw.push_back(advance());
                }
                if (peek() == '"') raw.push_back(advance());
                continue;
            }
            raw.push_back(advance());
            continue;
        }
        if (peek() == '{') {
            ++depth;
            raw.push_back(advance());
            continue;
        }
        if (peek() == '\\') {
            const SourcePos escapePos{file_, baseLine_ + line_ - 1,
                line_ == 1 ? baseColumn_ + column_ - 1 : column_};
            std::size_t at = raw.size();
            raw.push_back(advance());
            if (peek() == '\0' || peek() == '\n') continue;
            raw.push_back(advance());
            if (raw.back() == 'x') {
                for (int i = 0; i < 2 && std::isxdigit(static_cast<unsigned char>(peek())); ++i)
                    raw.push_back(advance());
            }
            std::string ignored;
            if (!decodeEscape(raw, at, ignored))
                diagnostics_.error(escapePos, "K004", "Unknown escape sequence.",
                    "Supported escapes are \\n \\r \\t \\\" \\\\ \\{ \\} and \\xHH.");
            continue;
        }
        raw.push_back(advance());
    }
    if (peek() == '"') advance();
    else diagnostics_.error(pos, "K005", "The text is missing its closing quote.",
                            "Add a \" at the end of the text.");
    return make(TokenKind::String, std::move(raw), pos);
}

std::vector<Token> Lexer::scan() {
    std::vector<Token> tokens;
    if (source_.size() >= 3 &&
        static_cast<unsigned char>(source_[0]) == 0xEF &&
        static_cast<unsigned char>(source_[1]) == 0xBB &&
        static_cast<unsigned char>(source_[2]) == 0xBF) {
        current_ = 3;
        column_ = 4;
    }
    while (peek() != '\0') {
        const char c = peek();
        if (c == ' ' || c == '\t' || c == '\r') { advance(); continue; }
        if (c == '\n') {
            const SourcePos pos{file_, baseLine_ + line_ - 1,
                line_ == 1 ? baseColumn_ + column_ - 1 : column_};
            advance();
            tokens.push_back(make(TokenKind::Newline, "\\n", pos));
            continue;
        }
        if (c == '.' && peek(1) == '/' && peek(2) == '/') {
            advance();
            skipComment();
            continue;
        }
        if (c == '/' && peek(1) == '*') { skipBlockComment(); continue; }
        if (c == '#') {
            // Like C++ #include, but the name comes right after #: #net, #process, #"./x.kth"
            const SourcePos directivePos{file_, baseLine_ + line_ - 1,
                line_ == 1 ? baseColumn_ + column_ - 1 : column_};
            advance();
            while (peek() == ' ' || peek() == '\t') advance();
            if (peek() == '\0' || peek() == '\n') {
                diagnostics_.error(directivePos, "K009",
                    "Expected a module name or file path after #.",
                    "Write #process, #draw, #net, or #\"./math.kth\".");
                continue;
            }
            Token token = make(TokenKind::Directive, "", directivePos);
            if (peek() == '"') {
                advance();
                std::string path;
                while (peek() != '\0' && peek() != '\n' && peek() != '"') path.push_back(advance());
                if (peek() != '"') {
                    diagnostics_.error(directivePos, "K011",
                        "Unclosed file path in # directive.",
                        "Write #\"./math.kth\" with matching quotes.");
                    while (peek() != '\0' && peek() != '\n') advance();
                    continue;
                }
                advance();
                while (peek() == ' ' || peek() == '\t' || peek() == '\r') advance();
                if (peek() != '\0' && peek() != '\n') {
                    diagnostics_.error(directivePos, "K008", "Unexpected text after # path.",
                        "Write #\"./math.kth\" alone on the line.");
                    while (peek() != '\0' && peek() != '\n') advance();
                    continue;
                }
                if (path.empty()) {
                    diagnostics_.error(directivePos, "K011",
                        "Empty file path in # directive.",
                        "Write #\"./math.kth\".");
                    continue;
                }
                token.text = std::move(path);
                token.integer = 1;
            } else if (std::isalpha(static_cast<unsigned char>(peek())) || peek() == '_') {
                while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')
                    token.text.push_back(advance());
                while (peek() == ' ' || peek() == '\t' || peek() == '\r') advance();
                if (peek() != '\0' && peek() != '\n') {
                    diagnostics_.error(directivePos, "K008", "Unexpected text after #" + token.text + ".",
                        "Write #" + token.text + " alone on the line.");
                    while (peek() != '\0' && peek() != '\n') advance();
                    continue;
                }
            } else {
                diagnostics_.error(directivePos, "K008", "Unknown compiler directive.",
                    "Write #process, #draw, #net, or #\"./math.kth\".");
                while (peek() != '\0' && peek() != '\n') advance();
                continue;
            }
            tokens.push_back(std::move(token));
            continue;
        }
        const SourcePos pos{file_, baseLine_ + line_ - 1,
            line_ == 1 ? baseColumn_ + column_ - 1 : column_};
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            tokens.push_back(identifier()); continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            tokens.push_back(number()); continue;
        }
        if (c == '"') { tokens.push_back(stringLiteral()); continue; }
        advance();
        switch (c) {
            case '{': tokens.push_back(make(TokenKind::LeftBrace, "{", pos)); break;
            case '}': tokens.push_back(make(TokenKind::RightBrace, "}", pos)); break;
            case '(': tokens.push_back(make(TokenKind::LeftParen, "(", pos)); break;
            case ')': tokens.push_back(make(TokenKind::RightParen, ")", pos)); break;
            case '[': tokens.push_back(make(TokenKind::LeftBracket, "[", pos)); break;
            case ']': tokens.push_back(make(TokenKind::RightBracket, "]", pos)); break;
            case ',': tokens.push_back(make(TokenKind::Comma, ",", pos)); break;
            case ':': tokens.push_back(make(TokenKind::Colon, ":", pos)); break;
            case ';': tokens.push_back(make(TokenKind::Semicolon, ";", pos)); break;
            case '.': tokens.push_back(make(TokenKind::Dot, ".", pos)); break;
            case '+': tokens.push_back(operatorOrCompound(TokenKind::Plus, "+", pos)); break;
            case '-': tokens.push_back(operatorOrCompound(TokenKind::Minus, "-", pos)); break;
            case '*': tokens.push_back(operatorOrCompound(TokenKind::Star, "*", pos)); break;
            case '/': tokens.push_back(operatorOrCompound(TokenKind::Slash, "/", pos)); break;
            case '%': tokens.push_back(operatorOrCompound(TokenKind::Percent, "%", pos)); break;
            case '^': tokens.push_back(operatorOrCompound(TokenKind::Caret, "^", pos)); break;
            case '~': tokens.push_back(make(TokenKind::Tilde, "~", pos)); break;
            case '=': {
                const bool doubled = match('=');
                tokens.push_back(make(doubled ? TokenKind::EqualEqual : TokenKind::Equal,
                                      doubled ? "==" : "=", pos));
                break;
            }
            case '!': {
                const bool doubled = match('=');
                tokens.push_back(make(doubled ? TokenKind::BangEqual : TokenKind::Bang,
                                      doubled ? "!=" : "!", pos));
                break;
            }
            case '<':
                if (match('<')) tokens.push_back(operatorOrCompound(TokenKind::ShiftLeft, "<<", pos));
                else if (match('=')) tokens.push_back(make(TokenKind::LessEqual, "<=", pos));
                else tokens.push_back(make(TokenKind::Less, "<", pos));
                break;
            case '>':
                if (peek() == '>' && peek(1) == '>') {
                    advance(); advance();
                    tokens.push_back(operatorOrCompound(TokenKind::ShiftRightLogical, ">>>", pos));
                } else if (match('>')) {
                    tokens.push_back(operatorOrCompound(TokenKind::ShiftRight, ">>", pos));
                } else if (match('=')) {
                    tokens.push_back(make(TokenKind::GreaterEqual, ">=", pos));
                } else {
                    tokens.push_back(make(TokenKind::Greater, ">", pos));
                }
                break;
            case '&':
                if (match('&')) tokens.push_back(make(TokenKind::AmpAmp, "&&", pos));
                else tokens.push_back(operatorOrCompound(TokenKind::Amp, "&", pos));
                break;
            case '|':
                if (match('|')) tokens.push_back(make(TokenKind::PipePipe, "||", pos));
                else tokens.push_back(operatorOrCompound(TokenKind::Pipe, "|", pos));
                break;
            default:
                diagnostics_.error(pos, "K006", std::string("Unexpected character '") + c + "'.",
                                   "Check spelling or remove the unsupported character.");
                break;
        }
    }
    tokens.push_back(make(TokenKind::End, "", SourcePos{file_, baseLine_ + line_ - 1, column_}));
    return tokens;
}
}
