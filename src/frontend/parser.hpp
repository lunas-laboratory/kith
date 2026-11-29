#pragma once

#include "ast.hpp"
#include "lexer.hpp"
#include <string>
#include <vector>

namespace kith {
class Parser {
public:
    Parser(std::string file, std::string source, Diagnostics& diagnostics,
           int baseLine = 1, int baseColumn = 1);
    Program parse(bool allowEntry = true);
    ExprPtr parseExpressionOnly();

private:
    const Token& peek(int lookahead = 0) const;
    bool check(TokenKind kind) const;
    bool match(TokenKind kind);
    Token consume(TokenKind kind, const std::string& message);
    bool takesName(TokenKind kind) const;
    Token consumeName(const std::string& message);
    void skipNewlines();
    Function parseFunction();
    StructDef parseStruct();
    std::vector<StmtPtr> parseBlock();
    StmtPtr parseStatement();
    bool looksLikeTargetAssign() const;
    StmtPtr parseIf();
    StmtPtr parseWhile();
    StmtPtr parseFor();
    StmtPtr parseForIn(const Token& item);
    StmtPtr parseForClause();
    StmtPtr parseRepeat();
    ExprPtr makeName(const std::string& name, SourcePos pos) const;
    ExprPtr makeInteger(std::int64_t value, SourcePos pos) const;
    ExprPtr makeBinary(std::string op, ExprPtr left, ExprPtr right, SourcePos pos) const;
    ExprPtr makeIndex(ExprPtr array, ExprPtr index, SourcePos pos) const;
    StmtPtr makeAssign(std::string name, ExprPtr value, SourcePos pos) const;
    ExprPtr parseExpression(int minimumPrecedence = 1);
    ExprPtr parseUnary();
    ExprPtr parsePrimary();
    ExprPtr parseString(const Token& token);
    int precedence(TokenKind kind) const;
    void recoverStatement();

    std::string file_;
    Diagnostics& diagnostics_;
    std::vector<Token> tokens_;
    std::size_t current_ = 0;
    int nextSynthetic_ = 0;
};
}
