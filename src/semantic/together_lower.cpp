#include "together.hpp"
#include "../frontend/ast_walk.hpp"
#include "build_ast.hpp"
#include "maps.hpp"
#include "together_plan.hpp"
#include <deque>
#include <limits>
#include <map>

namespace kith {
using namespace build;

namespace {
const char* const kFrame = "_kith_frame";
const char* const kBegin = "_kith_begin";
const char* const kEnd = "_kith_end";
const char* const kPart = "_kith_part";

constexpr std::int64_t kWaitingLoop = 1;
constexpr std::int64_t kLightLoop = 2;
constexpr std::int64_t kWarnLoop = 4;
constexpr std::int64_t kWorkerShift = 256;
constexpr std::int64_t kMostWorkers = 4096;

StmtPtr releaseText(ExprPtr text) {
    const SourcePos pos = text->pos;
    return evaluate(callWith("_kith.release", ValueType::Integer, pos, std::move(text)));
}

StmtPtr release(ExprPtr block) {
    const SourcePos pos = block->pos;
    return evaluate(callWith("_kith.free", ValueType::Integer, pos, std::move(block)));
}

ExprPtr emptyValue(const Type& type, const SourcePos& pos) {
    if (type == ValueType::Float) return decimal(0.0, pos);
    return integer(0, pos);
}

ExprPtr extremeValue(const Type& type, bool lowest, const SourcePos& pos) {
    if (type == ValueType::Float) {
        const double infinity = std::numeric_limits<double>::infinity();
        return decimal(lowest ? -infinity : infinity, pos);
    }
    return integer(lowest ? std::numeric_limits<std::int64_t>::min()
                          : std::numeric_limits<std::int64_t>::max(), pos);
}

ExprPtr neutralValue(Merge merge, const Type& type, const SourcePos& pos) {
    const bool fraction = type == ValueType::Float;
    switch (merge) {
        case Merge::Product: return fraction ? decimal(1.0, pos) : integer(1, pos);
        case Merge::BitAnd: return integer(-1, pos);
        case Merge::Max: return extremeValue(type, true, pos);
        case Merge::Min: return extremeValue(type, false, pos);
        case Merge::Append: return typed(Expr::Kind::ArrayLiteral, type, pos);
        case Merge::Text: {
            auto text = typed(Expr::Kind::String, type, pos);
            text->stringParts.push_back({"", nullptr, pos});
            return text;
        }
        default: return fraction ? decimal(0.0, pos) : integer(0, pos);
    }
}

ExprPtr combined(Merge merge, const Type& type, ExprPtr whole, ExprPtr part) {
    const SourcePos pos = whole->pos;
    const auto operation = [&](const char* op) {
        return binary(op, std::move(whole), std::move(part), type);
    };
    const auto function = [&](const char* name) {
        return callWith(name, type, pos, std::move(whole), std::move(part));
    };
    switch (merge) {
        case Merge::Sum: return operation("+");
        case Merge::Product: return operation("*");
        case Merge::BitAnd: return operation("&");
        case Merge::BitOr: return operation("|");
        case Merge::BitXor: return operation("^");
        case Merge::Max: return function("math.max");
        case Merge::Min: return function("math.min");
        case Merge::Append: return function("array.concat");
        case Merge::Text: return function("string.concat");
    }
    return nullptr;
}

class Record {
public:
    Record(std::string name, const SourcePos& pos) {
        definition_.name = std::move(name);
        definition_.pos = pos;
    }

    const std::string& name() const { return definition_.name; }
    std::int64_t size() const { return static_cast<std::int64_t>(definition_.fields.size()); }

    void add(const std::string& field, const Type& type) {
        definition_.fields.push_back(field);
        definition_.fieldTypes.push_back(type);
    }

