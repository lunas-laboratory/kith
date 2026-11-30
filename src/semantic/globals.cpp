#include "analyzer.hpp"
#include <algorithm>

namespace kith {
namespace {
bool isSyntheticName(const std::string& name) {
    return name.rfind("_kith_", 0) == 0;
}

void collectAssigned(const std::vector<StmtPtr>& statements, std::unordered_set<std::string>& names,
                     std::unordered_set<std::string>* fixedNames) {
    for (const auto& statement : statements) {
        const Stmt* clauses[] = {statement.get(), statement->initializer.get(), statement->step.get()};
        for (const Stmt* clause : clauses) {
            if (!clause || clause->kind != Stmt::Kind::Assign || clause->target || clause->name.empty())
                continue;
            if (isSyntheticName(clause->name)) continue;
            names.insert(clause->name);
            if (fixedNames && clause->isFixed) fixedNames->insert(clause->name);
        }
        for (const auto& branch : statement->branches) collectAssigned(branch.body, names, fixedNames);
        collectAssigned(statement->elseBody, names, fixedNames);
        collectAssigned(statement->body, names, fixedNames);
    }
}

void collectReadNames(const Expr& expression, std::unordered_set<std::string>& names) {
    if (expression.kind == Expr::Kind::Name) names.insert(expression.text);
    if (expression.left) collectReadNames(*expression.left, names);
    if (expression.right) collectReadNames(*expression.right, names);
    for (const auto& argument : expression.arguments) collectReadNames(*argument, names);
    for (const auto& part : expression.stringParts)
        if (part.expression) collectReadNames(*part.expression, names);
}

void collectReadNames(const std::vector<StmtPtr>& statements, std::unordered_set<std::string>& names) {
    for (const auto& statement : statements) {
        if (statement->target) collectReadNames(*statement->target, names);
        if (statement->expression) collectReadNames(*statement->expression, names);
        if (statement->initializer) {
            if (statement->initializer->target) collectReadNames(*statement->initializer->target, names);
            if (statement->initializer->expression)
                collectReadNames(*statement->initializer->expression, names);
        }
        if (statement->step) {
            if (statement->step->target) collectReadNames(*statement->step->target, names);
            if (statement->step->expression) collectReadNames(*statement->step->expression, names);
        }
        for (const auto& branch : statement->branches) {
            if (branch.condition) collectReadNames(*branch.condition, names);
            collectReadNames(branch.body, names);
        }
        collectReadNames(statement->elseBody, names);
        collectReadNames(statement->body, names);
    }
}
}

bool Analyzer::isGlobalSlot(const Function& function, const std::string& name) const {
    const auto found = function.slots.find(name);
    if (found == function.slots.end()) return false;
    const auto index = static_cast<std::size_t>(found->second);
    return index < function.slotGlobal.size() && function.slotGlobal[index];
}

void Analyzer::markGlobal(Function& function, const std::string& name) {
    if (function.slots.find(name) == function.slots.end()) addSlot(function, name, function.pos);
    const std::size_t size = function.slotNames.size();
    function.slotTypes.resize(size, ValueType::Unknown);
    function.slotElementTypes.resize(size, ValueType::Unknown);
    function.slotStructNames.resize(size);
    function.slotGlobal.resize(size, false);
    function.slotGlobal[static_cast<std::size_t>(function.slots.at(name))] = true;
}

void Analyzer::resolveGlobals(Program& program) {
    script_ = nullptr;
    topLevelVariables_.clear();
    topLevelFixed_.clear();
    for (auto& function : program.functions)
        if (function.topLevel) script_ = &function;
    if (script_) collectAssigned(script_->body, topLevelVariables_, &topLevelFixed_);

    Names constants;
    for (const auto& constant : program.constants) constants.insert(constant.name);

    for (auto& function : program.functions) {
        if (&function == script_) continue;
        const Names parameters(function.parameters.begin(), function.parameters.end());
        Names declared;
        for (const auto& declaration : function.globalDecls) {
            if (parameters.count(declaration.name)) {
                diagnostics_.error(declaration.pos, "K256",
                    "'" + declaration.name + "' is a parameter of '" + function.name +
                        "', so it cannot also be global.",
                    "Rename the parameter, or remove global " + declaration.name + ".");
            } else if (constants.count(declaration.name)) {
                diagnostics_.error(declaration.pos, "K257",
                    "'" + declaration.name + "' is a constant; every function can already read it, and it cannot change.",
                    "Remove global " + declaration.name + ".");
            } else if (!script_) {
                diagnostics_.error(declaration.pos, "K257",
                    "There is no top-level variable named '" + declaration.name +
                        "': this program uses func main(), so it has no top-level variables.",
                    "Pass the value to the function as a parameter, or move the statements of main to the top level.");
            } else if (!topLevelVariables_.count(declaration.name)) {
                diagnostics_.error(declaration.pos, "K257",
                    "There is no top-level variable named '" + declaration.name + "'.",
                    "Create it at the top level of the program first, then write global " +
                        declaration.name + " inside the function.");
            } else {
                declared.insert(declaration.name);
            }
        }

        Names assigned;
        collectAssigned(function.body, assigned, nullptr);
        Names read;
        collectReadNames(function.body, read);

        Names globals = declared;
        for (const auto& name : read)
            if (!parameters.count(name) && !assigned.count(name) && topLevelVariables_.count(name))
                globals.insert(name);

        for (const auto& name : globals) {
            markGlobal(function, name);
            markGlobal(*script_, name);
        }
    }
}

void Analyzer::syncGlobals(Program& program) {
    if (!script_) return;
    for (auto& function : program.functions) {
        if (&function == script_) continue;
        for (std::size_t slot = 0; slot < function.slotGlobal.size(); ++slot) {
            if (!function.slotGlobal[slot]) continue;
            const auto shared = script_->slots.find(function.slotNames[slot]);
            if (shared == script_->slots.end()) continue;
            const int local = static_cast<int>(slot);
            const int top = shared->second;
            const auto topIndex = static_cast<std::size_t>(top);

            const ValueType here = function.slotTypes[slot];
            const ValueType there = script_->slotTypes[topIndex];
            const ValueType merged = mergeTypes(here, there);
            if (merged == ValueType::Unknown && here != ValueType::Unknown &&
                there != ValueType::Unknown) {
                function.slotTypes[slot] = there;
                typesChanged_ = true;
            } else {
                setSlotType(function, local, merged);
                setSlotType(*script_, top, merged);
            }

            const ValueType element = mergeTypes(function.slotElementTypes[slot],
                                                 script_->slotElementTypes[topIndex]);
            if (element != ValueType::Unknown) {
                setSlotElementType(function, local, element);
                setSlotElementType(*script_, top, element);
            }

            const std::string& structHere = function.slotStructNames[slot];
            const std::string& structThere = script_->slotStructNames[topIndex];
            if (structHere.empty() && !structThere.empty())
                setSlotStructName(function, local, structThere);
            else if (!structHere.empty() && structThere.empty())
                setSlotStructName(*script_, top, structHere);
        }
    }
}

void Analyzer::computeGlobalNeeds(Program& program) {
    globalNeeds_.clear();
    if (!script_) return;
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& function : program.functions) {
            if (&function == script_) continue;
            Names ready;
            Names needs;
            needsInStatements(function, function.body, ready, needs);
            auto& known = globalNeeds_[function.name];
            if (needs != known) {
                known = std::move(needs);
                changed = true;
            }
        }
    }
}

