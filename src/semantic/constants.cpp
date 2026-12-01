#include "constants.hpp"
#include "../optimizer/optimizer.hpp"
#include <unordered_map>
#include <unordered_set>

namespace kith {
namespace {
using ConstantTable = std::unordered_map<std::string, const Expr*>;

bool isLiteral(const Expr& expression) {
    if (expression.kind == Expr::Kind::Integer || expression.kind == Expr::Kind::Float)
        return true;
    if (expression.kind != Expr::Kind::String) return false;
    for (const auto& part : expression.stringParts)
        if (part.expression) return false;
    return true;
}

void substitute(ExprPtr& expression, const ConstantTable& constants) {
    if (!expression) return;
    if (expression->kind == Expr::Kind::Name) {
        const auto found = constants.find(expression->text);
        if (found == constants.end()) return;
        const SourcePos use = expression->pos;
        expression = cloneExpr(*found->second);
        expression->pos = use;
        return;
    }
    substitute(expression->left, constants);
    substitute(expression->right, constants);
    for (auto& argument : expression->arguments) substitute(argument, constants);
    for (auto& part : expression->stringParts) substitute(part.expression, constants);
}

void substitute(std::vector<StmtPtr>& statements, const ConstantTable& constants,
                Diagnostics& diagnostics);

void substitute(StmtPtr& statement, const ConstantTable& constants, Diagnostics& diagnostics) {
    if (!statement) return;
    if (statement->kind == Stmt::Kind::Assign && !statement->target &&
        constants.count(statement->name)) {
        diagnostics.error(statement->pos, "K211",
            "Cannot reassign fixed value '" + statement->name + "'.",
            "It is a program constant; pick a different name for the variable.");
    }
    substitute(statement->target, constants);
    substitute(statement->expression, constants);
    substitute(statement->initializer, constants, diagnostics);
    substitute(statement->step, constants, diagnostics);
    for (auto& branch : statement->branches) {
        substitute(branch.condition, constants);
        substitute(branch.body, constants, diagnostics);
    }
    substitute(statement->elseBody, constants, diagnostics);
    substitute(statement->body, constants, diagnostics);
}

void substitute(std::vector<StmtPtr>& statements, const ConstantTable& constants,
                Diagnostics& diagnostics) {
    for (auto& statement : statements) substitute(statement, constants, diagnostics);
}
}

namespace {
class ConstantResolver {
public:
    ConstantResolver(Program& program, Diagnostics& diagnostics)
        : program_(program), diagnostics_(diagnostics) {}

    ConstantTable resolveAll() {
        std::unordered_set<std::string> taken;
        for (const auto& function : program_.functions) taken.insert(function.name);
        for (const auto& definition : program_.structs) taken.insert(definition.name);
        for (auto& constant : program_.constants) {
            if (declarations_.count(constant.name)) {
                diagnostics_.error(constant.pos, "K254",
                    "Constant '" + constant.name + "' is declared more than once.",
                    "Give every program constant a unique name.");
                continue;
            }
            if (taken.count(constant.name)) {
                diagnostics_.error(constant.pos, "K254",
                    "Constant '" + constant.name + "' collides with a function or struct of the same name.",
                    "Rename the constant, the function or the struct.");
                continue;
            }
            declarations_[constant.name] = &constant;
        }
        for (const auto& constant : program_.constants) {
            const auto declared = declarations_.find(constant.name);
            if (declared != declarations_.end() && declared->second == &constant)
                resolve(constant.name);
        }
        return resolved_;
    }

private:
    void resolve(const std::string& name) {
        if (resolved_.count(name) || failed_.count(name)) return;
        Constant& constant = *declarations_.at(name);
        if (!active_.insert(name).second) {
            diagnostics_.error(constant.pos, "K253",
                "Constant '" + name + "' refers to itself.",
                "Break the cycle so every constant is built from literals.");
            failed_.insert(name);
            return;
        }
        resolveReferences(*constant.value);
        substitute(constant.value, resolved_);
        folder_.foldExpression(constant.value);
        active_.erase(name);
        if (failed_.count(name)) return;
        if (!isLiteral(*constant.value)) {
            diagnostics_.error(constant.pos, "K253",
                "The value of constant '" + name + "' cannot be computed at compile time.",
                "Use literals, operators and other constants; integer division by zero is not a constant.");
            failed_.insert(name);
            return;
        }
        resolved_[name] = constant.value.get();
    }

    void resolveReferences(const Expr& expression) {
        if (expression.kind == Expr::Kind::Name && declarations_.count(expression.text))
            resolve(expression.text);
        if (expression.left) resolveReferences(*expression.left);
        if (expression.right) resolveReferences(*expression.right);
    }

    Program& program_;
    Diagnostics& diagnostics_;
    Optimizer folder_;
    std::unordered_map<std::string, Constant*> declarations_;
    std::unordered_set<std::string> active_;
    std::unordered_set<std::string> failed_;
    ConstantTable resolved_;
};
}

void resolveConstants(Program& program, Diagnostics& diagnostics) {
    if (program.constants.empty()) return;
    const ConstantTable constants = ConstantResolver(program, diagnostics).resolveAll();

    for (auto& function : program.functions) {
        for (const auto& parameter : function.parameters) {
            if (constants.count(parameter))
                diagnostics.error(function.pos, "K255",
                    "Parameter '" + parameter + "' of '" + function.name +
                        "' has the same name as a program constant.",
                    "Rename the parameter; constants are visible in every function.");
        }
        substitute(function.body, constants, diagnostics);
    }
}
}