    ExprPtr field(const std::string& owner, const std::string& name, const SourcePos& pos) const {
        for (std::size_t i = 0; i < definition_.fields.size(); ++i) {
            if (definition_.fields[i] != name) continue;
            auto member = typed(Expr::Kind::Member, definition_.fieldTypes[i], pos);
            member->text = name;
            member->fieldIndex = static_cast<int>(i);
            member->left = variable(owner, structType(definition_.name), pos);
            return member;
        }
        return integer(0, pos);
    }

    StructDef finish() { return std::move(definition_); }

private:
    StructDef definition_;
};

std::string setFlag(const std::string& name) {
    return "_kith_set_" + name;
}

void markAssignments(std::vector<StmtPtr>& statements, const NameSet& names) {
    std::vector<StmtPtr> marked;
    const auto mark = [&](const Stmt& assignment) {
        if (isPlainAssign(assignment) && names.count(assignment.name))
            marked.push_back(assign(setFlag(assignment.name), integer(1, assignment.pos)));
    };
    for (auto& statement : statements) {
        for (auto& branch : statement->branches) markAssignments(branch.body, names);
        markAssignments(statement->elseBody, names);
        markAssignments(statement->body, names);
        if (statement->initializer) mark(*statement->initializer);
        mark(*statement);
        const bool markerIsLast = !marked.empty() && isPlainAssign(*statement) &&
            names.count(statement->name);
        if (markerIsLast) std::swap(marked.back(), statement);
        marked.push_back(std::move(statement));
    }
    statements = std::move(marked);
}

void insertBefore(std::vector<StmtPtr>& statements,
                  std::map<const Stmt*, std::vector<StmtPtr>>& additions) {
    std::vector<StmtPtr> result;
    for (auto& statement : statements) {
        const auto found = additions.find(statement.get());
        if (found != additions.end())
            for (auto& added : found->second) result.push_back(std::move(added));
        for (auto& branch : statement->branches) insertBefore(branch.body, additions);
        insertBefore(statement->elseBody, additions);
        insertBefore(statement->body, additions);
        result.push_back(std::move(statement));
    }
    statements = std::move(result);
}

ExprPtr mapCall(const char* name, const Type& type, ExprPtr map, ExprPtr key) {
    const SourcePos pos = map->pos;
    return callWith(name, type, pos, std::move(map), std::move(key));
}

ExprPtr missingKey(ExprPtr map, ExprPtr key) {
    auto missing = typed(Expr::Kind::Unary, ValueType::Integer, map->pos);
    missing->text = "!";
    missing->left = mapCall("map.has", ValueType::Integer, std::move(map), std::move(key));
    return missing;
}

ExprPtr mapEntry(ExprPtr map, ExprPtr key) {
    auto entry = typed(Expr::Kind::Index, map->type.elementType(), map->pos);
    entry->left = std::move(map);
    entry->right = std::move(key);
    return entry;
}

StmtPtr addMissing(const std::string& name, const Type& type, const Expr& key, ExprPtr value) {
    std::vector<StmtPtr> body;
    body.push_back(store(mapEntry(variable(name, type, key.pos), cloneExpr(key)),
                         std::move(value)));
    return when(missingKey(variable(name, type, key.pos), cloneExpr(key)), std::move(body));
}

class TogetherLowering {
public:
    TogetherLowering(Program& program, Diagnostics& diagnostics, bool noteSerialLoops)
        : program_(program), diagnostics_(diagnostics), effects_(program),
          noteSerialLoops_(noteSerialLoops) {}

