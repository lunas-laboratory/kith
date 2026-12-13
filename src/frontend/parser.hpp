#pragma once

#include "ast.hpp"
#include "lexer.hpp"
#include <string>
#include <unordered_set>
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
    StructDef parseStruct(std::vector<Function>& methods);
    void parseEnum(Program& program);
    std::shared_ptr<Expr> parseDefault(const Token& name,
                                       const std::vector<std::shared_ptr<Expr>>& earlier);
    bool isDefaultValue(const Expr& expression) const;
    std::vector<StmtPtr> parseBlock();
    StmtPtr parseStatement();
    StmtPtr parseSimpleStatement();
    bool containsCall(const Expr& expression) const;
    bool isConstantValue(const Expr& expression) const;
    void collectAssignedNames(const Stmt& statement, std::unordered_set<std::string>& names) const;
    bool looksLikeTargetAssign() const;
    StmtPtr parseIf();
    StmtPtr parseWhile();
    StmtPtr parseFor();
    StmtPtr parseForIn(const Token& item, const Token* position);
    StmtPtr parseForClause();
    StmtPtr parseRepeat();
    bool matchTogether();
    void rejectTogether();
    StmtPtr makeCountedLoop(const std::string& counter, ExprPtr limit, SourcePos pos) const;
    StmtPtr expandNetScan(std::string result, ExprPtr call, std::vector<StmtPtr> body);
    StmtPtr parseMatch();
    StmtPtr parseGlobal();
    StmtPtr parseFree();
    ExprPtr makeName(const std::string& name, SourcePos pos) const;
    StmtPtr parseAttempt();
    ExprPtr makeInteger(std::int64_t value, SourcePos pos) const;
    ExprPtr makeBinary(std::string op, ExprPtr left, ExprPtr right, SourcePos pos) const;
    ExprPtr makeIndex(ExprPtr array, ExprPtr index, SourcePos pos) const;
    ExprPtr makeCall(std::string name, std::vector<ExprPtr> arguments, SourcePos pos) const;
    StmtPtr makeAssign(std::string name, ExprPtr value, SourcePos pos) const;
    ExprPtr parseExpression(int minimumPrecedence = 1);
    ExprPtr parseUnary();
    void parseArguments(Expr& call);
    ExprPtr parsePrimary();
    ExprPtr parseMap();
    ExprPtr parseString(const Token& token);
    static std::size_t interpolationEnd(const std::string& raw, std::size_t at);
    int precedence(TokenKind kind) const;
    void recoverStatement();

    std::string file_;
    Diagnostics& diagnostics_;
    std::vector<Token> tokens_;
    std::size_t current_ = 0;
    int nextSynthetic_ = 0;
    std::unordered_set<std::string> topLevelVariables_;
    std::vector<GlobalDecl>* globalDecls_ = nullptr;
};
}
