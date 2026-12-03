#include "constants.hpp"
#include "../optimizer/optimizer.hpp"
#include <unordered_map>
#include <unordered_set>

namespace kith {
namespace {
using ConstantTable = std::unordered_map<std::string, const Expr*>;
using EnumTable = std::unordered_map<std::string, const EnumDef*>;

std::string memberName(const Expr& expression) {
    if (expression.kind != Expr::Kind::Member || !expression.left ||
        expression.left->kind != Expr::Kind::Name)
        return {};
    return expression.left->text + "." + expression.text;
}

void makeZero(Expr& expression) {
    expression.kind = Expr::Kind::Integer;
    expression.type = ValueType::Integer;
    expression.integer = 0;
    expression.text.clear();
    expression.arguments.clear();
    expression.left.reset();
    expression.right.reset();
}

bool isLiteral(const Expr& expression) {
    if (expression.kind == Expr::Kind::Integer || expression.kind == Expr::Kind::Float)
        return true;
    if (expression.kind != Expr::Kind::String) return false;
    for (const auto& part : expression.stringParts)
        if (part.expression) return false;
    return true;
}

class Substituter {
public:
    Substituter(const ConstantTable& constants, const EnumTable& enums, Diagnostics& diagnostics)
        : constants_(constants), enums_(enums), diagnostics_(diagnostics) {}

    const std::unordered_set<std::string>& named() const { return named_; }

    void expression(ExprPtr& value) {
        if (!value) return;
        const std::string member = memberName(*value);
        if (value->kind == Expr::Kind::Name || !member.empty()) {
            const auto found = constants_.find(member.empty() ? value->text : member);
            if (found != constants_.end()) {
                const SourcePos use = value->pos;
                const std::string label = value->label;
                value = cloneExpr(*found->second);
                value->pos = use;
                value->label = label;
                return;
            }
            if (!member.empty() && enums_.count(value->left->text)) {
                diagnostics_.error(value->pos, "K127",
                    "Enum '" + value->left->text + "' has no member '" + value->text + "'.",
                    "Use one of the names listed in the enum.");
                makeZero(*value);
                return;
            }
            if (value->kind == Expr::Kind::Name) return;
        }
        if (value->kind == Expr::Kind::Call) enumCall(*value);
        expression(value->left);
        expression(value->right);
        for (auto& argument : value->arguments) expression(argument);
        for (auto& part : value->stringParts) expression(part.expression);
    }

    void statement(StmtPtr& value) {
        if (!value) return;
        if (value->kind == Stmt::Kind::Assign && !value->target && constants_.count(value->name))
            diagnostics_.error(value->pos, "K211",
                "Cannot reassign fixed value '" + value->name + "'.",
                "It is a program constant; pick a different name for the variable.");
        expression(value->target);
        expression(value->expression);
        statement(value->initializer);
        statement(value->step);
        for (auto& branch : value->branches) {
            expression(branch.condition);
            statements(branch.body);
        }
        statements(value->elseBody);
        statements(value->body);
    }

    void statements(std::vector<StmtPtr>& values) {
        for (auto& value : values) statement(value);
    }

private:
    void enumCall(Expr& call) {
        if (call.text.empty() || call.text[0] != '.' || call.arguments.empty() ||
            call.arguments[0]->kind != Expr::Kind::Name || !enums_.count(call.arguments[0]->text))
            return;
        const std::string owner = call.arguments[0]->text;
        if (call.text != ".name") {
            diagnostics_.error(call.pos, "K127",
                "Enum '" + owner + "' has no function '" + call.text.substr(1) + "'.",
                "An enum has its members and " + owner + ".name(value), which gives a "
                    "member's name as text.");
            makeZero(call);
            return;
        }
        call.text = owner + ".name";
        call.arguments.erase(call.arguments.begin());
        named_.insert(owner);
    }

    const ConstantTable& constants_;
    const EnumTable& enums_;
    Diagnostics& diagnostics_;
    std::unordered_set<std::string> named_;
};

class ConstantResolver {
public:
    ConstantResolver(Program& program, const EnumTable& enums, Diagnostics& diagnostics)
        : program_(program), enums_(enums), diagnostics_(diagnostics) {}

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
        Substituter(resolved_, enums_, diagnostics_).expression(constant.value);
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
        const std::string member = memberName(expression);
        if (!member.empty() && declarations_.count(member)) resolve(member);
        if (expression.left) resolveReferences(*expression.left);
        if (expression.right) resolveReferences(*expression.right);
    }