void Analyzer::needsInStatements(const Function& function, const std::vector<StmtPtr>& statements,
                                 Names& ready, Names& needs) {
    for (const auto& statement : statements) needsInStatement(function, *statement, ready, needs);
}

void Analyzer::needsInStatement(const Function& function, const Stmt& statement,
                                Names& ready, Names& needs) {
    switch (statement.kind) {
        case Stmt::Kind::Assign:
            if (statement.target) needsInExpression(function, *statement.target, ready, needs);
            if (statement.expression) needsInExpression(function, *statement.expression, ready, needs);
            if (!statement.target && isGlobalSlot(function, statement.name)) ready.insert(statement.name);
            break;
        case Stmt::Kind::Expression:
        case Stmt::Kind::Return:
            if (statement.expression) needsInExpression(function, *statement.expression, ready, needs);
            break;
        case Stmt::Kind::Block:
            needsInStatements(function, statement.body, ready, needs);
            break;
        case Stmt::Kind::While:
        case Stmt::Kind::Repeat: {
            if (statement.expression) needsInExpression(function, *statement.expression, ready, needs);
            Names inside = ready;
            needsInStatements(function, statement.body, inside, needs);
            break;
        }
        case Stmt::Kind::For: {
            Names inside = ready;
            if (statement.initializer) needsInStatement(function, *statement.initializer, inside, needs);
            if (statement.expression) needsInExpression(function, *statement.expression, inside, needs);
            needsInStatements(function, statement.body, inside, needs);
            if (statement.step) needsInStatement(function, *statement.step, inside, needs);
            break;
        }
        case Stmt::Kind::If: {
            std::vector<Names> exits;
            for (const auto& branch : statement.branches) {
                if (branch.condition) needsInExpression(function, *branch.condition, ready, needs);
                Names inside = ready;
                needsInStatements(function, branch.body, inside, needs);
                exits.push_back(std::move(inside));
            }
            if (statement.elseBody.empty()) {
                exits.push_back(ready);
            } else {
                Names inside = ready;
                needsInStatements(function, statement.elseBody, inside, needs);
                exits.push_back(std::move(inside));
            }
            Names merged;
            for (const auto& name : exits.front()) {
                bool everywhere = true;
                for (const auto& exit : exits) everywhere = everywhere && exit.count(name) != 0;
                if (everywhere) merged.insert(name);
            }
            ready = std::move(merged);
            break;
        }
        case Stmt::Kind::Break:
        case Stmt::Kind::Continue:
            break;
    }
}

