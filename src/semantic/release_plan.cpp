#include "release_plan.hpp"
#include "../frontend/ast_walk.hpp"
#include "library.hpp"
#include "type_rules.hpp"

namespace kith {
namespace {
bool isProducer(const std::string& name) {
    static const NameSet producers = {
        "string.concat", "string.slice", "string.join", "string.trim", "string.upper",
        "string.lower", "string.repeat", "string.replace", "string.from_int",
        "string.from_float", "string.encode64", "string.decode64", "string.encode_hex",
        "string.decode_hex", "string.split", "string.chars", "string.lines", "file.read",
        "file.lines", "file.list", "input.line", "env.get", "memory.read_string", "net.recv",
        "net.resolve", "os.output", "sys.hostname", "time.date", "time.clock"
    };
    return producers.count(name) != 0 || isFreshText(name);
}

bool isGrowth(const Expr& expression) {
    return expression.kind == Expr::Kind::Call && expression.arguments.size() == 2 &&
        (expression.text == "array.push" || expression.text == "array.concat");
}

bool isKeep(const Expr& expression) {
    return expression.kind == Expr::Kind::Call && expression.text == "_kith.keep";
}

const Expr& grownValue(const Expr& expression) {
    const Expr* base = &expression;
    while (returnsFirstList(*base) || base->text == "compiler.black_box") {
        if (base->arguments.empty()) break;
        base = base->arguments.front().get();
    }
    return *base;
}

bool isFixedText(const Expr& expression) {
    if (expression.kind != Expr::Kind::String) return false;
    for (const auto& part : expression.stringParts)
        if (part.expression) return false;
    return true;
}

bool isStruct(const Program& program, const std::string& name) {
    for (const auto& definition : program.structs)
        if (definition.name == name) return true;
    return false;
}

int mentions(const Stmt& statement, const std::string& name) {
    int count = 0;
    visitOwnExpressions(statement, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Name && expression.text == name) ++count;
    });
    return count;
}
}

bool livesInMemory(const Type& type) {
    return type == ValueType::String || isContainer(type);
}

bool makesNewValue(const Program& program, const Expr& expression) {
    if (!livesInMemory(expression.type)) return false;
    if (expression.kind == Expr::Kind::ArrayLiteral) return true;
    if (expression.kind == Expr::Kind::String) return !isFixedText(expression);
    if (expression.kind != Expr::Kind::Call) return false;
    const std::string& name = expression.text;
    if (isProducer(name) || name == "array" || name == "array.slice" || name == "map.new" ||
        name == "map.keys" || name == "map.values" || isStruct(program, name))
        return true;
    if (name == "array.pop")
        return !expression.arguments.empty() &&
            expression.arguments.front()->kind == Expr::Kind::Name;
    for (const auto& function : program.functions)
        if (function.name == name) return !isSyntheticName(name);
    return false;
}

ReleasePlanner::ReleasePlanner(const Program& program, const EffectTable& effects,
                               const ResultOwnership& results, const Function& function,
                               const PlanBasis& basis)
    : program_(program), effects_(effects), results_(results), function_(function),
      scope_(basis.scope), liveness_(basis.liveness) {
    plan_.variables = basis.variables;
}

PlanBasis preparePlan(const EffectTable& effects, const Function& function) {
    PlanBasis basis;
    RootScope& scope = basis.scope;
    scope.function = &function;
    for (const auto& name : function.slotNames)
        if (!isGlobalVariable(function, name)) scope.names[name] = {};
    for (std::size_t i = 0; i < function.parameters.size(); ++i)
        scope.names[function.parameters[i]] = parameterReach(i);
    for (std::size_t slot = 0; slot < function.slotNames.size(); ++slot) {
        const std::string& name = function.slotNames[slot];
        const Type& type = function.slotTypes[slot];
        if (isGlobalVariable(function, name) || !livesInMemory(type)) continue;
        OwnedVariable variable;
        variable.type = type;
        variable.own = kSharedRoot + 1 + slot * 2;
        variable.inside = variable.own + 1;
        variable.values.set(variable.own);
        scope.names[name].self.set(variable.own);
        scope.names[name].inside.set(variable.inside);
        basis.variables[name] = variable;
    }
    effects.settleRoots(scope, function.body);
    basis.liveness = findLiveness(function);
    return basis;
}

