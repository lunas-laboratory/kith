#include "optimizer.hpp"
#include <cstdint>
#include <limits>

namespace kith {
namespace {
std::int64_t wrap(std::uint64_t bits) { return static_cast<std::int64_t>(bits); }
std::uint64_t bitsOf(std::int64_t value) { return static_cast<std::uint64_t>(value); }

unsigned shiftCount(std::int64_t count) { return static_cast<unsigned>(count & 63); }

bool hasSideEffects(const Expr& expression) {
    if (expression.kind == Expr::Kind::Call) return true;
    if (expression.left && hasSideEffects(*expression.left)) return true;
    if (expression.right && hasSideEffects(*expression.right)) return true;
    for (const auto& argument : expression.arguments)
        if (hasSideEffects(*argument)) return true;
    for (const auto& part : expression.stringParts)
        if (part.expression && hasSideEffects(*part.expression)) return true;
    return false;
}

void becomeInteger(Expr& expression, std::int64_t value) {
    expression.kind = Expr::Kind::Integer;
    expression.type = ValueType::Integer;
    expression.integer = value;
    expression.left.reset();
    expression.right.reset();
    expression.text.clear();
}

void becomeFloat(Expr& expression, double value) {
    expression.kind = Expr::Kind::Float;
    expression.type = ValueType::Float;
    expression.floating = value;
    expression.left.reset();
    expression.right.reset();
    expression.text.clear();
}

bool foldIntegers(const std::string& op, std::int64_t a, std::int64_t b, std::int64_t& out) {
    const bool trapping = b == 0 || (a == std::numeric_limits<std::int64_t>::min() && b == -1);
    if (op == "+") out = wrap(bitsOf(a) + bitsOf(b));
    else if (op == "-") out = wrap(bitsOf(a) - bitsOf(b));
    else if (op == "*") out = wrap(bitsOf(a) * bitsOf(b));
    else if (op == "/") { if (trapping) return false; out = a / b; }
    else if (op == "%") { if (trapping) return false; out = a % b; }
    else if (op == "&") out = a & b;
    else if (op == "|") out = a | b;
    else if (op == "^") out = a ^ b;
    else if (op == "<<") out = wrap(bitsOf(a) << shiftCount(b));
    else if (op == ">>") out = a >> shiftCount(b);
    else if (op == ">>>") out = wrap(bitsOf(a) >> shiftCount(b));
    else if (op == "==") out = a == b;
    else if (op == "!=") out = a != b;
    else if (op == "<") out = a < b;
    else if (op == "<=") out = a <= b;
    else if (op == ">") out = a > b;
    else if (op == ">=") out = a >= b;
    else if (op == "&&") out = (a != 0 && b != 0) ? 1 : 0;
    else if (op == "||") out = (a != 0 || b != 0) ? 1 : 0;
    else return false;
    return true;
}
}

void Optimizer::optimize(Program& program) {
    for (auto& function : program.functions) optimizeStatements(function.body);
}

void Optimizer::foldExpression(ExprPtr& expression) {
    optimizeExpression(expression);
}

void Optimizer::optimizeStatements(std::vector<StmtPtr>& statements) {
    for (auto& statement : statements) {
        if (statement->expression) optimizeExpression(statement->expression);
        if (statement->initializer) {
            std::vector<StmtPtr> clause;
            clause.push_back(std::move(statement->initializer));
            optimizeStatements(clause);
            statement->initializer = std::move(clause.front());
        }
        if (statement->step) {
            std::vector<StmtPtr> clause;
            clause.push_back(std::move(statement->step));
            optimizeStatements(clause);
            statement->step = std::move(clause.front());
        }
        for (auto& branch : statement->branches) {
            if (branch.condition) optimizeExpression(branch.condition);
            optimizeStatements(branch.body);
        }
        optimizeStatements(statement->elseBody);
        optimizeStatements(statement->body);
    }
}

void Optimizer::optimizeExpression(ExprPtr& expression) {
    if (!expression) return;
    if (expression->left) optimizeExpression(expression->left);
    if (expression->right) optimizeExpression(expression->right);
    for (auto& argument : expression->arguments) optimizeExpression(argument);
    for (auto& part : expression->stringParts)
        if (part.expression) optimizeExpression(part.expression);

    if (expression->kind == Expr::Kind::Unary && expression->left) {
        const Expr& operand = *expression->left;
        if (operand.kind == Expr::Kind::Integer) {
            const auto value = operand.integer;
            if (expression->text == "-") becomeInteger(*expression, wrap(0 - bitsOf(value)));
            else if (expression->text == "!") becomeInteger(*expression, value == 0 ? 1 : 0);
            else if (expression->text == "~") becomeInteger(*expression, ~value);
        } else if (operand.kind == Expr::Kind::Float) {
            const auto value = operand.floating;
            if (expression->text == "-") becomeFloat(*expression, -value);
            else if (expression->text == "!") becomeInteger(*expression, value == 0.0 ? 1 : 0);
        }
        return;
    }

    if (expression->kind != Expr::Kind::Binary || !expression->left || !expression->right) return;

    const bool leftInt = expression->left->kind == Expr::Kind::Integer;
    const bool rightInt = expression->right->kind == Expr::Kind::Integer;
    const bool leftFloat = expression->left->kind == Expr::Kind::Float;
    const bool rightFloat = expression->right->kind == Expr::Kind::Float;
    const std::string& op = expression->text;

    if (leftInt && rightInt) {
        std::int64_t value = 0;
        if (foldIntegers(op, expression->left->integer, expression->right->integer, value))
            becomeInteger(*expression, value);
        return;
    }

    if (expression->type == ValueType::Integer) {
        const auto isInt = [](const ExprPtr& side, std::int64_t value) {
            return side->kind == Expr::Kind::Integer && side->integer == value;
        };
        const bool leftPure = !hasSideEffects(*expression->left);
        if (op == "+" || op == "|" || op == "^") {
            if (isInt(expression->right, 0)) { expression = std::move(expression->left); return; }
            if (isInt(expression->left, 0)) { expression = std::move(expression->right); return; }
        } else if (op == "-" || op == "<<" || op == ">>" || op == ">>>") {
            if (isInt(expression->right, 0)) { expression = std::move(expression->left); return; }
        } else if (op == "*") {
            if (isInt(expression->right, 1)) { expression = std::move(expression->left); return; }
            if (isInt(expression->left, 1)) { expression = std::move(expression->right); return; }
            if ((isInt(expression->right, 0) && leftPure) ||
                (isInt(expression->left, 0) && !hasSideEffects(*expression->right))) {
                becomeInteger(*expression, 0);
                return;
            }
        } else if (op == "/") {
            if (isInt(expression->right, 1)) { expression = std::move(expression->left); return; }
        } else if (op == "%") {
            if ((isInt(expression->right, 1) || isInt(expression->right, -1)) && leftPure) {
                becomeInteger(*expression, 0);
                return;
            }
        } else if (op == "&") {
            if ((isInt(expression->right, 0) && leftPure) ||
                (isInt(expression->left, 0) && !hasSideEffects(*expression->right))) {
                becomeInteger(*expression, 0);
                return;
            }
            if (isInt(expression->right, -1)) { expression = std::move(expression->left); return; }
            if (isInt(expression->left, -1)) { expression = std::move(expression->right); return; }
        }
    }

    if ((leftInt || leftFloat) && (rightInt || rightFloat)) {
        const double a = leftFloat ? expression->left->floating
                                   : static_cast<double>(expression->left->integer);
        const double b = rightFloat ? expression->right->floating
                                    : static_cast<double>(expression->right->integer);
        if (op == "+") { becomeFloat(*expression, a + b); return; }
        if (op == "-") { becomeFloat(*expression, a - b); return; }
        if (op == "*") { becomeFloat(*expression, a * b); return; }
        if (op == "/" && b != 0.0) { becomeFloat(*expression, a / b); return; }
        if (op == "==") becomeInteger(*expression, a == b);
        else if (op == "!=") becomeInteger(*expression, a != b);
        else if (op == "<") becomeInteger(*expression, a < b);
        else if (op == "<=") becomeInteger(*expression, a <= b);
        else if (op == ">") becomeInteger(*expression, a > b);
        else if (op == ">=") becomeInteger(*expression, a >= b);
    }
}
}