    Program& program_;
    const EnumTable& enums_;
    Diagnostics& diagnostics_;
    Optimizer folder_;
    std::unordered_map<std::string, Constant*> declarations_;
    std::unordered_set<std::string> active_;
    std::unordered_set<std::string> failed_;
    ConstantTable resolved_;
};

bool fixedValue(const Expr& expression, const std::unordered_set<std::string>& structs) {
    if (expression.kind == Expr::Kind::Name || expression.kind == Expr::Kind::Member)
        return false;
    if (expression.kind == Expr::Kind::Call && expression.text != "map.new" &&
        !structs.count(expression.text))
        return false;
    for (const auto& part : expression.stringParts)
        if (part.expression && !fixedValue(*part.expression, structs)) return false;
    for (const auto& argument : expression.arguments)
        if (!fixedValue(*argument, structs)) return false;
    if (expression.left && !fixedValue(*expression.left, structs)) return false;
    return !expression.right || fixedValue(*expression.right, structs);
}

void settleDefaults(std::vector<std::shared_ptr<Expr>>& defaults,
                    const std::vector<std::string>& names, Substituter& substituter,
                    const std::unordered_set<std::string>& structs, Diagnostics& diagnostics) {
    for (std::size_t i = 0; i < defaults.size(); ++i) {
        if (!defaults[i]) continue;
        ExprPtr value = cloneExpr(*defaults[i]);
        substituter.expression(value);
        if (!fixedValue(*value, structs)) {
            diagnostics.error(value->pos, "K131",
                "The default value of '" + (i < names.size() ? names[i] : std::string()) +
                    "' must be fixed when the program is built.",
                "Use a number, text, true/false, a constant, an enum member, [], {} or a "
                "struct built from those.");
            makeZero(*value);
        }
        defaults[i] = std::shared_ptr<Expr>(value.release());
    }
}

StmtPtr nameReturn(const std::string& text, const SourcePos& pos) {
    auto value = std::make_unique<Expr>();
    value->kind = Expr::Kind::String;
    value->type = ValueType::String;
    value->pos = pos;
    value->stringParts.push_back({text, nullptr, pos});
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Return;
    statement->pos = pos;
    statement->expression = std::move(value);
    return statement;
}

Function enumNames(const EnumDef& definition, const ConstantTable& constants) {
    Function function;
    function.name = definition.name + ".name";
    function.pos = definition.pos;
    function.parameters.push_back("value");
    function.defaults.push_back(nullptr);
    for (const auto& member : definition.members) {
        const auto found = constants.find(definition.name + "." + member);
        if (found == constants.end()) continue;
        auto test = std::make_unique<Expr>();
        test->kind = Expr::Kind::Binary;
        test->pos = definition.pos;
        test->text = "==";
        test->left = std::make_unique<Expr>();
        test->left->kind = Expr::Kind::Name;
        test->left->pos = definition.pos;
        test->left->text = "value";
        test->right = cloneExpr(*found->second);
        auto choice = std::make_unique<Stmt>();
        choice->kind = Stmt::Kind::If;
        choice->pos = definition.pos;
        Branch branch;
        branch.condition = std::move(test);
        branch.body.push_back(nameReturn(member, definition.pos));
        choice->branches.push_back(std::move(branch));
        function.body.push_back(std::move(choice));
    }
    function.body.push_back(nameReturn("", definition.pos));
    return function;
}
}

void resolveConstants(Program& program, Diagnostics& diagnostics) {
    EnumTable enums;
    std::unordered_set<std::string> taken;
    for (const auto& function : program.functions) taken.insert(function.name);
    for (const auto& definition : program.structs) taken.insert(definition.name);
    for (const auto& definition : program.enums) {
        if (enums.count(definition.name) || taken.count(definition.name))
            diagnostics.error(definition.pos, "K127",
                "The name '" + definition.name + "' is already used by another enum, struct "
                    "or function.",
                "Give every enum its own name.");
        else
            enums[definition.name] = &definition;
    }
    const ConstantTable constants = program.constants.empty()
        ? ConstantTable() : ConstantResolver(program, enums, diagnostics).resolveAll();

    Substituter substituter(constants, enums, diagnostics);
    std::unordered_set<std::string> structs;
    for (const auto& definition : program.structs) structs.insert(definition.name);
    for (auto& function : program.functions) {
        for (const auto& parameter : function.parameters) {
            if (constants.count(parameter))
                diagnostics.error(function.pos, "K255",
                    "Parameter '" + parameter + "' of '" + function.name +
                        "' has the same name as a program constant.",
                    "Rename the parameter; constants are visible in every function.");
        }
        substituter.statements(function.body);
        settleDefaults(function.defaults, function.parameters, substituter, structs, diagnostics);
    }
    for (auto& definition : program.structs)
        settleDefaults(definition.defaults, definition.fields, substituter, structs, diagnostics);
    for (const auto& definition : program.enums)
        if (substituter.named().count(definition.name) && enums.at(definition.name) == &definition)
            program.functions.push_back(enumNames(definition, constants));
}
}
