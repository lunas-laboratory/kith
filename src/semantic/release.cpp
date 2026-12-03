#include "release.hpp"
#include "../frontend/ast_walk.hpp"
#include "build_ast.hpp"
#include "free.hpp"
#include "release_plan.hpp"
#include "release_temporaries.hpp"
#include "type_rules.hpp"
#include <deque>

namespace kith {
using namespace build;

namespace {
bool isManaged(const Function& function) {
    return !isSyntheticName(function.name) || function.name.rfind("_kith_task_", 0) == 0;
}

std::string ownedFlag(const std::string& name) {
    return "_kith_owned_" + name;
}

class ReleaseFunctions {
public:
    explicit ReleaseFunctions(const Program& program) : program_(program) {}

    StmtPtr release(ExprPtr value, const Type& type, Release depth) {
        const SourcePos pos = value->pos;
        if (type == ValueType::String)
            return evaluate(callWith("_kith.release", ValueType::Integer, pos, std::move(value)));
        if (depth == Release::Deep && (holdsValues(type) || hasTextKeys(type)))
            return evaluate(callWith(functionFor(type), ValueType::Integer, pos,
                callWith("_kith.address", ValueType::Integer, pos, std::move(value))));
        if (type == ValueType::Map)
            return evaluate(callWith("_kith_map_free", ValueType::Integer, pos,
                callWith("_kith.address", ValueType::Integer, pos, std::move(value))));
        return evaluate(callWith("_kith.free", ValueType::Integer, pos, std::move(value)));
    }

    std::vector<StmtPtr> force(Function& function, ExprPtr value, const Type& type) {
        const SourcePos pos = value->pos;
        std::vector<StmtPtr> result;
        if (type == ValueType::String || !holdsValues(type)) {
            result.push_back(release(std::move(value), type, Release::Deep));
            return result;
        }
        addVariable(function, kHeld, ValueType::Integer);
        addVariable(function, kSeen, ValueType::Integer);
        result.push_back(assign(kHeld, callWith("_kith.address", ValueType::Integer, pos,
                                                std::move(value))));
        result.push_back(assign(kSeen, callWith("_kith_seen_new", ValueType::Integer, pos)));
        result.push_back(evaluate(callWith("_kith_seen_add", ValueType::Integer, pos,
            counter(kSeen, pos), counter(kHeld, pos))));
        result.push_back(evaluate(callWith(functionFor(type, true), ValueType::Integer, pos,
            counter(kHeld, pos), counter(kSeen, pos))));
        result.push_back(evaluate(callWith("_kith_seen_drop", ValueType::Integer, pos,
                                           counter(kSeen, pos))));
        return result;
    }

    void moveTo(Program& program) {
        for (auto& function : functions_) program.functions.push_back(std::move(function));
    }

private:
    static bool hasTextKeys(const Type& type) {
        return type == ValueType::Map && type.keyType() == ValueType::String;
    }

    const StructDef* structOf(const Type& type) const {
        for (const auto& definition : program_.structs)
            if (definition.name == type.structName) return &definition;
        return nullptr;
    }

    bool holdsValues(const Type& type) const {
        if (type != ValueType::Struct) return livesInMemory(type.elementType());
        const StructDef* definition = structOf(type);
        if (!definition) return false;
        for (const Type& field : definition->fieldTypes)
            if (livesInMemory(field)) return true;
        return false;
    }

    static std::string describe(const Type& type) {
        switch (type.kind) {
            case ValueType::Array: return "list(" + describe(type.elementType()) + ")";
            case ValueType::Map:
                return (hasTextKeys(type) ? "textmap(" : "map(") + describe(type.elementType()) +
                    ")";
            case ValueType::Struct: return "struct " + type.structName;
            case ValueType::String: return "text";
            default: return "number";
        }
    }

