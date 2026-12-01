#pragma once

#include "../frontend/ast.hpp"
#include <string>
#include <utility>
#include <vector>

namespace kith::build {
inline ExprPtr typed(Expr::Kind kind, const Type& type, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->kind = kind;
    expression->pos = pos;
    expression->type = type;
    return expression;
}

inline ExprPtr variable(const std::string& name, const Type& type, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Name, type, pos);
    expression->text = name;
    return expression;
}

inline ExprPtr counter(const std::string& name, const SourcePos& pos) {
    return variable(name, ValueType::Integer, pos);
}

inline ExprPtr integer(std::int64_t value, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Integer, ValueType::Integer, pos);
    expression->integer = value;
    return expression;
}

inline ExprPtr decimal(double value, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Float, ValueType::Float, pos);
    expression->floating = value;
    return expression;
}

inline ExprPtr binary(const std::string& op, ExprPtr left, ExprPtr right, ValueType type) {
    auto expression = typed(Expr::Kind::Binary, type, left->pos);
    expression->text = op;
    expression->left = std::move(left);
    expression->right = std::move(right);
    return expression;
}

inline ExprPtr call(const std::string& name, const Type& type, const SourcePos& pos,
             std::vector<ExprPtr> arguments) {
    auto expression = typed(Expr::Kind::Call, type, pos);
    expression->text = name;
    expression->arguments = std::move(arguments);
    return expression;
}

template <typename... Arguments>
ExprPtr callWith(const std::string& name, const Type& type, const SourcePos& pos,
                 Arguments... arguments) {
    std::vector<ExprPtr> list;
    (list.push_back(std::move(arguments)), ...);
    return call(name, type, pos, std::move(list));
}

inline StmtPtr assign(const std::string& name, ExprPtr value) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Assign;
    statement->pos = value->pos;
    statement->name = name;
    statement->expression = std::move(value);
    return statement;
}

inline StmtPtr store(ExprPtr target, ExprPtr value) {
    auto statement = assign({}, std::move(value));
    statement->target = std::move(target);
    return statement;
}

inline StmtPtr evaluate(ExprPtr expression) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = expression->pos;
    statement->expression = std::move(expression);
    return statement;
}

inline StmtPtr when(ExprPtr condition, std::vector<StmtPtr> body) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::If;
    statement->pos = condition->pos;
    Branch branch;
    branch.condition = std::move(condition);
    branch.body = std::move(body);
    statement->branches.push_back(std::move(branch));
    return statement;
}

inline StmtPtr countedLoop(const std::string& name, ExprPtr first, ExprPtr limit,
                    std::vector<StmtPtr> body) {
    const SourcePos pos = first->pos;
    auto loop = std::make_unique<Stmt>();
    loop->kind = Stmt::Kind::For;
    loop->pos = pos;
    loop->initializer = assign(name, std::move(first));
    loop->expression = binary("<", counter(name, pos), std::move(limit), ValueType::Integer);
    loop->step = assign(name,
        binary("+", counter(name, pos), integer(1, pos), ValueType::Integer));
    loop->body = std::move(body);
    return loop;
}

inline void addVariable(Function& function, const std::string& name, const Type& type,
                 bool global = false) {
    if (function.slots.count(name)) return;
    function.slots.emplace(name, static_cast<int>(function.slotNames.size()));
    function.slotNames.push_back(name);
    function.slotTypes.push_back(type);
    function.slotGlobal.push_back(global);
}
}
