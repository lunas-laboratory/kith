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

void Lexer::skipComment() {
    while (peek() != '\0' && peek() != '\n') advance();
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
    if (word == "break") return make(TokenKind::Break, word, pos);
    if (word == "continue") return make(TokenKind::Continue, word, pos);
    if (word == "return") return make(TokenKind::Return, word, pos);
    if (word == "true") return make(TokenKind::True, word, pos);
    if (word == "false") return make(TokenKind::False, word, pos);
    return make(TokenKind::Identifier, word, pos);
}

Token Lexer::number() {
    const std::size_t start = current_;
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
        advance(); advance();
        const std::size_t digitsStart = current_;
        while (std::isxdigit(static_cast<unsigned char>(peek()))) advance();
        const std::string raw = source_.substr(start, current_ - start);
        Token token = make(TokenKind::Integer, raw, pos);
        if (current_ == digitsStart) {
            diagnostics_.error(pos, "K007", "Hexadecimal literal requires at least one digit.",
                               "Write a value such as 0x100 or 0xFF.");
        } else {
            try {
                token.integer = std::stoll(source_.substr(digitsStart, current_ - digitsStart), nullptr, 16);
            } catch (...) {
                diagnostics_.error(pos, "K002", "Numeric literal is outside the supported range.",
                                   "Use a representable 64-bit integer or finite decimal value.");
            }
        }
        return token;
    }
    while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
    bool isFloat = false;
    if (peek() == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
        isFloat = true;
        advance();
        while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
    }
    if (peek() == '_') {
        if (source_.compare(current_, 3, "_ms") == 0 ||
            source_.compare(current_, 3, "_ns") == 0) {
            advance(); advance(); advance();
        } else if (source_.compare(current_, 2, "_s") == 0) {
            advance(); advance();
        }
    }
    const std::string raw = source_.substr(start, current_ - start);
    const std::size_t suffixAt = raw.find('_');
    const std::string numericRaw = raw.substr(0, suffixAt);
    Token token = make(isFloat ? TokenKind::Float : TokenKind::Integer, raw, pos);
    try {
        if (isFloat) token.floating = std::stod(numericRaw);
        else token.integer = std::stoll(numericRaw);
    } catch (...) {
        diagnostics_.error(pos, "K002", "Numeric literal is outside the supported range.",
                           "Use a representable 64-bit integer or finite decimal value.");
    }
    return token;
}

Token Lexer::stringLiteral() {
    const SourcePos pos{file_, baseLine_ + line_ - 1,
        line_ == 1 ? baseColumn_ + column_ - 1 : column_};
    advance();
    std::string value;
    while (peek() != '\0' && peek() != '"') {
        if (peek() == '\n') {
            diagnostics_.error(pos, "K003", "String literal cannot cross a physical line.",
                               "Close the string on this line or use \\n for a newline.");
            break;
        }
        if (peek() == '\\') {
            advance();
            const char escaped = advance();
            switch (escaped) {
                case 'n': value.push_back('\n'); break;
                case 'r': value.push_back('\r'); break;
                case 't': value.push_back('\t'); break;
                case '"': value.push_back('"'); break;
                case '\\': value.push_back('\\'); break;
                case '\0': break;
                default:
                    diagnostics_.error(pos, "K004", "Unknown escape sequence.",
                                       "Supported escapes are newline, carriage return, tab, quote, and backslash.");
                    value.push_back(escaped);
                    break;
            }
        } else {
            value.push_back(advance());
        }
    }
    if (peek() == '"') advance();
    else diagnostics_.error(pos, "K005", "Unterminated string literal.",
                            "Add a closing double quote.");
    return make(TokenKind::String, std::move(value), pos);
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
        if (c == '/' && peek(1) == '/') { skipComment(); continue; }
        if (c == '#') {
            const SourcePos directivePos{file_, baseLine_ + line_ - 1,
                line_ == 1 ? baseColumn_ + column_ - 1 : column_};
            const std::size_t start = current_;
            while (peek() != '\0' && peek() != '\n') advance();
            std::string directive = source_.substr(start, current_ - start);
            while (!directive.empty() && std::isspace(static_cast<unsigned char>(directive.back())))
                directive.pop_back();
            std::size_t first = directive.find_first_not_of(" \t");
            if (first != std::string::npos) directive.erase(0, first);
            else directive.clear();

            const std::string prefix = "#use";
            const bool isUse = directive.rfind(prefix, 0) == 0 &&
                (directive.size() == prefix.size() ||
                 std::isspace(static_cast<unsigned char>(directive[prefix.size()])));
            if (!isUse) {
                diagnostics_.error(directivePos, "K008", "Unknown compiler directive.",
                    "Declare a module with #use <module> or #use \"file.kth\".");
                continue;
            }
            std::string module = directive.size() > prefix.size()
                ? directive.substr(prefix.size()) : std::string();
            std::size_t moduleStart = module.find_first_not_of(" \t");
            module = moduleStart == std::string::npos ? std::string() : module.substr(moduleStart);
            if (module.empty()) {
                diagnostics_.error(directivePos, "K009", "Expected a module name or file path after #use.",
                    "Write #use process, #use draw, or #use \"./math.kth\".");
                continue;
            }
            Token token = make(TokenKind::Directive, module, directivePos);
            if (!module.empty() && module.front() == '"') {
                if (module.size() < 2 || module.back() != '"') {
                    diagnostics_.error(directivePos, "K011",
                        "Unclosed file path in #use directive.",
                        "Write #use \"./math.kth\" with matching quotes.");
                    continue;
                }
                token.text = module.substr(1, module.size() - 2);
                token.integer = 1;
                if (token.text.empty()) {
                    diagnostics_.error(directivePos, "K011",
                        "Empty file path in #use directive.",
                        "Write #use \"./math.kth\".");
                    continue;
                }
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
            case ';': tokens.push_back(make(TokenKind::Semicolon, ";", pos)); break;
            case '.': tokens.push_back(make(TokenKind::Dot, ".", pos)); break;
            case '+': tokens.push_back(make(TokenKind::Plus, "+", pos)); break;
            case '-': tokens.push_back(make(TokenKind::Minus, "-", pos)); break;
            case '*': tokens.push_back(make(TokenKind::Star, "*", pos)); break;
            case '/': tokens.push_back(make(TokenKind::Slash, "/", pos)); break;
            case '%': tokens.push_back(make(TokenKind::Percent, "%", pos)); break;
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
            case '<': {
                const bool doubled = match('=');
                tokens.push_back(make(doubled ? TokenKind::LessEqual : TokenKind::Less,
                                      doubled ? "<=" : "<", pos));
                break;
            }
            case '>': {
                const bool doubled = match('=');
                tokens.push_back(make(doubled ? TokenKind::GreaterEqual : TokenKind::Greater,
                                      doubled ? ">=" : ">", pos));
                break;
            }
            case '&': {
                if (match('&')) {
                    tokens.push_back(make(TokenKind::AmpAmp, "&&", pos));
                } else {
                    diagnostics_.error(pos, "K006", "Unexpected character '&'.",
                                       "Use && for logical and.");
                }
                break;
            }
            case '|': {
                if (match('|')) {
                    tokens.push_back(make(TokenKind::PipePipe, "||", pos));
                } else {
                    diagnostics_.error(pos, "K006", "Unexpected character '|'.",
                                       "Use || for logical or.");
                }
                break;
            }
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