    void lowerProgram() {
        for (auto& function : program_.functions) lowerStatements(function, function.body);
        for (std::size_t i = 0; i < tasks_.size(); ++i) lowerStatements(tasks_[i], tasks_[i].body);
        for (auto& task : tasks_) program_.functions.push_back(std::move(task));
    }

private:
    static void assignGrowth(std::vector<StmtPtr>& statements) {
        for (auto& statement : statements) {
            Expr* call = statement->expression.get();
            const bool grows = statement->kind == Stmt::Kind::Expression && call &&
                call->kind == Expr::Kind::Call && call->arguments.size() == 2 &&
                (call->text == "array.push" || call->text == "array.concat") &&
                call->arguments[0]->kind == Expr::Kind::Name;
            if (grows) {
                statement->kind = Stmt::Kind::Assign;
                statement->name = call->arguments[0]->text;
            }
            for (auto& branch : statement->branches) assignGrowth(branch.body);
            assignGrowth(statement->elseBody);
            assignGrowth(statement->body);
        }
    }

    void lowerStatements(Function& function, std::vector<StmtPtr>& statements) {
        for (auto& statement : statements) {
            if (statement->kind == Stmt::Kind::For && statement->together) {
                assignGrowth(statement->body);
                LoopPlan plan;
                LoopPlanner planner(program_, effects_, diagnostics_, function, *statement);
                if (planner.plan(plan)) statement = lowerLoop(function, *statement, plan);
                continue;
            }
            for (auto& branch : statement->branches) lowerStatements(function, branch.body);
            lowerStatements(function, statement->elseBody);
            lowerStatements(function, statement->body);
        }
    }

    Record describePart(const Function& function, const LoopPlan& plan, const std::string& id,
                        const SourcePos& pos) const {
        Record part("_kith_part_" + id, pos);
        const auto flag = [&](const std::string& name) {
            part.add(setFlag(name), ValueType::Integer);
        };
        for (const auto& merged : plan.merged)
            part.add(merged.name, variableType(function, merged.name));
        for (const auto& map : plan.maps) part.add(map.name, variableType(function, map.name));
        for (const auto& update : plan.guarded) {
            part.add(update.key, variableType(function, update.key));
            for (const auto& name : update.followers) part.add(name, variableType(function, name));
            flag(update.key);
        }
        for (const auto& last : plan.lastValues) {
            part.add(last.name, variableType(function, last.name));
            if (!last.everyRound) flag(last.name);
        }
        return part;
    }

    void markGuards(const LoopPlan& plan, const Function& function) const {
        for (const auto& update : plan.guarded) {
            const bool text = variableType(function, update.key) == ValueType::String;
            for (Stmt* site : update.sites) {
                Branch& branch = site->branches.front();
                branch.body.push_back(assign(setFlag(update.key), integer(1, site->pos)));
                if (!text) continue;
                auto unset = typed(Expr::Kind::Unary, ValueType::Integer, site->pos);
                unset->text = "!";
                unset->left = counter(setFlag(update.key), site->pos);
                branch.condition = binary("||", std::move(unset), std::move(branch.condition),
                                          ValueType::Integer);
            }
        }
    }

    void addStartValues(Function& task, const LoopPlan& plan, const SourcePos& pos) const {
        const auto start = [&](const std::string& name, ExprPtr value) {
            task.body.push_back(assign(name, std::move(value)));
        };
        const auto flag = [&](const std::string& name) {
            addVariable(task, setFlag(name), ValueType::Integer);
            start(setFlag(name), integer(0, pos));
        };
        for (const auto& merged : plan.merged)
            start(merged.name, neutralValue(merged.merge, variableType(task, merged.name), pos));
        for (const auto& map : plan.maps)
            start(map.name, call("map.new", variableType(task, map.name), pos, {}));
        for (const auto& update : plan.guarded) {
            const Type type = variableType(task, update.key);
            start(update.key, type == ValueType::String
                ? emptyValue(type, pos)
                : extremeValue(type, update.comparison[0] == '>', pos));
            for (const auto& name : update.followers)
                start(name, emptyValue(variableType(task, name), pos));
            flag(update.key);
        }
        for (const auto& last : plan.lastValues) {
            start(last.name, emptyValue(variableType(task, last.name), pos));
            if (!last.everyRound) flag(last.name);
        }
    }

