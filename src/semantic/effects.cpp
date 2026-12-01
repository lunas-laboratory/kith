#include "effects.hpp"
#include "../core/builtins.hpp"
#include "../frontend/ast_walk.hpp"

namespace kith {
namespace {
bool isReference(const Expr& expression) {
    return expression.type == ValueType::Array || expression.type == ValueType::Struct ||
        expression.type == ValueType::Map;
}

bool isArrayAccess(const Expr& call, const char* name) {
    return call.text == name && !call.arguments.empty() &&
        call.arguments.front()->type == ValueType::Array;
}

bool isArrayGrowth(const Expr& call) {
    return call.text == "array.push" || call.text == "array.concat";
}

bool changesFirstArgument(const Expr& call) {
    return !call.arguments.empty() &&
        (isArrayGrowth(call) || call.text == "array.pop" || call.text == "map.remove" ||
         isArrayAccess(call, "write"));
}

bool isRemoteMemoryAccess(BuiltinOp op) {
    switch (op) {
        case BuiltinOp::ProcessRead8:
        case BuiltinOp::ProcessRead16:
        case BuiltinOp::ProcessRead32:
        case BuiltinOp::ProcessRead64:
        case BuiltinOp::ProcessReadAuto:
        case BuiltinOp::ProcessReadFloat:
        case BuiltinOp::ProcessReadDouble:
        case BuiltinOp::ProcessReadBytes:
        case BuiltinOp::ProcessWrite8:
        case BuiltinOp::ProcessWrite16:
        case BuiltinOp::ProcessWrite32:
        case BuiltinOp::ProcessWrite64:
        case BuiltinOp::ProcessWriteAuto:
        case BuiltinOp::ProcessWriteFloat:
        case BuiltinOp::ProcessWriteDouble:
        case BuiltinOp::ProcessWriteBytes:
        case BuiltinOp::ProcessFind:
            return true;
        default:
            return false;
    }
}

Roots parameterRoot(std::size_t index) {
    return index < 63 ? Roots{1} << index : kSharedRoot;
}

Roots throughArguments(Roots callee, const std::vector<Roots>& arguments) {
    Roots result = callee & kSharedRoot;
    for (std::size_t i = 0; i < arguments.size(); ++i)
        if (callee & parameterRoot(i)) result |= arguments[i];
    return result;
}

const Expr* implicitResult(const Function& function) {
    if (function.name == "main" || function.body.empty()) return nullptr;
    const Stmt& last = *function.body.back();
    return last.kind == Stmt::Kind::Expression ? last.expression.get() : nullptr;
}
}

bool isGlobalVariable(const Function& function, const std::string& name) {
    const auto found = function.slots.find(name);
    if (found == function.slots.end()) return false;
    const auto index = static_cast<std::size_t>(found->second);
    return index < function.slotGlobal.size() && function.slotGlobal[index];
}

EffectTable::EffectTable(const Program& program)
    : processModule_(program.modules.count("process") != 0),
      drawModule_(program.modules.count("draw") != 0) {
    for (const auto& function : program.functions) functions_[function.name] = &function;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& function : program.functions) {
            Effects next = scan(function);
            Effects& known = effects_[function.name];
            if (next == known) continue;
            known = std::move(next);
            changed = true;
        }
    }
}

const Function* EffectTable::function(const std::string& name) const {
    const auto found = functions_.find(name);
    return found == functions_.end() ? nullptr : found->second;
}

const Effects* EffectTable::effects(const std::string& name) const {
    const auto found = effects_.find(name);
    return found == effects_.end() ? nullptr : &found->second;
}

std::string EffectTable::blockedBuiltin(const Expr& call) const {
    static const NameSet blocked = {
        "input.line", "time.start", "time.stop", "sys.exit", "env.set", "net.listen"
    };
    if (blocked.count(call.text)) return call.text;
    if (isArrayAccess(call, "read") || isArrayAccess(call, "write")) return {};
    const bool declared = functions_.count(call.text) != 0;
    const BuiltinOp process = lookupProcessBuiltin(call.text, processModule_, declared).op;
    if (process != BuiltinOp::None)
        return isRemoteMemoryAccess(process) ? std::string() : call.text;
    const BuiltinOp draw = lookupDrawBuiltin(call.text, drawModule_, declared).op;
    return draw == BuiltinOp::None || draw == BuiltinOp::ColorRgb ? std::string() : call.text;
}

bool EffectTable::waitingBuiltin(const Expr& call) const {
    static const NameSet waiting = {
        "sleep", "net.connect", "net.send", "net.recv", "net.reply", "net.accept", "net.resolve"
    };
    return waiting.count(call.text) != 0;
}