ReleasePlan ReleasePlanner::plan() {
    addStatements(function_.body);
    while (settleOnce()) {}
    chooseReleases();
    return std::move(plan_);
}

const NameSet& ReleasePlanner::liveAfter(const Stmt* statement) const {
    static const NameSet empty;
    const auto found = liveness_.after.find(statement);
    return found == liveness_.after.end() ? empty : found->second;
}

const NameSet& ReleasePlanner::liveDuring(const Stmt* statement) const {
    static const NameSet empty;
    const auto found = liveness_.during.find(statement);
    return found == liveness_.during.end() ? empty : found->second;
}

void ReleasePlanner::addStatements(const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) addStatement(*statement, false);
}

void ReleasePlanner::addStatement(const Stmt& statement, bool clause) {
    statements_.push_back(&statement);
    if (clause) clauses_.insert(&statement);
    if (statement.target) markConditional(*statement.target, false);
    if (statement.expression) markConditional(*statement.expression, false);
    if (statement.initializer) addStatement(*statement.initializer, true);
    if (statement.step) addStatement(*statement.step, true);
    for (const auto& branch : statement.branches) addStatements(branch.body);
    addStatements(statement.elseBody);
    addStatements(statement.body);
}

void ReleasePlanner::markConditional(const Expr& expression, bool conditional) {
    if (conditional && expression.kind == Expr::Kind::Name) conditional_.insert(&expression);
    const bool skips = expression.kind == Expr::Kind::Binary &&
        (expression.text == "&&" || expression.text == "||");
    const bool repeats = expression.kind == Expr::Kind::Call && expression.text == "array";
    if (expression.left) markConditional(*expression.left, conditional);
    if (expression.right) markConditional(*expression.right, conditional || skips);
    for (const auto& argument : expression.arguments)
        markConditional(*argument, conditional || repeats);
    for (const auto& part : expression.stringParts)
        if (part.expression) markConditional(*part.expression, conditional);
}

OwnedVariable* ReleasePlanner::find(const std::string& name) {
    const auto found = plan_.variables.find(name);
    return found == plan_.variables.end() ? nullptr : &found->second;
}

bool ReleasePlanner::growsItself(const std::string& name, const Expr& value) const {
    const Expr* base = &value;
    while (returnsFirstList(*base)) base = base->arguments.front().get();
    return base != &value && base->kind == Expr::Kind::Name && base->text == name;
}

bool ReleasePlanner::settleOnce() {
    const auto before = plan_.variables;
    escaped_ = {};
    plan_.moves.clear();
    plan_.result = {true, true};
    for (auto& [name, variable] : plan_.variables) variable.ever = false;
    for (std::size_t i = 0; i < function_.parameters.size(); ++i)
        if (OwnedVariable* parameter = find(function_.parameters[i])) parameter->always = false;
    for (const Stmt* statement : statements_) {
        current_ = statement;
        settleStatement(*statement);
    }
    bool changed = false;
    for (auto& [name, variable] : plan_.variables) {
        if (escaped_.test(variable.own)) variable.owns = false;
        if (escaped_.test(variable.inside)) variable.contents = false;
        const OwnedVariable& old = before.at(name);
        changed = changed || old.owns != variable.owns || old.contents != variable.contents ||
            old.always != variable.always || old.ever != variable.ever ||
            !(old.values == variable.values);
    }
    return changed;
}