    void prepareMaps(const Function& function, Stmt& loop, const LoopPlan& plan) const {
        std::map<const Stmt*, std::vector<StmtPtr>> additions;
        for (const auto& map : plan.maps) {
            const Type type = variableType(function, map.name);
            const Type stored = type.elementType();
            for (Expr* start : map.starts)
                if (map.kind == MapUpdate::Kind::Combine)
                    *start = std::move(*neutralValue(map.merge, stored, start->pos));
            for (const auto& [site, key] : map.required) {
                auto& added = additions[site];
                added.push_back(evaluate(mapEntry(variable(kMapStart + map.name, type, key->pos),
                                             cloneExpr(*key))));
                added.push_back(addMissing(map.name, type, *key,
                                           neutralValue(map.merge, stored, key->pos)));
            }
        }
        if (!additions.empty()) insertBefore(loop.body, additions);
    }

    void addTask(const Function& function, Stmt& loop, const LoopPlan& plan, const Record& frame,
                 const Record& part, const std::string& name) {
        const SourcePos pos = loop.pos;
        Function task;
        task.name = name;
        task.pos = pos;
        task.returnType = ValueType::Integer;
        task.parameters = {kFrame, kBegin, kEnd, kPart};
        task.parameterTypes = {ValueType::Struct, ValueType::Integer, ValueType::Integer,
                               ValueType::Struct};
        addVariable(task, kFrame, structType(frame.name()));
        addVariable(task, kBegin, ValueType::Integer);
        addVariable(task, kEnd, ValueType::Integer);
        addVariable(task, kPart, structType(part.name()));
        addVariable(task, plan.counter, ValueType::Integer);

        const auto copyVariable = [&](const std::string& used) {
            if (function.slots.count(used)) addVariable(task, used, variableType(function, used));
        };
        visitAllExpressions(loop.body, [&](const Expr& expression) {
            if (expression.kind == Expr::Kind::Name) copyVariable(expression.text);
        });
        visitStatements(loop.body, [&](const Stmt& statement) {
            if (isPlainAssign(statement)) copyVariable(statement.name);
        });

        for (const auto& captured : plan.captured)
            task.body.push_back(assign(captured, frame.field(kFrame, captured, pos)));
        for (const auto& map : plan.maps) {
            if (map.required.empty()) continue;
            const std::string original = kMapStart + map.name;
            addVariable(task, original, variableType(function, map.name));
            task.body.push_back(assign(original, frame.field(kFrame, original, pos)));
        }
        addStartValues(task, plan, pos);

        prepareMaps(function, loop, plan);
        markGuards(plan, function);
        NameSet flagged;
        for (const auto& last : plan.lastValues)
            if (!last.everyRound) flagged.insert(last.name);
        if (!flagged.empty()) markAssignments(loop.body, flagged);
        task.body.push_back(countedLoop(plan.counter, counter(kBegin, pos), counter(kEnd, pos),
                                        std::move(loop.body)));

        const auto save = [&](const std::string& saved) {
            task.body.push_back(store(part.field(kPart, saved, pos),
                                      variable(saved, variableType(task, saved), pos)));
        };
        for (const auto& merged : plan.merged) save(merged.name);
        for (const auto& map : plan.maps) save(map.name);
        for (const auto& update : plan.guarded) {
            save(update.key);
            for (const auto& follower : update.followers) save(follower);
            save(setFlag(update.key));
        }
        for (const auto& last : plan.lastValues) {
            save(last.name);
            if (!last.everyRound) save(setFlag(last.name));
        }

        auto done = std::make_unique<Stmt>();
        done->kind = Stmt::Kind::Return;
        done->pos = pos;
        done->expression = integer(0, pos);
        task.body.push_back(std::move(done));
        tasks_.push_back(std::move(task));
    }

