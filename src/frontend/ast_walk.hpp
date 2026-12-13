#pragma once

#include "ast.hpp"
#include <filesystem>

namespace kith {
template <typename Visit>
void visitExpressions(const Expr& expression, Visit&& visit) {
    visit(expression);
    if (expression.left) visitExpressions(*expression.left, visit);
    if (expression.right) visitExpressions(*expression.right, visit);
    for (const auto& argument : expression.arguments) visitExpressions(*argument, visit);
    for (const auto& part : expression.stringParts)
        if (part.expression) visitExpressions(*part.expression, visit);
}

template <typename Visit>
void visitStatement(const Stmt& statement, Visit&& visit);

template <typename Visit>
void visitStatements(const std::vector<StmtPtr>& statements, Visit&& visit) {
    for (const auto& statement : statements) visitStatement(*statement, visit);
}

template <typename Visit>
void visitStatement(const Stmt& statement, Visit&& visit) {
    visit(statement);
    if (statement.initializer) visitStatement(*statement.initializer, visit);
    if (statement.step) visitStatement(*statement.step, visit);
    for (const auto& branch : statement.branches) visitStatements(branch.body, visit);
    visitStatements(statement.elseBody, visit);
    visitStatements(statement.body, visit);
}

template <typename Visit>
void visitOwnExpressions(const Stmt& statement, Visit&& visit) {
    if (statement.target) visitExpressions(*statement.target, visit);
    if (statement.expression) visitExpressions(*statement.expression, visit);
    for (const auto& branch : statement.branches)
        if (branch.condition) visitExpressions(*branch.condition, visit);
}

template <typename Visit>
void visitAllExpressions(const std::vector<StmtPtr>& statements, Visit&& visit) {
    visitStatements(statements, [&](const Stmt& statement) {
        visitOwnExpressions(statement, visit);
    });
}

inline bool isPlainAssign(const Stmt& statement) {
    return statement.kind == Stmt::Kind::Assign && !statement.target && !statement.name.empty();
}

inline std::string placeName(const SourcePos& pos) {
    return std::filesystem::path(pos.file).filename().string() + ":" + std::to_string(pos.line) +
        ":" + std::to_string(pos.column);
}

inline bool isSyntheticName(const std::string& name) {
    return name.rfind("_kith_", 0) == 0;
}

inline bool isLibraryName(const std::string& name) {
    for (const char* prefix : {"_kith_list_", "_kith_sort_", "_kith_fmt_", "_kith_text_",
                               "_kith_builder_", "_kith_show"})
        if (name.rfind(prefix, 0) == 0) return true;
    return name == "_kith_scale_ten" || name == "_kith_scale_ten__attempt";
}

inline bool isPrecompiledName(const std::string& name) {
    return isLibraryName(name) || name.rfind("_kith_map_", 0) == 0 ||
        name.rfind("_kith_seen_", 0) == 0;
}

inline bool makesNewContainer(const Expr& expression) {
    if (expression.type != ValueType::Array && expression.type != ValueType::Struct &&
        expression.type != ValueType::Map)
        return false;
    if (expression.kind == Expr::Kind::ArrayLiteral) return true;
    return expression.kind == Expr::Kind::Call && expression.text != "array.push" &&
        expression.text != "array.concat" && expression.text != "array.pop" &&
        expression.text != "array.insert" && expression.text != "array.sort" &&
        expression.text != "array.reverse" &&
        expression.text != "read" && expression.text != "write" &&
        expression.text != "compiler.black_box" && expression.text != "_kith.value";
}

inline bool sameExpression(const Expr& a, const Expr& b) {
    if (a.kind != b.kind || a.arguments.size() != b.arguments.size() ||
        a.stringParts.size() != b.stringParts.size() ||
        static_cast<bool>(a.left) != static_cast<bool>(b.left) ||
        static_cast<bool>(a.right) != static_cast<bool>(b.right))
        return false;
    if (a.kind == Expr::Kind::Integer) return a.integer == b.integer;
    if (a.kind == Expr::Kind::Float) return a.floating == b.floating;
    if (a.text != b.text) return false;
    if (a.left && !sameExpression(*a.left, *b.left)) return false;
    if (a.right && !sameExpression(*a.right, *b.right)) return false;
    for (std::size_t i = 0; i < a.arguments.size(); ++i)
        if (!sameExpression(*a.arguments[i], *b.arguments[i])) return false;
    for (std::size_t i = 0; i < a.stringParts.size(); ++i) {
        const auto& left = a.stringParts[i];
        const auto& right = b.stringParts[i];
        if (left.text != right.text ||
            static_cast<bool>(left.expression) != static_cast<bool>(right.expression))
            return false;
        if (left.expression && !sameExpression(*left.expression, *right.expression)) return false;
    }
    return true;
}
}
