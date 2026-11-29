#include "optimizer.hpp"
#include <limits>

namespace kith {
void Optimizer::optimize(Program& program) {
    for (auto& function : program.functions) optimizeStatements(function.body);
}

void Optimizer::optimizeStatements(std::vector<StmtPtr>& statements) {
    for (auto& statement : statements) {
        if (statement->expression) optimizeExpression(statement->expression);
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

    if (expression->kind == Expr::Kind::Unary && expression->left &&
        expression->left->kind == Expr::Kind::Integer) {
        const auto value = expression->left->integer;
        if (expression->text == "-" && value != std::numeric_limits<std::int64_t>::min()) {
            expression->kind = Expr::Kind::Integer;
            expression->integer = -value;
            expression->left.reset();
            expression->text.clear();
        } else if (expression->text == "!") {
            expression->kind = Expr::Kind::Integer;
            expression->integer = value == 0 ? 1 : 0;
            expression->left.reset();
            expression->text.clear();
        }
    }

    if (expression->kind != Expr::Kind::Binary || !expression->left || !expression->right) return;

    const bool leftInt = expression->left->kind == Expr::Kind::Integer;
    const bool rightInt = expression->right->kind == Expr::Kind::Integer;
    const bool leftFloat = expression->left->kind == Expr::Kind::Float;
    const bool rightFloat = expression->right->kind == Expr::Kind::Float;

    if (leftInt && rightInt) {
        const auto a = expression->left->integer;
        const auto b = expression->right->integer;
        std::int64_t value = 0;
        bool folded = true;
        if (expression->text == "+") value = a + b;
        else if (expression->text == "-") value = a - b;
        else if (expression->text == "*") value = a * b;
        else if (expression->text == "/" && b != 0) value = a / b;
        else if (expression->text == "%" && b != 0) value = a % b;
        else if (expression->text == "==") value = a == b;
        else if (expression->text == "!=") value = a != b;
        else if (expression->text == "<") value = a < b;
        else if (expression->text == "<=") value = a <= b;
        else if (expression->text == ">") value = a > b;
        else if (expression->text == ">=") value = a >= b;
        else if (expression->text == "&&") value = (a != 0 && b != 0) ? 1 : 0;
        else if (expression->text == "||") value = (a != 0 || b != 0) ? 1 : 0;
        else folded = false;

        if (folded) {
            expression->kind = Expr::Kind::Integer;
            expression->integer = value;
            expression->left.reset();
            expression->right.reset();
            expression->text.clear();
        }
        return;
    }

    const bool zeroLeft = leftInt && expression->left->integer == 0;
    const bool zeroRight = rightInt && expression->right->integer == 0;
    const bool oneLeft = leftInt && expression->left->integer == 1;
    const bool oneRight = rightInt && expression->right->integer == 1;
    if (expression->text == "+") {
        if (zeroRight) expression = std::move(expression->left);
        else if (zeroLeft) expression = std::move(expression->right);
        return;
    }
    if (expression->text == "-") {
        if (zeroRight) expression = std::move(expression->left);
        return;
    }
    if (expression->text == "*") {
        if (oneRight) expression = std::move(expression->left);
        else if (oneLeft) expression = std::move(expression->right);
        else if (zeroLeft || zeroRight) {
            expression->kind = Expr::Kind::Integer;
            expression->integer = 0;
            expression->left.reset();
            expression->right.reset();
            expression->text.clear();
        }
        return;
    }
    if (expression->text == "/") {
        if (oneRight) expression = std::move(expression->left);
        return;
    }
    if (expression->text == "%") {
        const bool oneDivisor = rightInt &&
            (expression->right->integer == 1 || expression->right->integer == -1);
        const bool safeZero = zeroLeft && rightInt && !zeroRight;
        if (oneDivisor || safeZero) {
            expression->kind = Expr::Kind::Integer;
            expression->integer = 0;
            expression->left.reset();
            expression->right.reset();
            expression->text.clear();
        }
        return;
    }

    if ((leftInt || leftFloat) && (rightInt || rightFloat)) {
        const double a = leftFloat ? expression->left->floating
                                   : static_cast<double>(expression->left->integer);
        const double b = rightFloat ? expression->right->floating
                                    : static_cast<double>(expression->right->integer);
        const auto op = expression->text;
        if (op == "+" || op == "-" || op == "*" || (op == "/" && b != 0.0)) {
            double out = 0.0;
            if (op == "+") out = a + b;
            else if (op == "-") out = a - b;
            else if (op == "*") out = a * b;
            else out = a / b;
            expression->kind = Expr::Kind::Float;
            expression->floating = out;
            expression->left.reset();
            expression->right.reset();
            expression->text.clear();
            return;
        }
        std::int64_t cmp = 0;
        bool isCmp = true;
        if (op == "==") cmp = a == b;
        else if (op == "!=") cmp = a != b;
        else if (op == "<") cmp = a < b;
        else if (op == "<=") cmp = a <= b;
        else if (op == ">") cmp = a > b;
        else if (op == ">=") cmp = a >= b;
        else isCmp = false;
        if (isCmp) {
            expression->kind = Expr::Kind::Integer;
            expression->integer = cmp;
            expression->left.reset();
            expression->right.reset();
            expression->text.clear();
        }
    }
}
}
