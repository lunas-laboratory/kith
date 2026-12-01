#include "together.hpp"
#include "../frontend/ast_walk.hpp"
#include "together_plan.hpp"
#include <deque>
#include <limits>

namespace kith {
namespace {
const char* const kFrame = "_kith_frame";
const char* const kBegin = "_kith_begin";
const char* const kEnd = "_kith_end";
const char* const kPart = "_kith_part";

constexpr std::int64_t kWaitingLoop = 1;
constexpr std::int64_t kOneAtATime = 2;
constexpr std::int64_t kLightLoop = 4;

VariableInfo infoOf(ValueType type, std::string structName = {}) {
    return {type, ValueType::Unknown, std::move(structName)};
}

ExprPtr typed(Expr::Kind kind, const VariableInfo& info, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->kind = kind;
    expression->pos = pos;
    expression->type = info.type;
    expression->elementType = info.elementType;
    expression->structName = info.structName;
    return expression;
}

ExprPtr variable(const std::string& name, const VariableInfo& info, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Name, info, pos);
    expression->text = name;
    return expression;
}

ExprPtr counter(const std::string& name, const SourcePos& pos) {
    return variable(name, infoOf(ValueType::Integer), pos);
}

ExprPtr integer(std::int64_t value, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Integer, infoOf(ValueType::Integer), pos);
    expression->integer = value;
    return expression;
}

ExprPtr decimal(double value, const SourcePos& pos) {
    auto expression = typed(Expr::Kind::Float, infoOf(ValueType::Float), pos);
    expression->floating = value;
    return expression;
}

ExprPtr binary(const std::string& op, ExprPtr left, ExprPtr right, ValueType type) {
    auto expression = typed(Expr::Kind::Binary, infoOf(type), left->pos);
    expression->text = op;
    expression->left = std::move(left);
    expression->right = std::move(right);
    return expression;
}

ExprPtr call(const std::string& name, const VariableInfo& info, const SourcePos& pos,
             std::vector<ExprPtr> arguments) {
    auto expression = typed(Expr::Kind::Call, info, pos);
    expression->text = name;
    expression->arguments = std::move(arguments);
    return expression;
}

template <typename... Arguments>
ExprPtr callWith(const std::string& name, const VariableInfo& info, const SourcePos& pos,
                 Arguments... arguments) {
    std::vector<ExprPtr> list;
    (list.push_back(std::move(arguments)), ...);
    return call(name, info, pos, std::move(list));
}

StmtPtr assign(const std::string& name, ExprPtr value) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Assign;
    statement->pos = value->pos;
    statement->name = name;
    statement->expression = std::move(value);
    return statement;
}

StmtPtr store(ExprPtr target, ExprPtr value) {
    auto statement = assign({}, std::move(value));
    statement->target = std::move(target);
    return statement;
}

StmtPtr run(ExprPtr expression) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = expression->pos;
    statement->expression = std::move(expression);
    return statement;
}

StmtPtr release(ExprPtr block) {
    const SourcePos pos = block->pos;
    return run(callWith("memory.free", infoOf(ValueType::Integer), pos, std::move(block)));
}

StmtPtr when(ExprPtr condition, std::vector<StmtPtr> body) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::If;
    statement->pos = condition->pos;
    Branch branch;
    branch.condition = std::move(condition);
    branch.body = std::move(body);
    statement->branches.push_back(std::move(branch));
    return statement;
}

StmtPtr countedLoop(const std::string& name, ExprPtr first, ExprPtr limit,
                    std::vector<StmtPtr> body) {
    const SourcePos pos = first->pos;
    auto loop = std::make_unique<Stmt>();
    loop->kind = Stmt::Kind::For;
    loop->pos = pos;
    loop->initializer = assign(name, std::move(first));
    loop->expression = binary("<", counter(name, pos), std::move(limit), ValueType::Integer);
    loop->step = assign(name,
        binary("+", counter(name, pos), integer(1, pos), ValueType::Integer));
    loop->body = std::move(body);
    return loop;
}

ExprPtr emptyValue(const VariableInfo& info, const SourcePos& pos) {
    if (info.type == ValueType::Float) return decimal(0.0, pos);
    return integer(0, pos);
}

