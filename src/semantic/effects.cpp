#include "effects.hpp"
#include "free.hpp"
#include "library.hpp"
#include "../core/builtins.hpp"
#include "../frontend/ast_walk.hpp"
#include "type_rules.hpp"

namespace kith {
namespace {
bool isArrayAccess(const Expr& call, const char* name) {
    return call.text == name && !call.arguments.empty() &&
        call.arguments.front()->type == ValueType::Array;
}

bool isArrayGrowth(const Expr& call) {
    return call.text == "array.push" || call.text == "array.concat" ||
        call.text == "array.insert";
}

bool changesFirstArgument(const Expr& call) {
    return !call.arguments.empty() &&
        (returnsFirstList(call) || call.text == "array.pop" || call.text == "map.remove" ||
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

Roots oneRoot(std::size_t root) {
    Roots result;
    result.set(root);
    return result;
}

std::size_t ownRoot(std::size_t parameter) {
    return parameter < kMostParameters ? parameter : kSharedRoot;
}

std::size_t insideRoot(std::size_t parameter) {
    return parameter < kMostParameters ? kMostParameters + parameter : kSharedRoot;
}

Reach sharedReach() {
    return {oneRoot(kSharedRoot), oneRoot(kSharedRoot)};
}

Reach partOf(const RootScope& scope, const Reach& container) {
    const Roots inside = container.inside | scope.stored;
    return {inside, inside};
}

const Expr* implicitResult(const Function& function) {
    if (function.name == "main" || function.body.empty()) return nullptr;
    const Stmt& last = *function.body.back();
    return last.kind == Stmt::Kind::Expression ? last.expression.get() : nullptr;
}
}

Reach parameterReach(std::size_t index) {
    return {oneRoot(ownRoot(index)), oneRoot(insideRoot(index))};
}

bool isGlobalVariable(const Function& function, const std::string& name) {
    const auto found = function.slots.find(name);
    if (found == function.slots.end()) return false;
    const auto index = static_cast<std::size_t>(found->second);
    return index < function.slotGlobal.size() && function.slotGlobal[index];
}

bool Roots::meets(const Roots& other) const {
    for (const std::size_t root : roots_)
        if (other.test(root)) return true;
    return false;
}

void Roots::remove(const Roots& other) {
    for (const std::size_t root : other.roots_) roots_.erase(root);
}

Roots& Roots::operator|=(const Roots& other) {
    roots_.insert(other.roots_.begin(), other.roots_.end());
    return *this;
}

EffectTable::EffectTable(const Program& program, Tracked tracked)
    : tracked_(tracked), processModule_(program.modules.count("process") != 0),
      drawModule_(program.modules.count("draw") != 0) {
    for (const auto& function : program.functions) {
        functions_[function.name] = &function;
        effects_[function.name] = {};
    }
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
        "sleep", "net.connect", "net.open", "net.send", "net.recv", "net.reply", "net.accept",
        "net.resolve"
    };
    return waiting.count(call.text) != 0;
}

bool EffectTable::tracks(const Type& type) const {
    return isContainer(type) ||
        (type == ValueType::String && tracked_ == Tracked::EverythingInMemory);
}

bool EffectTable::onlyReads(const Expr& call) const {
    static const NameSet reading = {"array", "array.slice", "array.pop", "array.push",
                                    "array.concat", "array.insert", "array.sort",
                                    "array.reverse", "array.find", "array.has",
                                    "compiler.black_box", "memory.read_string", "_kith.view",
                                    "sleep", "_kith.keep", "_kith.together",
                                    "_kith.free", "_kith.address"};
    if (reading.count(call.text) || isArrayAccess(call, "read") || isArrayAccess(call, "write") ||
        call.type == ValueType::Struct)
        return true;
    for (const char* group : {"output.", "string.", "file.", "net.", "os.", "env.", "sys.",
                              "time.", "math.", "map.", "rand."})
        if (call.text.rfind(group, 0) == 0) return true;
    return false;
}

const Effects* EffectTable::calledEffects(const Expr& call,
                                          std::vector<const Expr*>& arguments) const {
    const bool together = call.text == "_kith.together";
    for (std::size_t i = together ? 1 : 0; i < call.arguments.size(); ++i)
        arguments.push_back(call.arguments[i].get());
    return effects(together ? call.arguments.front()->text : call.text);
}

Reach EffectTable::reachOf(const RootScope& scope, const Expr& expression) const {
    if (!tracks(expression.type)) return {};
    switch (expression.kind) {
        case Expr::Kind::Name: {
            const auto found = scope.names.find(expression.text);
            return found == scope.names.end() ? sharedReach() : found->second;
        }
        case Expr::Kind::Member:
        case Expr::Kind::Index:
            return partOf(scope, reachOf(scope, *expression.left));
        case Expr::Kind::ArrayLiteral:
        case Expr::Kind::Call:
            return reachOfCall(scope, expression);
        default:
            return {};
    }
}

Reach EffectTable::reachOfCall(const RootScope& scope, const Expr& call) const {
    if (call.text == "_kith.keep") return reachOf(scope, *call.arguments.front());
    std::vector<const Expr*> passed;
    const Effects* task = call.text == "_kith.together" ? calledEffects(call, passed) : nullptr;
    if (task) return {{}, throughArguments(scope, passed, task->stores)};
    if (const Effects* callee = effects(call.text)) {
        std::vector<const Expr*> arguments;
        calledEffects(call, arguments);
        return {throughArguments(scope, arguments, callee->returns.self),
                throughArguments(scope, arguments, callee->returns.inside)};
    }

    Reach result;
    const auto argument = [&](std::size_t index) {
        return index < call.arguments.size() ? reachOf(scope, *call.arguments[index]) : Reach();
    };
    if (returnsFirstList(call) || call.text == "compiler.black_box") return argument(0);
    if (call.text == "array.pop" || isArrayAccess(call, "read"))
        return partOf(scope, argument(0));
    if (isArrayAccess(call, "write")) return argument(2);
    if (call.text == "map.get") {
        result = partOf(scope, argument(0));
        result.self |= argument(2).self;
        result.inside |= argument(2).inside;
        return result;
    }
    if (call.text == "array.slice" || call.text == "map.values" || call.text == "map.keys") {
        result.inside = argument(0).inside;
        return result;
    }
    const bool builds = call.kind == Expr::Kind::ArrayLiteral || call.text == "map.new" ||
        call.text.find('.') == std::string::npos;
    if (!builds || call.type == ValueType::String) return result;
    for (std::size_t i = 0; i < call.arguments.size(); ++i) result.inside |= argument(i).all();
    return result;
}

Roots EffectTable::throughArguments(const RootScope& scope,
                                    const std::vector<const Expr*>& arguments,
                                    const Roots& roots) const {
    Roots result;
    if (roots.none()) return result;
    if (roots.test(kSharedRoot)) result.set(kSharedRoot);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const Reach argument = reachOf(scope, *arguments[i]);
        if (roots.test(ownRoot(i))) result |= argument.self;
        if (roots.test(insideRoot(i))) result |= partOf(scope, argument).self;
    }
    return result;
}

Roots EffectTable::storedByCall(const RootScope& scope, const Expr& call) const {
    std::vector<const Expr*> arguments;
    if (const Effects* callee = calledEffects(call, arguments))
        return throughArguments(scope, arguments, callee->stores);
    Roots result;
    if (call.text == "array.push" && arguments.size() == 2)
        return reachOf(scope, *arguments[1]).all();
    if (call.text == "array.insert" && arguments.size() == 3)
        return reachOf(scope, *arguments[2]).all();
    if (call.text == "array.concat" && arguments.size() == 2)
        return reachOf(scope, *arguments[1]).inside;
    if (isArrayAccess(call, "write") && arguments.size() == 3)
        return reachOf(scope, *arguments[2]).all();
    if (tracked_ == Tracked::EverythingInMemory && !onlyReads(call))
        for (const Expr* argument : arguments) result |= reachOf(scope, *argument).all();
    return result;
}

Roots EffectTable::storedBy(const RootScope& scope, const Stmt& statement) const {
    Roots result;
    const bool global = tracked_ == Tracked::EverythingInMemory && isPlainAssign(statement) &&
        !scope.names.count(statement.name);
    if (statement.expression && (statement.target || global))
        result |= reachOf(scope, *statement.expression).all();
    visitOwnExpressions(statement, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Call) result |= storedByCall(scope, expression);
    });
    return result;
}