    ExprPtr address(Function& function, const std::string& name, const SourcePos& pos) const {
        if (!function.slots.count(name))
            for (const auto& other : program_.functions)
                if (other.topLevel) addVariable(function, name, variableType(other, name), true);
        return callWith("_kith.address", ValueType::Integer, pos,
                        variable(name, variableType(function, name), pos));
    }

    ExprPtr overlapCheck(Function& function, const LoopPlan& plan, const SourcePos& pos) const {
        ExprPtr result;
        for (const Overlap& overlap : plan.overlaps) {
            ExprPtr first = address(function, overlap.first, pos);
            ExprPtr check;
            if (overlap.kind == Overlap::Kind::Same)
                check = binary("==", std::move(first), address(function, overlap.second, pos),
                               ValueType::Integer);
            else if (overlap.kind == Overlap::Kind::Holds)
                check = callWith("_kith_map_holds", ValueType::Integer, pos, std::move(first),
                                 address(function, overlap.second, pos));
            else if (overlap.kind == Overlap::Kind::Repeats)
                check = callWith("_kith_map_repeats", ValueType::Integer, pos, std::move(first));
            else if (overlap.kind == Overlap::Kind::RowHolds)
                check = callWith("_kith_list_holds", ValueType::Integer, pos, std::move(first),
                                 address(function, overlap.second, pos));
            else if (overlap.kind == Overlap::Kind::RowShares)
                check = callWith("_kith_list_shares", ValueType::Integer, pos, std::move(first),
                                 address(function, overlap.second, pos));
            else
                check = callWith("_kith_list_repeats", ValueType::Integer, pos, std::move(first));
            result = result ? binary("||", std::move(result), std::move(check),
                                     ValueType::Integer)
                            : std::move(check);
        }
        return result;
    }

    static std::string serialReason(const LoopPlan& plan) {
        std::string reasons;
        const auto add = [&](const std::string& text) {
            if (reasons.find(text) == std::string::npos)
                reasons += (reasons.empty() ? "" : "; ") + text;
        };
        for (const Overlap& overlap : plan.overlaps) {
            switch (overlap.kind) {
                case Overlap::Kind::Same:
                    add("'" + overlap.first + "' and '" + overlap.second +
                        "' are the same list or map");
                    break;
                case Overlap::Kind::Holds:
                    add("'" + overlap.second + "' is a value inside '" + overlap.first + "'");
                    break;
                case Overlap::Kind::Repeats:
                    add("'" + overlap.first + "' holds the same value for two keys");
                    break;
                case Overlap::Kind::RowHolds:
                    add("'" + overlap.second + "' is a row of '" + overlap.first + "'");
                    break;
                case Overlap::Kind::RowShares:
                    add("'" + overlap.second + "' shares a row with '" + overlap.first + "'");
                    break;
                case Overlap::Kind::RowRepeats:
                    add("a row of '" + overlap.first + "' appears more than once");
                    break;
            }
        }
        return reasons;
    }

    ExprPtr loopFlags(const LoopPlan& plan, const SourcePos& pos) const {
        ExprPtr wanted = callWith("string.parse_int", ValueType::Integer, pos,
            callWith("env.get", ValueType::String, pos, stringLiteral("KITH_WORKERS", pos)));
        wanted = callWith("math.max", ValueType::Integer, pos, integer(0, pos), std::move(wanted));
        wanted = callWith("math.min", ValueType::Integer, pos, integer(kMostWorkers, pos),
                          std::move(wanted));
        return binary("+", integer((plan.waits ? kWaitingLoop : 0) +
                                   (plan.light ? kLightLoop : 0) +
                                   (noteSerialLoops_ ? kWarnLoop : 0), pos),
                      binary("*", std::move(wanted), integer(kWorkerShift, pos),
                             ValueType::Integer),
                      ValueType::Integer);
    }

    static ExprPtr stringLiteral(const std::string& text, const SourcePos& pos) {
        ExprPtr message = typed(Expr::Kind::String, ValueType::String, pos);
        message->stringParts.push_back({text, nullptr, pos});
        return message;
    }