    std::string functionFor(const Type& type, bool forced = false) {
        const std::string description = (forced ? "forced " : "") + describe(type);
        const auto known = names_.find(description);
        if (known != names_.end()) return known->second;
        const std::string name = (forced ? "_kith_force_" : "_kith_release_") +
            std::to_string(names_.size());
        names_[description] = name;
        std::vector<StmtPtr> body = type == ValueType::Array ? releaseList(type, forced)
            : type == ValueType::Map ? releaseMap(type, forced) : releaseStruct(type, forced);
        Function function;
        function.name = name;
        function.returnType = ValueType::Integer;
        function.parameters = {"value"};
        function.parameterTypes = {ValueType::Integer};
        addVariable(function, "value", ValueType::Integer);
        addVariable(function, "at", ValueType::Integer);
        if (forced) {
            function.parameters.push_back("seen");
            function.parameterTypes.push_back(ValueType::Integer);
            addVariable(function, "seen", ValueType::Integer);
        }
        function.body.push_back(when(binary("!=", number("value"), integer(0, pos_),
                                            ValueType::Integer), std::move(body)));
        auto done = std::make_unique<Stmt>();
        done->kind = Stmt::Kind::Return;
        done->expression = integer(0, pos_);
        function.body.push_back(std::move(done));
        functions_.push_back(std::move(function));
        return name;
    }

    ExprPtr number(const std::string& name) const { return counter(name, pos_); }

    ExprPtr read(ExprPtr address, std::int64_t offset) const {
        return callWith("memory.read", ValueType::Integer, pos_,
            binary("+", std::move(address), integer(offset, pos_), ValueType::Integer));
    }

    ExprPtr itemAddress(ExprPtr items, std::int64_t size) const {
        return binary("+", std::move(items),
            binary("*", number("at"), integer(size, pos_), ValueType::Integer),
            ValueType::Integer);
    }

    StmtPtr releaseItem(ExprPtr address, const Type& type, bool forced) {
        if (!forced)
            return release(callWith("_kith.value", type, pos_, std::move(address)), type,
                           Release::Deep);
        ExprPtr fresh = callWith("_kith_seen_add", ValueType::Integer, pos_, number("seen"),
                                 cloneExpr(*address));
        std::vector<StmtPtr> body;
        if (type != ValueType::String && holdsValues(type))
            body.push_back(evaluate(callWith(functionFor(type, true), ValueType::Integer, pos_,
                                             std::move(address), number("seen"))));
        else
            body.push_back(release(callWith("_kith.value", type, pos_, std::move(address)),
                                   type, Release::Deep));
        return when(binary("!=", std::move(fresh), integer(0, pos_), ValueType::Integer),
                    std::move(body));
    }

    std::vector<StmtPtr> releaseList(const Type& type, bool forced) {
        std::vector<StmtPtr> items;
        items.push_back(releaseItem(read(itemAddress(read(number("value"), 8), 8), 0),
                                    type.elementType(), forced));
        std::vector<StmtPtr> body;
        body.push_back(countedLoop("at", integer(0, pos_), read(number("value"), 0),
                                   std::move(items)));
        body.push_back(release(callWith("_kith.value", listType(), pos_, number("value")),
                               listType(), Release::Shallow));
        return body;
    }

    std::vector<StmtPtr> releaseStruct(const Type& type, bool forced) {
        std::vector<StmtPtr> body;
        const StructDef* definition = structOf(type);
        for (std::size_t i = 0; i < definition->fieldTypes.size(); ++i)
            if (livesInMemory(definition->fieldTypes[i]))
                body.push_back(releaseItem(read(number("value"),
                    static_cast<std::int64_t>(i) * 8), definition->fieldTypes[i], forced));
        body.push_back(evaluate(callWith("_kith.free", ValueType::Integer, pos_,
                                         number("value"))));
        return body;
    }

    std::vector<StmtPtr> releaseMap(const Type& type, bool forced) {
        std::vector<StmtPtr> body;
        if (livesInMemory(type.elementType())) {
            const auto entry = [&] { return itemAddress(read(number("value"), 8), 24); };
            std::vector<StmtPtr> item;
            item.push_back(releaseItem(read(entry(), 16), type.elementType(), forced));
            std::vector<StmtPtr> entries;
            entries.push_back(when(binary("!=", read(entry(), 0), integer(0, pos_),
                                          ValueType::Integer), std::move(item)));
            body.push_back(countedLoop("at", integer(0, pos_), read(number("value"), 32),
                                       std::move(entries)));
        }
        body.push_back(evaluate(callWith("_kith_map_release", ValueType::Integer, pos_,
            number("value"), integer(hasTextKeys(type) ? 1 : 0, pos_))));
        return body;
    }