Roots EffectTable::receivedBy(const RootScope& scope, const Stmt& statement) const {
    Roots result;
    if (statement.target && statement.target->left && tracks(statement.expression->type))
        result |= reachOf(scope, *statement.target->left).self;
    visitOwnExpressions(statement, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Call) return;
        std::vector<const Expr*> arguments;
        if (const Effects* callee = calledEffects(expression, arguments)) {
            result |= throughArguments(scope, arguments, callee->receives);
        } else if (isArrayGrowth(expression) || isArrayAccess(expression, "write")) {
            result |= reachOf(scope, *arguments.front()).self;
        }
    });
    return result;
}

bool EffectTable::assign(RootScope& scope, const std::string& name, const Expr& value) const {
    const auto found = scope.names.find(name);
    if (found == scope.names.end()) return false;
    const Reach reach = reachOf(scope, value);
    const Reach merged{found->second.self | reach.self, found->second.inside | reach.inside};
    if (merged == found->second) return false;
    found->second = merged;
    return true;
}

void EffectTable::settleRoots(RootScope& scope, const std::vector<StmtPtr>& statements) const {
    bool changed = true;
    while (changed) {
        changed = false;
        visitStatements(statements, [&](const Stmt& statement) {
            const Roots stored = scope.stored | storedBy(scope, statement);
            changed = changed || !(stored == scope.stored);
            scope.stored = stored;
            visitOwnExpressions(statement, [&](const Expr& expression) {
                if (expression.kind == Expr::Kind::Call && expression.text == "_kith.keep" &&
                    assign(scope, expression.arguments[0]->text, *expression.arguments[1]))
                    changed = true;
            });
            if (isPlainAssign(statement) && statement.expression &&
                assign(scope, statement.name, *statement.expression))
                changed = true;
        });
    }
}