    StmtPtr serialNote(const LoopPlan& plan, const SourcePos& pos) const {
        const std::string text = "note: the together loop at " + pos.file + ":" +
            std::to_string(pos.line) + " runs serially: " + serialReason(plan);
        ExprPtr message = typed(Expr::Kind::String, ValueType::String, pos);
        message->stringParts.push_back({text, nullptr, pos});
        return evaluate(callWith("output.error", ValueType::Integer, pos, std::move(message)));
    }

    std::vector<StmtPtr> normalLoop(const Stmt& loop, const LoopPlan& plan,
                                    const std::string& limit) const {
        std::vector<StmtPtr> body = cloneStatements(loop.body);
        visitStatements(body, [](const Stmt& statement) {
            const_cast<Stmt&>(statement).together = false;
        });
        std::vector<StmtPtr> result;
        if (noteSerialLoops_) result.push_back(serialNote(plan, loop.pos));
        result.push_back(countedLoop(plan.counter, counter(plan.counter, loop.pos),
                                     counter(limit, loop.pos), std::move(body)));
        return result;
    }

    std::vector<StmtPtr> combineMap(Function& function, const MapUpdate& map, const Record& part,
                                    const std::string& piece, const std::string& id,
                                    const SourcePos& pos) const {
        const Type type = variableType(function, map.name);
        const Type stored = type.elementType();
        const std::string source = "_kith_source_" + id;
        const std::string at = "_kith_entry_" + id;
        const std::string from = "_kith_from_" + id;
        const std::string into = "_kith_into_" + id;
        const std::string size = "_kith_size_" + id;
        for (const std::string& name : {source, at, from, into, size})
            addVariable(function, name, ValueType::Integer);

        const auto read = [&](const std::string& base, std::int64_t offset) {
            return callWith("memory.read", ValueType::Integer, pos,
                binary("+", counter(base, pos), integer(offset, pos), ValueType::Integer));
        };
        const auto write = [&](ExprPtr value) {
            return evaluate(callWith("memory.write", ValueType::Integer, pos, counter(into, pos),
                                mapValueBits(std::move(value), stored)));
        };
        const auto valueAt = [&](const std::string& base, std::int64_t offset) {
            return callWith("_kith.value", stored, pos, read(base, offset));
        };
        const auto address = [&](ExprPtr value) {
            return callWith("int", ValueType::Integer, pos, std::move(value));
        };
        const auto length = [&] {
            return callWith("memory.read", ValueType::Integer, pos,
                            address(variable(map.name, type, pos)));
        };
        const auto oneStep = [](StmtPtr statement) {
            std::vector<StmtPtr> body;
            body.push_back(std::move(statement));
            return body;
        };
        const auto whenNew = [&](StmtPtr statement) {
            return when(binary("!=", length(), counter(size, pos), ValueType::Integer),
                        oneStep(std::move(statement)));
        };

        std::vector<StmtPtr> body;
        body.push_back(assign(size, length()));
        body.push_back(assign(into, callWith("_kith_map_place", ValueType::Integer, pos,
            address(variable(map.name, type, pos)), read(from, 8),
            integer(type.keyType() == ValueType::String ? 1 : 0, pos), read(from, 0))));

        const bool appends = map.merge == Merge::Append;
        const bool startsEmpty = map.startsNeutral || (map.start && map.start->arguments.empty());
        if (map.kind == MapUpdate::Kind::Replace) {
            body.push_back(write(valueAt(from, 16)));
        } else if (map.kind == MapUpdate::Kind::First) {
            body.push_back(whenNew(write(valueAt(from, 16))));
        } else {
            std::vector<StmtPtr> update;
            update.push_back(write(combined(map.merge, stored, valueAt(into, 0),
                                            valueAt(from, 16))));
            if (appends) update.push_back(release(valueAt(from, 16)));
            if (map.merge == Merge::Text && !map.startsNeutral)
                update.push_back(releaseText(valueAt(from, 16)));
            if (appends && startsEmpty) {
                StmtPtr choice = whenNew(write(valueAt(from, 16)));
                choice->elseBody = std::move(update);
                body.push_back(std::move(choice));
            } else {
                if (map.start)
                    body.push_back(whenNew(write(cloneExpr(*map.start))));
                else if (map.startsNeutral)
                    body.push_back(whenNew(write(neutralValue(map.merge, stored, pos))));
                for (auto& step : update) body.push_back(std::move(step));
            }
        }

        std::vector<StmtPtr> entry;
        entry.push_back(assign(from, binary("+", read(source, 8),
            binary("*", counter(at, pos), integer(24, pos), ValueType::Integer),
            ValueType::Integer)));
        entry.push_back(when(binary("!=", read(from, 0), integer(0, pos), ValueType::Integer),
                             std::move(body)));
        std::vector<StmtPtr> result;
        result.push_back(assign(source, address(part.field(piece, map.name, pos))));
        result.push_back(countedLoop(at, integer(0, pos), read(source, 32), std::move(entry)));
        result.push_back(evaluate(callWith("_kith_map_release", ValueType::Integer, pos,
            counter(source, pos),
            integer(type.keyType() == ValueType::String ? 1 : 0, pos))));
        return result;
    }