    static constexpr const char* kHeld = "_kith_freed";
    static constexpr const char* kSeen = "_kith_seen";

    const Program& program_;
    const SourcePos pos_;
    std::map<std::string, std::string> names_;
    std::deque<Function> functions_;
};

class ReleaseInserter {
public:
    ReleaseInserter(Function& function, const ReleasePlan& plan, ReleaseFunctions& releases)
        : function_(function), plan_(plan), releases_(releases) {}

    void run() {
        rewrite(function_.body);
        const bool returns = !function_.body.empty() &&
            function_.body.back()->kind == Stmt::Kind::Return;
        if (!returns) {
            for (const auto& [name, depth] : plan_.end)
                addRelease(function_.body, name, name, depth, function_.pos);
        }
        addStartValues();
    }

private:
    const OwnedVariable& owned(const std::string& name) const {
        return plan_.variables.at(name);
    }

    ExprPtr read(const std::string& name, const SourcePos& pos) const {
        return variable(name, variableOf(name), pos);
    }

    Type variableOf(const std::string& name) const {
        return function_.slotTypes[static_cast<std::size_t>(function_.slots.at(name))];
    }

    StmtPtr guarded(const std::string& name, StmtPtr statement) {
        if (!owned(name).needsFlag()) return statement;
        std::vector<StmtPtr> body;
        const SourcePos pos = statement->pos;
        body.push_back(std::move(statement));
        return when(counter(ownedFlag(name), pos), std::move(body));
    }

    void addRelease(std::vector<StmtPtr>& list, const std::string& name,
                    const std::string& holder, Release depth, const SourcePos& pos) {
        if (depth == Release::None) return;
        started_.insert(name);
        list.push_back(guarded(name, releases_.release(variable(holder, owned(name).type, pos),
                                                       owned(name).type, depth)));
    }

    void finishTemporaries(ExprPtr& slot) {
        if (!slot) return;
        finishTemporaries(slot->left);
        finishTemporaries(slot->right);
        for (auto& argument : slot->arguments) finishTemporaries(argument);
        for (auto& part : slot->stringParts) finishTemporaries(part.expression);
        if (slot->kind != Expr::Kind::Call || slot->text != "_kith.keep") return;
        const std::string name = slot->arguments[0]->text;
        const Release depth = plan_.temporaries.at(slot.get());
        if (!owned(name).released() || owned(name).needsFlag()) {
            ExprPtr value = std::move(slot->arguments[1]);
            slot = std::move(value);
            return;
        }
        started_.insert(name);
        if (depth == Release::None) return;
        StmtPtr release = releases_.release(variable(name, owned(name).type, slot->pos),
                                            owned(name).type, depth);
        slot->arguments.push_back(std::move(release->expression));
    }

    void finishExpressions(Stmt& statement) {
        if (statement.target) {
            finishTemporaries(statement.target->left);
            finishTemporaries(statement.target->right);
        }
        finishTemporaries(statement.expression);
        for (auto& branch : statement.branches) finishTemporaries(branch.condition);
        if (statement.initializer) finishExpressions(*statement.initializer);
        if (statement.step) finishExpressions(*statement.step);
    }

    void rewrite(std::vector<StmtPtr>& list) {
        std::vector<StmtPtr> result;
        for (auto& statement : list) {
            for (auto& branch : statement->branches) rewrite(branch.body);
            rewrite(statement->elseBody);
            rewrite(statement->body);
            if (statement->kind == Stmt::Kind::Return) addReturn(result, std::move(statement));
            else if (statement->expression && isFree(*statement->expression))
                addFree(result, std::move(statement));
            else addStatement(result, std::move(statement));
        }
        list = std::move(result);
    }