Roots EffectTable::rootsOf(const RootScope& scope, const Expr& expression) const {
    if (!isReference(expression)) return 0;
    switch (expression.kind) {
        case Expr::Kind::Name: {
            const auto found = scope.names.find(expression.text);
            return found == scope.names.end() ? kSharedRoot : found->second;
        }
        case Expr::Kind::Member:
        case Expr::Kind::Index:
            return kSharedRoot;
        case Expr::Kind::Call: {
            if (expression.arguments.empty()) {
                const Effects* callee = effects(expression.text);
                return callee ? callee->returns & kSharedRoot : 0;
            }
            if (isArrayGrowth(expression) || expression.text == "compiler.black_box")
                return rootsOf(scope, *expression.arguments.front());
            if (expression.text == "array.pop" || isArrayAccess(expression, "read"))
                return kSharedRoot;
            const Effects* callee = effects(expression.text);
            if (!callee) return 0;
            std::vector<Roots> arguments;
            for (const auto& argument : expression.arguments)
                arguments.push_back(rootsOf(scope, *argument));
            return throughArguments(callee->returns, arguments);
        }
        default:
            return 0;
    }
}

void EffectTable::settleRoots(RootScope& scope, const std::vector<StmtPtr>& statements) const {
    bool changed = true;
    while (changed) {
        changed = false;
        visitStatements(statements, [&](const Stmt& statement) {
            if (!isPlainAssign(statement) || !statement.expression) return;
            const auto found = scope.names.find(statement.name);
            if (found == scope.names.end()) return;
            const Roots merged = found->second | rootsOf(scope, *statement.expression);
            if (merged == found->second) return;
            found->second = merged;
            changed = true;
        });
    }
}

void EffectTable::addCallChanges(const RootScope& scope, const Expr& call,
                                 std::vector<ContentChange>& changes) const {
    if (changesFirstArgument(call)) {
        const Expr& container = *call.arguments.front();
        changes.push_back({call.pos, &container, nullptr, {}, rootsOf(scope, container)});
        return;
    }
    const Effects* callee = effects(call.text);
    if (!callee || callee->changes == 0) return;
    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
        if (!(callee->changes & parameterRoot(i))) continue;
        const Expr& container = *call.arguments[i];
        changes.push_back({call.pos, &container, nullptr, call.text, rootsOf(scope, container)});
    }
    if (callee->changes & kSharedRoot)
        changes.push_back({call.pos, nullptr, nullptr, call.text, kSharedRoot});
}

std::vector<ContentChange> EffectTable::contentChanges(
    const RootScope& scope, const std::vector<StmtPtr>& statements) const {
    std::vector<ContentChange> changes;
    visitStatements(statements, [&](const Stmt& statement) {
        if (statement.target && statement.target->left) {
            const Expr& container = *statement.target->left;
            changes.push_back({statement.pos, &container, &statement, {},
                               rootsOf(scope, container)});
        }
        visitOwnExpressions(statement, [&](const Expr& expression) {
            if (expression.kind == Expr::Kind::Call) addCallChanges(scope, expression, changes);
        });
    });
    return changes;
}

Effects EffectTable::scan(const Function& function) const {
    Effects result;
    RootScope scope;
    scope.function = &function;
    for (const auto& name : function.slotNames)
        if (!isGlobalVariable(function, name)) scope.names[name] = 0;
    for (std::size_t i = 0; i < function.parameters.size(); ++i)
        scope.names[function.parameters[i]] = parameterRoot(i);
    settleRoots(scope, function.body);

    for (const auto& change : contentChanges(scope, function.body)) result.changes |= change.roots;

    visitStatements(function.body, [&](const Stmt& statement) {
        if (isPlainAssign(statement) && isGlobalVariable(function, statement.name))
            result.writesGlobals.insert(statement.name);
        if (statement.kind == Stmt::Kind::Return && statement.expression)
            result.returns |= rootsOf(scope, *statement.expression);
    });
    if (const Expr* value = implicitResult(function)) result.returns |= rootsOf(scope, *value);

    visitAllExpressions(function.body, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Name &&
            isGlobalVariable(function, expression.text))
            result.readsGlobals.insert(expression.text);
        if (expression.kind != Expr::Kind::Call) return;
        if (const Effects* callee = effects(expression.text)) {
            result.readsGlobals.insert(callee->readsGlobals.begin(), callee->readsGlobals.end());
            result.writesGlobals.insert(callee->writesGlobals.begin(), callee->writesGlobals.end());
            if (result.blocked.empty()) result.blocked = callee->blocked;
            result.waits = result.waits || callee->waits;
            return;
        }
        if (result.blocked.empty()) result.blocked = blockedBuiltin(expression);
        result.waits = result.waits || waitingBuiltin(expression);
    });
    return result;
}
}