ExprPtr extremeValue(const VariableInfo& info, bool lowest, const SourcePos& pos) {
    if (info.type == ValueType::Float) {
        const double infinity = std::numeric_limits<double>::infinity();
        return decimal(lowest ? -infinity : infinity, pos);
    }
    return integer(lowest ? std::numeric_limits<std::int64_t>::min()
                          : std::numeric_limits<std::int64_t>::max(), pos);
}

ExprPtr neutralValue(Merge merge, const VariableInfo& info, const SourcePos& pos) {
    const bool fraction = info.type == ValueType::Float;
    switch (merge) {
        case Merge::Product: return fraction ? decimal(1.0, pos) : integer(1, pos);
        case Merge::BitAnd: return integer(-1, pos);
        case Merge::Max: return extremeValue(info, true, pos);
        case Merge::Min: return extremeValue(info, false, pos);
        case Merge::Append: return typed(Expr::Kind::ArrayLiteral, info, pos);
        case Merge::Text: {
            auto text = typed(Expr::Kind::String, info, pos);
            text->stringParts.push_back({"", nullptr, pos});
            return text;
        }
        default: return fraction ? decimal(0.0, pos) : integer(0, pos);
    }
}

ExprPtr combined(Merge merge, const VariableInfo& info, ExprPtr whole, ExprPtr part) {
    const SourcePos pos = whole->pos;
    const auto operation = [&](const char* op) {
        return binary(op, std::move(whole), std::move(part), info.type);
    };
    const auto function = [&](const char* name) {
        return callWith(name, info, pos, std::move(whole), std::move(part));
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

void addVariable(Function& function, const std::string& name, const VariableInfo& info,
                 bool global = false) {
    if (function.slots.count(name)) return;
    function.slots.emplace(name, static_cast<int>(function.slotNames.size()));
    function.slotNames.push_back(name);
    function.slotTypes.push_back(info.type);
    function.slotElementTypes.push_back(info.elementType);
    function.slotStructNames.push_back(info.structName);
    function.slotGlobal.push_back(global);
}

class Record {
public:
    Record(std::string name, const SourcePos& pos) {
        definition_.name = std::move(name);
        definition_.pos = pos;
    }

    const std::string& name() const { return definition_.name; }
    std::int64_t size() const { return static_cast<std::int64_t>(definition_.fields.size()); }

    void add(const std::string& field, const VariableInfo& info) {
        definition_.fields.push_back(field);
        definition_.fieldTypes.push_back(info.type);
        details_.push_back(info);
    }

    ExprPtr field(const std::string& owner, const std::string& name, const SourcePos& pos) const {
        for (std::size_t i = 0; i < definition_.fields.size(); ++i) {
            if (definition_.fields[i] != name) continue;
            auto member = typed(Expr::Kind::Member, details_[i], pos);
            member->text = name;
            member->fieldIndex = static_cast<int>(i);
            member->left = variable(owner, infoOf(ValueType::Struct, definition_.name), pos);
            return member;
        }
        return integer(0, pos);
    }

    StructDef finish() { return std::move(definition_); }

private:
    StructDef definition_;
    std::vector<VariableInfo> details_;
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

class TogetherLowering {
public:
    TogetherLowering(Program& program, Diagnostics& diagnostics)
        : program_(program), diagnostics_(diagnostics), effects_(program) {}

    void run() {
        for (auto& function : program_.functions) lowerStatements(function, function.body);
        for (std::size_t i = 0; i < tasks_.size(); ++i) lowerStatements(tasks_[i], tasks_[i].body);
        for (auto& task : tasks_) program_.functions.push_back(std::move(task));
    }

private:
    void lowerStatements(Function& function, std::vector<StmtPtr>& statements) {
        for (auto& statement : statements) {
            if (statement->kind == Stmt::Kind::For && statement->together) {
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
            part.add(setFlag(name), infoOf(ValueType::Integer));
        };
        for (const auto& merged : plan.merged)
            part.add(merged.name, variableInfo(function, merged.name));
        for (const auto& update : plan.guarded) {
            part.add(update.key, variableInfo(function, update.key));
            for (const auto& name : update.followers) part.add(name, variableInfo(function, name));
            flag(update.key);
        }
        for (const auto& last : plan.lastValues) {
            part.add(last.name, variableInfo(function, last.name));
            if (!last.everyRound) flag(last.name);
        }
        return part;
    }

    void markGuards(const LoopPlan& plan, const Function& function) const {
        for (const auto& update : plan.guarded) {
            const bool text = variableInfo(function, update.key).type == ValueType::String;
            for (Stmt* site : update.sites) {
                Branch& branch = site->branches.front();
                branch.body.push_back(assign(setFlag(update.key), integer(1, site->pos)));
                if (!text) continue;
                auto unset = typed(Expr::Kind::Unary, infoOf(ValueType::Integer), site->pos);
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
            addVariable(task, setFlag(name), infoOf(ValueType::Integer));
            start(setFlag(name), integer(0, pos));
        };
        for (const auto& merged : plan.merged)
            start(merged.name, neutralValue(merged.merge, variableInfo(task, merged.name), pos));
        for (const auto& update : plan.guarded) {
            const VariableInfo info = variableInfo(task, update.key);
            start(update.key, info.type == ValueType::String
                ? emptyValue(info, pos)
                : extremeValue(info, update.comparison[0] == '>', pos));
            for (const auto& name : update.followers)
                start(name, emptyValue(variableInfo(task, name), pos));
            flag(update.key);
        }
        for (const auto& last : plan.lastValues) {
            start(last.name, emptyValue(variableInfo(task, last.name), pos));
            if (!last.everyRound) flag(last.name);
        }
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
        addVariable(task, kFrame, infoOf(ValueType::Struct, frame.name()));
        addVariable(task, kBegin, infoOf(ValueType::Integer));
        addVariable(task, kEnd, infoOf(ValueType::Integer));
        addVariable(task, kPart, infoOf(ValueType::Struct, part.name()));
        addVariable(task, plan.counter, infoOf(ValueType::Integer));

        const auto copyVariable = [&](const std::string& used) {
            if (function.slots.count(used)) addVariable(task, used, variableInfo(function, used));
        };
        visitAllExpressions(loop.body, [&](const Expr& expression) {
            if (expression.kind == Expr::Kind::Name) copyVariable(expression.text);
        });
        visitStatements(loop.body, [&](const Stmt& statement) {
            if (isPlainAssign(statement)) copyVariable(statement.name);
        });

        for (const auto& captured : plan.captured)
            task.body.push_back(assign(captured, frame.field(kFrame, captured, pos)));
        addStartValues(task, plan, pos);

        markGuards(plan, function);
        NameSet flagged;
        for (const auto& last : plan.lastValues)
            if (!last.everyRound) flagged.insert(last.name);
        if (!flagged.empty()) markAssignments(loop.body, flagged);
        task.body.push_back(countedLoop(plan.counter, counter(kBegin, pos), counter(kEnd, pos),
                                        std::move(loop.body)));

        const auto save = [&](const std::string& saved) {
            task.body.push_back(store(part.field(kPart, saved, pos),
                                      variable(saved, variableInfo(task, saved), pos)));
        };
        for (const auto& merged : plan.merged) save(merged.name);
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

    ExprPtr loopFlags(Function& function, const LoopPlan& plan, const SourcePos& pos) const {
        ExprPtr flags = integer((plan.waits ? kWaitingLoop : 0) + (plan.light ? kLightLoop : 0), pos);
        const auto address = [&](const std::string& name) {
            if (!function.slots.count(name))
                for (const auto& other : program_.functions)
                    if (other.topLevel) addVariable(function, name, variableInfo(other, name), true);
            return callWith("int", infoOf(ValueType::Integer), pos,
                            variable(name, variableInfo(function, name), pos));
        };
        for (const auto& [list, other] : plan.mustDiffer) {
            ExprPtr same = binary("==", address(list), address(other), ValueType::Integer);
            flags = binary("|", std::move(flags),
                binary("*", std::move(same), integer(kOneAtATime, pos), ValueType::Integer),
                ValueType::Integer);
        }
        return flags;
    }

    std::vector<StmtPtr> combineParts(const Function& function, const LoopPlan& plan,
                                      const Record& part, const std::string& piece,
                                      const SourcePos& pos) const {
        std::vector<StmtPtr> body;
        const auto take = [&](const std::string& name) {
            return assign(name, part.field(piece, name, pos));
        };
        for (const auto& merged : plan.merged) {
            const VariableInfo info = variableInfo(function, merged.name);
            body.push_back(assign(merged.name,
                combined(merged.merge, info, variable(merged.name, info, pos),
                         part.field(piece, merged.name, pos))));
            if (merged.merge == Merge::Append)
                body.push_back(release(part.field(piece, merged.name, pos)));
        }
        for (const auto& update : plan.guarded) {
            std::vector<StmtPtr> taken;
            taken.push_back(take(update.key));
            for (const auto& follower : update.followers) taken.push_back(take(follower));
            std::vector<StmtPtr> better;
            better.push_back(when(
                binary(update.comparison, part.field(piece, update.key, pos),
                       variable(update.key, variableInfo(function, update.key), pos),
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
        for (const char* field : {"_kith_first", "_kith_limit", "_kith_words", "_kith_flags"})
            frame.add(field, infoOf(ValueType::Integer));
        for (const auto& captured : plan.captured)
            frame.add(captured, variableInfo(function, captured));

        const VariableInfo frameInfo = infoOf(ValueType::Struct, frame.name());
        const VariableInfo partInfo = infoOf(ValueType::Struct, part.name());
        const VariableInfo partsInfo{ValueType::Array, ValueType::Struct, part.name()};
        addVariable(function, limit, infoOf(ValueType::Integer));
        addVariable(function, frameName, frameInfo);
        addVariable(function, parts, partsInfo);
        addVariable(function, at, infoOf(ValueType::Integer));
        addVariable(function, piece, partInfo);

        auto block = std::make_unique<Stmt>();
        block->kind = Stmt::Kind::Block;
        block->pos = pos;
        auto& steps = block->body;
        steps.push_back(assign(plan.counter, std::move(loop.initializer->expression)));
        steps.push_back(assign(limit, std::move(loop.expression->right)));

        std::vector<ExprPtr> values;
        values.push_back(counter(plan.counter, pos));
        values.push_back(counter(limit, pos));
        values.push_back(integer(part.size(), pos));
        values.push_back(loopFlags(function, plan, pos));
        for (const auto& captured : plan.captured)
            values.push_back(variable(captured, variableInfo(function, captured), pos));
        steps.push_back(assign(frameName, call(frame.name(), frameInfo, pos, std::move(values))));

        std::vector<StmtPtr> combine = combineParts(function, plan, part, piece, pos);
        addTask(function, loop, plan, frame, part, taskName);

        steps.push_back(assign(parts, callWith("_kith.together", partsInfo, pos,
            counter(taskName, pos), variable(frameName, frameInfo, pos))));
        if (!combine.empty()) {
            auto element = typed(Expr::Kind::Index, partInfo, pos);
            element->left = variable(parts, partsInfo, pos);
            element->right = counter(at, pos);
            combine.insert(combine.begin(), assign(piece, std::move(element)));
            auto length = typed(Expr::Kind::Member, infoOf(ValueType::Integer), pos);
            length->text = "length";
            length->left = variable(parts, partsInfo, pos);
            steps.push_back(countedLoop(at, integer(0, pos), std::move(length),
                                        std::move(combine)));
        }
        steps.push_back(release(variable(parts, partsInfo, pos)));
        steps.push_back(release(variable(frameName, frameInfo, pos)));

        std::vector<StmtPtr> finish;
        finish.push_back(assign(plan.counter, counter(limit, pos)));
        steps.push_back(when(binary("<", counter(plan.counter, pos), counter(limit, pos),
                                    ValueType::Integer), std::move(finish)));

        program_.structs.push_back(frame.finish());
        program_.structs.push_back(part.finish());
        return block;
    }

    Program& program_;
    Diagnostics& diagnostics_;
    EffectTable effects_;
    std::deque<Function> tasks_;
    int nextLoop_ = 0;
};
}

void lowerTogetherLoops(Program& program, Diagnostics& diagnostics) {
    TogetherLowering(program, diagnostics).run();
}
}