    void addStatement(std::vector<StmtPtr>& result, StmtPtr statement) {
        const Stmt* key = statement.get();
        const std::string name = statement->name;
        const SourcePos pos = statement->pos;
        const auto replaced = plan_.assignments.find(key);
        const Release depth =
            replaced == plan_.assignments.end() ? Release::None : replaced->second;
        const std::string old = "_kith_old_" + name;
        if (depth != Release::None) {
            addVariable(function_, old, owned(name).type);
            result.push_back(assign(old, read(name, pos)));
        }
        const auto item = plan_.replaced.find(key);
        const std::string oldItem = "_kith_old_item_" + std::to_string(items_);
        Type itemType;
        if (item != plan_.replaced.end()) {
            ++items_;
            ExprPtr old = takeOldItem(*statement, result);
            if (old) {
                itemType = old->type;
                addVariable(function_, oldItem, itemType);
                result.push_back(assign(oldItem, std::move(old)));
            }
        }
        finishExpressions(*statement);
        result.push_back(std::move(statement));
        addRelease(result, name, old, depth, pos);
        if (item != plan_.replaced.end() && livesInMemory(itemType))
            result.push_back(releases_.release(variable(oldItem, itemType, pos), itemType,
                                               item->second));
        const auto taken = plan_.takesOwnership.find(key);
        if (taken != plan_.takesOwnership.end() && owned(name).needsFlag()) {
            addVariable(function_, ownedFlag(name), ValueType::Integer);
            result.push_back(assign(ownedFlag(name), integer(taken->second ? 1 : 0, pos)));
        }
        const auto moved = plan_.moves.find(key);
        if (moved == plan_.moves.end()) return;
        for (const auto& source : moved->second)
            if (source != name) result.push_back(assign(source, integer(0, pos)));
    }

    ExprPtr takeOldItem(Stmt& statement, std::vector<StmtPtr>& result) {
        const bool removes = !statement.target;
        Expr& place = removes ? *statement.expression : *statement.target;
        const Expr& map = removes ? *place.arguments[0] : *place.left;
        if (!removes && map.type != ValueType::Map) return cloneExpr(place);
        ExprPtr& key = removes ? place.arguments[1] : place.right;
        const Type valueType = map.type.elementType();
        if (removes && map.type.keyType() == ValueType::String)
            statement.expression->text = "map.drop";
        if (key->kind == Expr::Kind::Call && key->text == "_kith.keep") {
            const std::string name = key->arguments[0]->text;
            const Type type = key->type;
            const SourcePos pos = key->pos;
            ExprPtr kept = std::move(key);
            key = variable(name, type, pos);
            if (owned(name).released() && !owned(name).needsFlag()) {
                finishTemporaries(kept);
                result.push_back(evaluate(std::move(kept)));
            } else {
                ExprPtr value = std::move(kept->arguments[1]);
                finishTemporaries(value);
                result.push_back(assign(name, std::move(value)));
            }
        }
        if (!livesInMemory(valueType)) return nullptr;
        return callWith("map.get", valueType, place.pos, cloneExpr(map), cloneExpr(*key),
                        callWith("_kith.value", valueType, place.pos, integer(0, place.pos)));
    }

    static ExprPtr emptyValue(const Type& type, const SourcePos& pos) {
        if (type != ValueType::String)
            return callWith("_kith.value", type, pos, integer(0, pos));
        ExprPtr text = typed(Expr::Kind::String, type, pos);
        text->stringParts.push_back({"", nullptr, pos});
        return text;
    }

    static bool isFixed(const Expr& expression) {
        if (expression.kind == Expr::Kind::String) {
            for (const auto& part : expression.stringParts)
                if (part.expression) return false;
            return true;
        }
        return expression.kind == Expr::Kind::Name || expression.kind == Expr::Kind::Integer ||
            expression.kind == Expr::Kind::Float;
    }

    ExprPtr steady(std::vector<StmtPtr>& result, ExprPtr expression) {
        if (expression->kind == Expr::Kind::Index || expression->kind == Expr::Kind::Member) {
            expression->left = steady(result, std::move(expression->left));
            if (expression->right) expression->right = steady(result, std::move(expression->right));
            return expression;
        }
        if (isFixed(*expression)) return expression;
        const std::string name = "_kith_free_part_" + std::to_string(parts_++);
        const Type type = expression->type;
        const SourcePos pos = expression->pos;
        addVariable(function_, name, type);
        result.push_back(assign(name, std::move(expression)));
        return variable(name, type, pos);
    }