void Analyzer::needsInExpression(const Function& function, const Expr& expression,
                                 const Names& ready, Names& needs) {
    if (expression.left) needsInExpression(function, *expression.left, ready, needs);
    if (expression.right) needsInExpression(function, *expression.right, ready, needs);
    for (const auto& argument : expression.arguments)
        needsInExpression(function, *argument, ready, needs);
    for (const auto& part : expression.stringParts)
        if (part.expression) needsInExpression(function, *part.expression, ready, needs);

    if (expression.kind == Expr::Kind::Name) {
        if (isGlobalSlot(function, expression.text) && !ready.count(expression.text))
            needs.insert(expression.text);
        return;
    }
    if (expression.kind != Expr::Kind::Call) return;
    const auto callee = functionsByName_.find(expression.text);
    if (callee == functionsByName_.end() || callee->second == script_) return;
    const auto calleeNeeds = globalNeeds_.find(expression.text);
    if (calleeNeeds == globalNeeds_.end()) return;
    const Names copy = calleeNeeds->second;
    for (const auto& name : copy)
        if (!ready.count(name)) needs.insert(name);
}

void Analyzer::checkGlobalsReady(const Expr& call, const Names& initialized) {
    const auto found = globalNeeds_.find(call.text);
    if (found == globalNeeds_.end()) return;
    std::vector<std::string> missing;
    for (const auto& name : found->second)
        if (!initialized.count(name)) missing.push_back(name);
    std::sort(missing.begin(), missing.end());
    for (const auto& name : missing)
        diagnostics_.error(call.pos, "K259",
            "'" + call.text + "' uses the top-level variable '" + name +
                "', which has no value yet at this point.",
            "Give " + name + " a value above this call.");
}
}
