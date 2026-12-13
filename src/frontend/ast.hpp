#pragma once

#include "../core/diagnostic.hpp"
#include "type.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace kith {
struct Expr;
struct Stmt;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

struct StringPart {
    std::string text;
    ExprPtr expression;
    SourcePos pos;
};

struct StructDef {
    std::string name;
    SourcePos pos;
    std::vector<std::string> fields;
    std::vector<Type> fieldTypes;
    std::vector<std::shared_ptr<Expr>> defaults;
};

struct EnumDef {
    std::string name;
    SourcePos pos;
    std::vector<std::string> members;
};

struct Expr {
    enum class Kind { Integer, Float, String, Name, Unary, Binary, Call, ArrayLiteral, Member, Index };
    Kind kind = Kind::Integer;
    Type type;
    int fieldIndex = -1;
    SourcePos pos;
    std::int64_t integer = 0;
    double floating = 0.0;
    std::string text;
    std::string label;
    std::vector<StringPart> stringParts;
    std::vector<ExprPtr> arguments;
    ExprPtr left;
    ExprPtr right;
};

inline ExprPtr cloneExpr(const Expr& expression) {
    auto copy = std::make_unique<Expr>();
    copy->kind = expression.kind;
    copy->type = expression.type;
    copy->fieldIndex = expression.fieldIndex;
    copy->pos = expression.pos;
    copy->integer = expression.integer;
    copy->floating = expression.floating;
    copy->text = expression.text;
    copy->label = expression.label;
    for (const auto& part : expression.stringParts)
        copy->stringParts.push_back({part.text,
            part.expression ? cloneExpr(*part.expression) : nullptr, part.pos});
    for (const auto& argument : expression.arguments)
        copy->arguments.push_back(cloneExpr(*argument));
    if (expression.left) copy->left = cloneExpr(*expression.left);
    if (expression.right) copy->right = cloneExpr(*expression.right);
    return copy;
}

struct Branch {
    ExprPtr condition;
    std::vector<StmtPtr> body;
};

struct Stmt {
    enum class Kind { Assign, Expression, If, While, For, Repeat, Break, Continue, Return, Block };
    Kind kind = Kind::Expression;
    SourcePos pos;
    std::string name;
    bool isFixed = false;
    bool together = false;
    bool attempt = false;
    ExprPtr target;
    ExprPtr expression;
    StmtPtr initializer;
    StmtPtr step;
    std::vector<Branch> branches;
    std::vector<StmtPtr> elseBody;
    std::vector<StmtPtr> body;
};

inline std::vector<StmtPtr> cloneStatements(const std::vector<StmtPtr>& statements);

inline StmtPtr cloneStmt(const Stmt& statement) {
    auto copy = std::make_unique<Stmt>();
    copy->kind = statement.kind;
    copy->pos = statement.pos;
    copy->name = statement.name;
    copy->isFixed = statement.isFixed;
    copy->together = statement.together;
    copy->attempt = statement.attempt;
    if (statement.target) copy->target = cloneExpr(*statement.target);
    if (statement.expression) copy->expression = cloneExpr(*statement.expression);
    if (statement.initializer) copy->initializer = cloneStmt(*statement.initializer);
    if (statement.step) copy->step = cloneStmt(*statement.step);
    for (const auto& branch : statement.branches)
        copy->branches.push_back({cloneExpr(*branch.condition), cloneStatements(branch.body)});
    copy->elseBody = cloneStatements(statement.elseBody);
    copy->body = cloneStatements(statement.body);
    return copy;
}

inline std::vector<StmtPtr> cloneStatements(const std::vector<StmtPtr>& statements) {
    std::vector<StmtPtr> copies;
    for (const auto& statement : statements) copies.push_back(cloneStmt(*statement));
    return copies;
}

struct GlobalDecl {
    std::string name;
    SourcePos pos;
};

struct Function {
    Function() = default;
    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;
    Function(Function&&) noexcept = default;
    Function& operator=(Function&&) noexcept = default;

    std::string name;
    std::string owner;
    SourcePos pos;
    std::vector<std::string> parameters;
    std::vector<std::shared_ptr<Expr>> defaults;
    std::vector<Type> parameterTypes;
    Type returnType;
    std::vector<StmtPtr> body;
    std::unordered_map<std::string, int> slots;
    std::vector<std::string> slotNames;
    std::vector<Type> slotTypes;
    std::vector<bool> slotGlobal;
    std::vector<GlobalDecl> globalDecls;
    bool topLevel = false;
};

struct Constant {
    std::string name;
    SourcePos pos;
    ExprPtr value;
};

struct SourceImport {
    std::string path;
    SourcePos pos;
};

struct Program {
    std::vector<StructDef> structs;
    std::vector<EnumDef> enums;
    std::vector<Function> functions;
    std::vector<Constant> constants;
    std::unordered_map<std::string, bool> modules;
    std::vector<SourceImport> imports;
};
}