    std::vector<StmtPtr> combineParts(Function& function, const LoopPlan& plan,
                                      const Record& part, const std::string& piece,
                                      const std::string& id, const SourcePos& pos) const {
        std::vector<StmtPtr> body;
        const auto take = [&](const std::string& name) {
            return assign(name, part.field(piece, name, pos));
        };
        for (const auto& merged : plan.merged) {
            const Type type = variableType(function, merged.name);
            body.push_back(assign(merged.name,
                combined(merged.merge, type, variable(merged.name, type, pos),
                         part.field(piece, merged.name, pos))));
            if (merged.merge == Merge::Append)
                body.push_back(release(part.field(piece, merged.name, pos)));
            if (merged.merge == Merge::Text)
                body.push_back(releaseText(part.field(piece, merged.name, pos)));
        }
        for (std::size_t i = 0; i < plan.maps.size(); ++i)
            for (auto& step : combineMap(function, plan.maps[i], part, piece,
                                         id + "_" + std::to_string(i), pos))
                body.push_back(std::move(step));
        for (const auto& update : plan.guarded) {
            std::vector<StmtPtr> taken;
            taken.push_back(take(update.key));
            for (const auto& follower : update.followers) taken.push_back(take(follower));
            std::vector<StmtPtr> better;
            better.push_back(when(
                binary(update.comparison, part.field(piece, update.key, pos),
                       variable(update.key, variableType(function, update.key), pos),
                       ValueType::Integer),
                std::move(taken)));
            body.push_back(when(part.field(piece, setFlag(update.key), pos), std::move(better)));
        }
        for (const auto& last : plan.lastValues) {
            if (last.everyRound) {
                body.push_back(take(last.name));
                continue;
            }
            std::vector<StmtPtr> taken;
            taken.push_back(take(last.name));
            body.push_back(when(part.field(piece, setFlag(last.name), pos), std::move(taken)));
        }
        return body;
    }