void ReleasePlanner::settleStatement(const Stmt& statement) {
    movesAllowed_ = !clauses_.count(&statement);
    if (isPlainAssign(statement)) {
        if (find(statement.name)) settleAssignment(statement.name, *statement.expression, &statement);
        else if (!scope_.names.count(statement.name)) store(nullptr, *statement.expression);
    } else if (statement.target) {
        store(statement.target->left.get(), *statement.expression);
    } else if (statement.kind == Stmt::Kind::Return && statement.expression) {
        const Ownership returned = ownership(*statement.expression);
        plan_.result.value = plan_.result.value && returned.value;
        plan_.result.contents = plan_.result.contents && returned.contents;
    }
    visitOwnExpressions(statement, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Call) settleCall(expression);
    });
}

void ReleasePlanner::settleAssignment(const std::string& name, const Expr& value,
                                      const Stmt* statement) {
    OwnedVariable& variable = *find(name);
    if (statement && clauses_.count(statement)) variable.owns = false;
    if (growsItself(name, value)) return;
    const bool allowed = movesAllowed_;
    movesAllowed_ = allowed && variable.owns;
    const Ownership owned = ownership(value);
    movesAllowed_ = allowed;
    if (statement) plan_.takesOwnership[statement] = owned.value;
    if (!owned.value) {
        variable.always = false;
        return;
    }
    variable.ever = true;
    const Expr& base = grownValue(value);
    if (base.kind == Expr::Kind::Name && find(base.text))
        variable.values |= find(base.text)->values;
    if (!owned.contents) variable.contents = false;
}

void ReleasePlanner::store(const Expr* container, const Expr& value) {
    if (!livesInMemory(value.type)) return;
    const Ownership owned = ownership(value);
    const Reach reach = effects_.reachOf(scope_, value);
    if (!owned.value) escaped_ |= reach.all();
    else if (!owned.contents) escaped_ |= reach.inside;
    if (container && !owned.all()) dropContents(effects_.reachOf(scope_, *container).self);
}

void ReleasePlanner::dropContents(const Roots& containers) {
    for (auto& [name, variable] : plan_.variables)
        if (containers.test(variable.own) || containers.test(variable.inside))
            variable.contents = false;
}

void ReleasePlanner::settleCall(const Expr& call) {
    const auto& arguments = call.arguments;
    if (isKeep(call)) {
        settleAssignment(arguments[0]->text, *arguments[1], nullptr);
        return;
    }
    if (call.text == "_kith.free") {
        OwnedVariable* freed = arguments[0]->kind == Expr::Kind::Name
            ? find(arguments[0]->text) : nullptr;
        if (freed) escaped_.set(freed->own);
        return;
    }
    std::vector<const Expr*> passed;
    if (const Effects* callee = effects_.calledEffects(call, passed)) {
        escaped_ |= effects_.throughArguments(scope_, passed, callee->stores);
        dropContents(effects_.throughArguments(scope_, passed, callee->receives));
    } else if (call.text == "array.push" && arguments.size() == 2) {
        store(arguments[0].get(), *arguments[1]);
    } else if (call.text == "array.insert" && arguments.size() == 3) {
        store(arguments[0].get(), *arguments[2]);
    } else if (call.text == "write" && arguments.size() == 3 &&
               arguments[0]->type == ValueType::Array) {
        store(arguments[0].get(), *arguments[2]);
    } else if (call.text == "array.concat" && arguments.size() == 2) {
        if (!livesInMemory(arguments[0]->type.elementType())) return;
        escaped_ |= effects_.reachOf(scope_, *arguments[1]).inside;
        dropContents(effects_.reachOf(scope_, *arguments[0]).self);
    } else if (call.text == "memory.free") {
        for (const auto& argument : arguments)
            escaped_ |= effects_.reachOf(scope_, *argument).self;
    } else if (!effects_.onlyReads(call)) {
        for (const auto& argument : arguments)
            escaped_ |= effects_.reachOf(scope_, *argument).all();
    }
}