void EffectTable::addCallChanges(const RootScope& scope, const Expr& call,
                                 std::vector<ContentChange>& changes) const {
    if (isFree(call) && !call.arguments.empty()) {
        const Expr& place = *call.arguments.front();
        const bool part = place.kind == Expr::Kind::Index || place.kind == Expr::Kind::Member;
        const Expr& container = part ? *place.left : place;
        changes.push_back({call.pos, &container, nullptr, {}, reachOf(scope, container).self,
                           part ? &place : nullptr});
        return;
    }
    if (changesFirstArgument(call)) {
        const Expr& container = *call.arguments.front();
        changes.push_back({call.pos, &container, nullptr, {}, reachOf(scope, container).self});
        return;
    }
    std::vector<const Expr*> arguments;
    const Effects* callee = calledEffects(call, arguments);
    if (!callee) return;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const Reach argument = reachOf(scope, *arguments[i]);
        Roots roots;
        if (callee->changes.test(ownRoot(i))) roots |= argument.self;
        if (callee->changes.test(insideRoot(i))) roots |= partOf(scope, argument).self;
        if (roots.any()) changes.push_back({call.pos, arguments[i], nullptr, call.text, roots});
    }
    if (callee->changes.test(kSharedRoot))
        changes.push_back({call.pos, nullptr, nullptr, call.text, oneRoot(kSharedRoot)});
}

std::vector<ContentChange> EffectTable::contentChanges(
    const RootScope& scope, const std::vector<StmtPtr>& statements) const {
    std::vector<ContentChange> changes;
    visitStatements(statements, [&](const Stmt& statement) {
        if (statement.target && statement.target->left) {
            const Expr& container = *statement.target->left;
            changes.push_back({statement.pos, &container, &statement, {},
                               reachOf(scope, container).self});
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
        if (!isGlobalVariable(function, name)) scope.names[name] = {};
    for (std::size_t i = 0; i < function.parameters.size(); ++i)
        scope.names[function.parameters[i]] = parameterReach(i);
    settleRoots(scope, function.body);
    result.stores = scope.stored;

    const auto returned = [&](const Expr& value) {
        const Reach reach = reachOf(scope, value);
        result.returns.self |= reach.self;
        if (tracks(value.type)) result.returns.inside |= reach.inside | scope.stored;
    };
    for (const auto& change : contentChanges(scope, function.body)) result.changes |= change.roots;

    visitStatements(function.body, [&](const Stmt& statement) {
        result.receives |= receivedBy(scope, statement);
        if (isPlainAssign(statement) && isGlobalVariable(function, statement.name))
            result.writesGlobals.insert(statement.name);
        if (statement.kind == Stmt::Kind::Return && statement.expression)
            returned(*statement.expression);
    });
    if (const Expr* value = implicitResult(function)) returned(*value);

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