    void addFree(std::vector<StmtPtr>& result, StmtPtr statement) {
        finishExpressions(*statement);
        ExprPtr place = std::move(statement->expression->arguments.front());
        const Type type = place->type;
        const SourcePos pos = statement->pos;
        if (!livesInMemory(type)) return;
        ExprPtr value;
        if (place->kind == Expr::Kind::Name) {
            value = cloneExpr(*place);
            for (auto& step : releases_.force(function_, std::move(value), type))
                result.push_back(std::move(step));
            result.push_back(assign(place->text, emptyValue(type, pos)));
            return;
        }
        place = steady(result, std::move(place));
        addVariable(function_, kItem, ValueType::Integer);
        result.push_back(assign(kItem, callWith("_kith.address", ValueType::Integer, pos,
                                                cloneExpr(*place))));
        result.push_back(store(std::move(place), emptyValue(type, pos)));
        value = callWith("_kith.value", type, pos, counter(kItem, pos));
        for (auto& step : releases_.force(function_, std::move(value), type))
            result.push_back(std::move(step));
    }

    void addReturn(std::vector<StmtPtr>& result, StmtPtr statement) {
        const Stmt* key = statement.get();
        const SourcePos pos = statement->pos;
        finishExpressions(*statement);
        std::vector<StmtPtr> releases;
        const auto planned = plan_.returns.find(key);
        if (planned != plan_.returns.end())
            for (const auto& [name, depth] : planned->second)
                addRelease(releases, name, name, depth, pos);
        if (!releases.empty() && statement->expression &&
            statement->expression->kind != Expr::Kind::Integer) {
            addVariable(function_, kResult, function_.returnType);
            result.push_back(assign(kResult, std::move(statement->expression)));
            statement->expression = variable(kResult, function_.returnType, pos);
        }
        for (auto& release : releases) result.push_back(std::move(release));
        result.push_back(std::move(statement));
    }

    void addStartValues() {
        std::vector<StmtPtr> start;
        const NameSet parameters(function_.parameters.begin(), function_.parameters.end());
        for (const auto& name : started_)
            if (!parameters.count(name))
                start.push_back(assign(name, integer(0, function_.pos)));
        for (const auto& name : started_) {
            if (!owned(name).needsFlag()) continue;
            addVariable(function_, ownedFlag(name), ValueType::Integer);
            start.push_back(assign(ownedFlag(name), integer(0, function_.pos)));
        }
        for (auto& statement : function_.body) start.push_back(std::move(statement));
        function_.body = std::move(start);
    }

    static constexpr const char* kResult = "_kith_result";
    static constexpr const char* kItem = "_kith_free_item";

    Function& function_;
    const ReleasePlan& plan_;
    ReleaseFunctions& releases_;
    NameSet started_;
    int parts_ = 0;
    int items_ = 0;
};

void returnLastValue(Function& function) {
    if (function.name == "main" || function.body.empty()) return;
    Stmt& last = *function.body.back();
    if (last.kind == Stmt::Kind::Expression && last.expression && !isFree(*last.expression))
        last.kind = Stmt::Kind::Return;
}
}

void addReleases(Program& program) {
    ResultOwnership results;
    for (auto& function : program.functions) {
        if (!isManaged(function)) continue;
        returnLastValue(function);
        keepTemporaries(program, function);
        results[function.name] = {true, true};
    }

    const EffectTable effects(program, Tracked::EverythingInMemory);
    std::map<std::string, PlanBasis> bases;
    for (const auto& function : program.functions)
        if (isManaged(function)) bases.emplace(function.name, preparePlan(effects, function));
    std::map<std::string, ReleasePlan> plans;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& function : program.functions) {
            if (!isManaged(function)) continue;
            ReleasePlan plan =
                ReleasePlanner(program, effects, results, function, bases.at(function.name)).plan();
            changed = changed || !(results[function.name] == plan.result);
            results[function.name] = plan.result;
            plans[function.name] = std::move(plan);
        }
    }

    ReleaseFunctions releases(program);
    for (auto& function : program.functions)
        if (isManaged(function))
            ReleaseInserter(function, plans.at(function.name), releases).run();
    releases.moveTo(program);
}
}