bool ReleasePlanner::movesOut(const Expr& name) {
    const OwnedVariable* variable = find(name.text);
    const bool ordinary = current_->kind == Stmt::Kind::Assign ||
        current_->kind == Stmt::Kind::Expression || current_->kind == Stmt::Kind::Return;
    if (!movesAllowed_ || !ordinary || !variable || !variable->owns || !variable->always ||
        conditional_.count(&name) || mentions(*current_, name.text) != 1)
        return false;
    const bool replaced = isPlainAssign(*current_) && current_->name == name.text;
    if (!replaced && liveAfter(current_).count(name.text)) return false;
    plan_.moves[current_].insert(name.text);
    return true;
}

Ownership ReleasePlanner::ownership(const Expr& expression) {
    if (!livesInMemory(expression.type)) {
        const bool empty = expression.kind == Expr::Kind::Integer && expression.integer == 0;
        return {empty, empty};
    }
    switch (expression.kind) {
        case Expr::Kind::String:
            return {true, true};
        case Expr::Kind::Name:
            if (!movesOut(expression)) return {};
            return {true, find(expression.text)->contents};
        case Expr::Kind::ArrayLiteral:
            return ownershipOfAll(expression, 0, 1);
        case Expr::Kind::Call:
            return ownershipOfCall(expression);
        default:
            return {};
    }
}

Ownership ReleasePlanner::ownershipOfAll(const Expr& expression, std::size_t first,
                                         std::size_t step) {
    Ownership result{true, true};
    for (std::size_t i = first; i < expression.arguments.size(); i += step) {
        const Expr& argument = *expression.arguments[i];
        if (livesInMemory(argument.type) && !ownership(argument).all()) result.contents = false;
    }
    return result;
}

Ownership ReleasePlanner::ownershipOfCall(const Expr& call) {
    const auto& arguments = call.arguments;
    if (isGrowth(call)) {
        Ownership result = ownership(*arguments[0]);
        const bool simple = !livesInMemory(arguments[0]->type.elementType());
        if (!simple && (call.text == "array.concat" || !ownership(*arguments[1]).all()))
            result.contents = false;
        return result;
    }
    if (call.text == "compiler.black_box" && arguments.size() == 1)
        return ownership(*arguments[0]);
    if (call.text == "array.pop" && !arguments.empty() &&
        arguments[0]->kind == Expr::Kind::Name) {
        const OwnedVariable* list = find(arguments[0]->text);
        if (list && list->owns && list->contents && list->always) return {true, true};
        return {};
    }
    if ((call.text == "array.sort" || call.text == "array.reverse") && arguments.size() == 1)
        return ownership(*arguments[0]);
    if (call.text == "array.insert" && arguments.size() == 3) {
        Ownership result = ownership(*arguments[0]);
        if (livesInMemory(arguments[0]->type.elementType()) && !ownership(*arguments[2]).all())
            result.contents = false;
        return result;
    }
    if (call.text == "array") {
        if (arguments.size() < 2 || !livesInMemory(arguments[1]->type) ||
            isFixedText(*arguments[1]))
            return {true, true};
        return {true, makesNewContainer(*arguments[1]) && ownership(*arguments[1]).all()};
    }
    if (call.text == "array.slice" || call.text == "map.values" || call.text == "map.keys")
        return {true, !livesInMemory(call.type.elementType())};
    if (call.text == "map.new") return ownershipOfAll(call, 1, 2);
    if (isProducer(call.text)) return {true, true};
    const auto result = results_.find(call.text);
    if (result != results_.end()) return result->second;
    if (isStruct(program_, call.text)) return ownershipOfAll(call, 0, 1);
    return {};
}

Roots ReleasePlanner::freshlyMoved(const Stmt* statement, const std::string& target) const {
    Roots result;
    const auto moved = plan_.moves.find(statement);
    if (moved == plan_.moves.end()) return result;
    for (const auto& name : moved->second) {
        const OwnedVariable& variable = plan_.variables.at(name);
        bool shared = false;
        for (const auto& [other, reach] : scope_.names) {
            const Roots held = reach.all();
            if (other != name && other != target &&
                (held.meets(variable.values) || held.test(variable.inside)))
                shared = true;
        }
        if (shared) continue;
        result.set(variable.own);
        result.set(variable.inside);
    }
    return result;
}