    StmtPtr lowerLoop(Function& function, Stmt& loop, const LoopPlan& plan) {
        const SourcePos pos = loop.pos;
        const std::string id = std::to_string(nextLoop_++);
        const std::string taskName = "_kith_task_" + id;
        const std::string limit = "_kith_limit_" + id;
        const std::string frameName = "_kith_frame_" + id;
        const std::string parts = "_kith_parts_" + id;
        const std::string at = "_kith_at_" + id;
        const std::string piece = "_kith_piece_" + id;

        Record part = describePart(function, plan, id, pos);
        Record frame("_kith_frame_" + id, pos);
        for (const char* field : {"_kith_first", "_kith_limit", "_kith_words", "_kith_flags",
                                  "_kith_place"})
            frame.add(field, ValueType::Integer);
        for (const auto& captured : plan.captured)
            frame.add(captured, variableType(function, captured));
        for (const auto& map : plan.maps)
            if (!map.required.empty())
                frame.add(kMapStart + map.name, variableType(function, map.name));

        const Type frameType = structType(frame.name());
        const Type partType = structType(part.name());
        const Type partsType = listType(partType);
        addVariable(function, limit, ValueType::Integer);
        addVariable(function, frameName, frameType);
        addVariable(function, parts, partsType);
        addVariable(function, at, ValueType::Integer);
        addVariable(function, piece, partType);

        auto block = std::make_unique<Stmt>();
        block->kind = Stmt::Kind::Block;
        block->pos = pos;
        block->body.push_back(assign(plan.counter, std::move(loop.initializer->expression)));
        block->body.push_back(assign(limit, std::move(loop.expression->right)));
        StmtPtr choice;
        if (ExprPtr overlaps = overlapCheck(function, plan, pos))
            choice = when(std::move(overlaps), normalLoop(loop, plan, limit));
        auto& steps = choice ? choice->elseBody : block->body;

        std::vector<ExprPtr> values;
        values.push_back(counter(plan.counter, pos));
        values.push_back(counter(limit, pos));
        values.push_back(integer(part.size(), pos));
        values.push_back(loopFlags(plan, pos));
        values.push_back(noteSerialLoops_
            ? callWith("_kith.address", ValueType::Integer, pos, stringLiteral(
                  pos.file + ":" + std::to_string(pos.line), pos))
            : integer(0, pos));
        for (const auto& captured : plan.captured)
            values.push_back(variable(captured, variableType(function, captured), pos));
        for (const auto& map : plan.maps)
            if (!map.required.empty())
                values.push_back(variable(map.name, variableType(function, map.name), pos));
        steps.push_back(assign(frameName, call(frame.name(), frameType, pos, std::move(values))));

        std::vector<StmtPtr> combine = combineParts(function, plan, part, piece, id, pos);
        addTask(function, loop, plan, frame, part, taskName);

        steps.push_back(assign(parts, callWith("_kith.together", partsType, pos,
            counter(taskName, pos), variable(frameName, frameType, pos))));
        if (!combine.empty()) {
            auto element = typed(Expr::Kind::Index, partType, pos);
            element->left = variable(parts, partsType, pos);
            element->right = counter(at, pos);
            combine.insert(combine.begin(), assign(piece, std::move(element)));
            auto length = typed(Expr::Kind::Member, ValueType::Integer, pos);
            length->text = "length";
            length->left = variable(parts, partsType, pos);
            steps.push_back(countedLoop(at, integer(0, pos), std::move(length),
                                        std::move(combine)));
        }
        steps.push_back(release(variable(parts, partsType, pos)));
        steps.push_back(release(variable(frameName, frameType, pos)));

        std::vector<StmtPtr> finish;
        finish.push_back(assign(plan.counter, counter(limit, pos)));
        steps.push_back(when(binary("<", counter(plan.counter, pos), counter(limit, pos),
                                    ValueType::Integer), std::move(finish)));

        if (choice) block->body.push_back(std::move(choice));
        program_.structs.push_back(frame.finish());
        program_.structs.push_back(part.finish());
        return block;
    }

    Program& program_;
    Diagnostics& diagnostics_;
    EffectTable effects_;
    bool noteSerialLoops_ = false;
    std::deque<Function> tasks_;
    int nextLoop_ = 0;
};
}

void lowerTogetherLoops(Program& program, Diagnostics& diagnostics, bool noteSerialLoops) {
    TogetherLowering(program, diagnostics, noteSerialLoops).lowerProgram();
}
}
