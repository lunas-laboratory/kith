#pragma once

#include "token.hpp"
#include "../core/diagnostic.hpp"
#include <string>
#include <vector>

namespace kith {
class Lexer {
public:
    Lexer(std::string file, std::string source, Diagnostics& diagnostics,
          int baseLine = 1, int baseColumn = 1);
    std::vector<Token> scan();
    static bool decodeEscape(const std::string& raw, std::size_t& at, std::string& out);

private:
    char peek(int lookahead = 0) const;
    char advance();
    bool match(char expected);
    Token make(TokenKind kind, std::string text, SourcePos pos);
    Token operatorOrCompound(TokenKind kind, std::string text, SourcePos pos);
    std::string digits(bool (*isDigit)(char));
    Token identifier();
    Token number();
    Token stringLiteral();
    void skipComment();
    void skipBlockComment();

    std::string file_;
    std::string source_;
    Diagnostics& diagnostics_;
    std::size_t current_ = 0;
    int line_ = 1;
    int column_ = 1;
    int baseLine_ = 1;
    int baseColumn_ = 1;
};
}