Release ReleasePlanner::depth(const std::string& name, const Stmt* statement, const Expr* kept,
                              const NameSet& live) const {
    const OwnedVariable& variable = plan_.variables.at(name);
    if (!variable.released()) return Release::None;
    Roots held = kept ? effects_.reachOf(scope_, *kept).all() : Roots();
    const bool returning = statement && statement->kind == Stmt::Kind::Return;
    held.remove(freshlyMoved(statement, returning ? std::string() : name));
    if (held.meets(variable.values)) return Release::None;
    bool deep = variable.contents && !held.test(variable.inside) && !held.meets(movedRoots_);
    for (const auto& other : live) {
        const auto reach = scope_.names.find(other);
        if (other == name || reach == scope_.names.end()) continue;
        held = reach->second.all();
        const auto owner = plan_.variables.find(other);
        if (owner != plan_.variables.end()) {
            held.reset(owner->second.own);
            held.reset(owner->second.inside);
        }
        if (held.meets(variable.values)) return Release::None;
        if (held.test(variable.inside) || held.meets(movedRoots_)) deep = false;
    }
    return deep ? Release::Deep : Release::Shallow;
}

namespace {
bool plainIndex(const Expr& expression) {
    switch (expression.kind) {
        case Expr::Kind::Integer:
        case Expr::Kind::Name:
            return true;
        case Expr::Kind::String:
            for (const auto& part : expression.stringParts)
                if (part.expression) return false;
            return true;
        case Expr::Kind::Unary:
            return plainIndex(*expression.left);
        case Expr::Kind::Binary:
            return plainIndex(*expression.left) && plainIndex(*expression.right);
        default:
            return false;
    }
}
}

namespace {
bool plainPart(const Expr& expression) {
    if (plainIndex(expression)) return true;
    if (expression.kind == Expr::Kind::Member) return plainPart(*expression.left);
    if (expression.kind == Expr::Kind::Call && expression.text == "_kith.keep" &&
        expression.arguments.size() == 2)
        return plainPart(*expression.arguments[1]);
    static const NameSet formatting = {"_kith.format", "_kith.fresh", "_kith.view", "float",
                                       "int", "_kith_fmt_number", "_kith_fmt_text"};
    if (expression.kind != Expr::Kind::Call || !formatting.count(expression.text)) return false;
    for (const auto& argument : expression.arguments)
        if (!plainPart(*argument)) return false;
    return true;
}

bool plainKey(const Expr& expression) {
    if (plainIndex(expression)) return true;
    if (expression.kind != Expr::Kind::Call || expression.text != "_kith.keep" ||
        expression.arguments.size() != 2 ||
        expression.arguments[1]->kind != Expr::Kind::String)
        return false;
    for (const auto& part : expression.arguments[1]->stringParts)
        if (part.expression && !plainPart(*part.expression)) return false;
    return true;
}
}

namespace {
const Expr* pathRoot(const Expr& place) {
    const Expr* at = &place;
    while (at->kind == Expr::Kind::Member ||
           (at->kind == Expr::Kind::Index && at->left->type != ValueType::Map &&
            plainIndex(*at->right)))
        at = at->left.get();
    return at->kind == Expr::Kind::Name ? at : nullptr;
}
}

bool ReleasePlanner::changesNothing(const Expr& expression) const {
    static const NameSet changing = {
        "array.push", "array.pop", "array.insert", "array.sort", "array.reverse",
        "array.concat", "map.remove", "free", "write", "memory.free", "_kith.free"
    };
    bool calm = true;
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind != Expr::Kind::Call) return;
        const Effects* callee = effects_.effects(part.text);
        if (changing.count(part.text) ||
            (callee && (callee->changes.any() || callee->stores.any() ||
                        callee->receives.any() || !callee->writesGlobals.empty())))
            calm = false;
    });
    return calm;
}

Release ReleasePlanner::replacedItem(const Stmt& statement) const {
    const Expr* target = statement.target.get();
    const Expr* value = statement.expression.get();
    const bool removes = !target && statement.kind == Stmt::Kind::Expression && value &&
        value->kind == Expr::Kind::Call && value->text == "map.remove" &&
        value->arguments.size() == 2;
    if (removes) {
        target = value->arguments[0].get();
        if (target->kind != Expr::Kind::Name || !plainKey(*value->arguments[1]) ||
            (!livesInMemory(target->type.elementType()) &&
             target->type.keyType() != ValueType::String))
            return Release::None;
        value = nullptr;
    } else {
        const bool slot = target && target->kind == Expr::Kind::Index;
        if (!target || (!slot && target->kind != Expr::Kind::Member) || !target->left ||
            !livesInMemory(target->type) ||
            (slot && !(target->left->type == ValueType::Map ? plainKey(*target->right)
                                                            : plainIndex(*target->right))))
            return Release::None;
        target = pathRoot(*target->left);
        if (!target) return Release::None;
    }
    const auto found = plan_.variables.find(target->text);
    if (found == plan_.variables.end()) return Release::None;
    const OwnedVariable& owner = found->second;
    if (!owner.released() || !owner.contents || !owner.always) return Release::None;
    if (value && !changesNothing(*value)) return Release::None;
    Roots held = value ? effects_.reachOf(scope_, *value).all() : Roots();
    if (held.test(owner.inside) || held.meets(owner.values) || held.meets(movedRoots_))
        return Release::None;
    NameSet live = liveDuring(&statement);
    const NameSet& after = liveAfter(&statement);
    live.insert(after.begin(), after.end());
    for (const auto& other : live) {
        if (other == target->text) continue;
        const auto reach = scope_.names.find(other);
        if (reach == scope_.names.end()) continue;
        held = reach->second.all();
        const auto variable = plan_.variables.find(other);
        if (variable != plan_.variables.end()) held.reset(variable->second.own);
        if (held.test(owner.inside) || held.meets(owner.values) || held.meets(movedRoots_))
            return Release::None;
    }
    return Release::Deep;
}

void ReleasePlanner::chooseReleases() {
    movedRoots_ = {};
    for (const auto& [statement, names] : plan_.moves) {
        if (statement->kind == Stmt::Kind::Return) continue;
        for (const auto& name : names) {
            movedRoots_.set(plan_.variables.at(name).own);
            movedRoots_.set(plan_.variables.at(name).inside);
        }
    }
    for (const Stmt* statement : statements_) {
        const auto moved = plan_.moves.find(statement);
        if ((statement->target || statement->kind == Stmt::Kind::Expression) &&
            !clauses_.count(statement)) {
            const Release item = replacedItem(*statement);
            if (item != Release::None) plan_.replaced[statement] = item;
        }
        if (isPlainAssign(*statement) && find(statement->name) && !clauses_.count(statement) &&
            !growsItself(statement->name, *statement->expression) &&
            (moved == plan_.moves.end() || !moved->second.count(statement->name)))
            plan_.assignments[statement] = depth(statement->name, statement,
                statement->expression.get(), liveAfter(statement));
        visitOwnExpressions(*statement, [&](const Expr& expression) {
            if (!isKeep(expression)) return;
            const std::string& name = expression.arguments[0]->text;
            plan_.temporaries[&expression] = depth(name, statement,
                expression.arguments[1].get(), liveDuring(statement));
        });
        if (statement->kind != Stmt::Kind::Return || function_.name == "main") continue;
        for (const auto& [name, variable] : plan_.variables)
            if (moved == plan_.moves.end() || !moved->second.count(name))
                plan_.returns[statement][name] =
                    depth(name, statement, statement->expression.get(), {});
    }
    if (function_.name == "main") return;
    for (const auto& [name, variable] : plan_.variables)
        plan_.end[name] = depth(name, nullptr, nullptr, {});
}
}
