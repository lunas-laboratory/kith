#include "attempt.hpp"
#include "build_ast.hpp"
#include "../frontend/ast_walk.hpp"
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kith {
using namespace build;

namespace {
constexpr const char* kSuffix = "__attempt";
constexpr const char* kFrame = "_kith_frame";

enum Exit : std::int64_t { Finished = 0, Returned = 1, Broke = 2, Continued = 3 };

bool containsCall(const Expr& expression) {
    bool found = false;
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind == Expr::Kind::Call) found = true;
    });
    return found;
}

ExprPtr slotAddress(const std::string& frame, std::size_t index, const SourcePos& pos) {
    ExprPtr base = counter(frame, pos);
    if (index == 0) return base;
    return binary("+", std::move(base), integer(static_cast<std::int64_t>(index) * 8, pos),
                  ValueType::Integer);
}

ExprPtr readSlot(const std::string& frame, std::size_t index, const Type& type,
                 const SourcePos& pos) {
    ExprPtr bits = callWith("memory.read", ValueType::Integer, pos, slotAddress(frame, index, pos));
    if (type == ValueType::Integer) return bits;
    return callWith("_kith.value", type, pos, std::move(bits));
}

StmtPtr writeSlot(const std::string& frame, std::size_t index, ExprPtr value) {
    const SourcePos pos = value->pos;
    ExprPtr bits = value->type == ValueType::Integer
        ? std::move(value)
        : callWith("_kith.bits", ValueType::Integer, pos, std::move(value));
    return evaluate(callWith("memory.write", ValueType::Integer, pos,
                             slotAddress(frame, index, pos), std::move(bits)));
}

StmtPtr returning(ExprPtr value, const SourcePos& pos) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Return;
    statement->pos = pos;
    statement->expression = std::move(value);
    return statement;
}

StmtPtr jump(Stmt::Kind kind, const SourcePos& pos) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = kind;
    statement->pos = pos;
    return statement;
}

StmtPtr block(std::vector<StmtPtr> body, const SourcePos& pos) {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Block;
    statement->pos = pos;
    statement->body = std::move(body);
    return statement;
}

bool isGlobalSlot(const Function& function, const std::string& name) {
    const auto found = function.slots.find(name);
    if (found == function.slots.end()) return false;
    const auto index = static_cast<std::size_t>(found->second);
    return index < function.slotGlobal.size() && function.slotGlobal[index];
}

Type slotType(const Function& function, const std::string& name) {
    const auto index = static_cast<std::size_t>(function.slots.at(name));
    return index < function.slotTypes.size() ? function.slotTypes[index] : Type(ValueType::Integer);
}

Function copyFunction(const Function& original, const std::string& name) {
    Function copy;
    copy.name = name;
    copy.owner = original.owner;
    copy.pos = original.pos;
    copy.parameters = original.parameters;
    copy.defaults = original.defaults;
    copy.parameterTypes = original.parameterTypes;
    copy.returnType = original.returnType;
    copy.body = cloneStatements(original.body);
    copy.slots = original.slots;
    copy.slotNames = original.slotNames;
    copy.slotTypes = original.slotTypes;
    copy.slotGlobal = original.slotGlobal;
    copy.globalDecls = original.globalDecls;
    return copy;
}

struct Exits {
    bool returns = false;
    bool returnsValue = false;
    bool breaks = false;
    bool continues = false;
};

class Outliner {
public:
    explicit Outliner(Program& program) : program_(program) {}

    std::vector<std::string> run() {
        const std::size_t count = program_.functions.size();
        for (std::size_t i = 0; i < count; ++i) {
            Function& function = program_.functions[i];
            lowerList(function, function.body);
        }
        std::vector<std::string> names;
        for (auto& body : bodies_) {
            names.push_back(body.name);
            program_.functions.push_back(std::move(body));
        }
        return names;
    }

private:
    void lowerList(Function& function, std::vector<StmtPtr>& list) {
        std::vector<StmtPtr> result;
        for (auto& statement : list) {
            for (auto& branch : statement->branches) lowerList(function, branch.body);
            lowerList(function, statement->elseBody);
            lowerList(function, statement->body);
            if (statement->kind == Stmt::Kind::If && statement->attempt) {
                for (auto& lowered : lowerAttempt(function, *statement))
                    result.push_back(std::move(lowered));
            } else {
                result.push_back(std::move(statement));
            }
        }
        list = std::move(result);
    }

    std::vector<StmtPtr> exitWith(Exit code, ExprPtr value, std::size_t resultIndex,
                                  const std::vector<std::string>& locals,
                                  const Function& function, const SourcePos& pos) {
        std::vector<StmtPtr> result;
        if (value) result.push_back(writeSlot(kFrame, resultIndex, std::move(value)));
        for (std::size_t i = 0; i < locals.size(); ++i)
            result.push_back(writeSlot(kFrame, i,
                variable(locals[i], slotType(function, locals[i]), pos)));
        result.push_back(returning(integer(code, pos), pos));
        return result;
    }

    void rewriteExits(std::vector<StmtPtr>& list, int depth, Exits& exits,
                      std::size_t resultIndex, const std::vector<std::string>& locals,
                      const Function& function) {
        std::vector<StmtPtr> result;
        for (auto& statement : list) {
            const SourcePos pos = statement->pos;
            if (statement->kind == Stmt::Kind::Return) {
                exits.returns = true;
                if (statement->expression) exits.returnsValue = true;
                for (auto& part : exitWith(Returned, std::move(statement->expression),
                                           resultIndex, locals, function, pos))
                    result.push_back(std::move(part));
                continue;
            }
            if (depth == 0 && (statement->kind == Stmt::Kind::Break ||
                               statement->kind == Stmt::Kind::Continue)) {
                const bool breaks = statement->kind == Stmt::Kind::Break;
                (breaks ? exits.breaks : exits.continues) = true;
                for (auto& part : exitWith(breaks ? Broke : Continued, nullptr, resultIndex,
                                           locals, function, pos))
                    result.push_back(std::move(part));
                continue;
            }
            const bool loop = statement->kind == Stmt::Kind::For ||
                statement->kind == Stmt::Kind::While || statement->kind == Stmt::Kind::Repeat;
            for (auto& branch : statement->branches)
                rewriteExits(branch.body, depth, exits, resultIndex, locals, function);
            rewriteExits(statement->elseBody, depth, exits, resultIndex, locals, function);
            rewriteExits(statement->body, loop ? depth + 1 : depth, exits, resultIndex, locals,
                         function);
            result.push_back(std::move(statement));
        }
        list = std::move(result);
    }

    std::vector<StmtPtr> lowerAttempt(Function& function, Stmt& statement) {
        const SourcePos pos = statement.pos;
        const std::string id = std::to_string(next_++);
        std::vector<StmtPtr> body = std::move(statement.branches.front().body);

        std::vector<std::string> names;
        std::set<std::string> seen;
        const auto note = [&](const std::string& name) {
            if (function.slots.count(name) && seen.insert(name).second) names.push_back(name);
        };
        visitStatements(body, [&](const Stmt& part) {
            if (!part.name.empty()) note(part.name);
        });
        visitAllExpressions(body, [&](const Expr& part) {
            if (part.kind == Expr::Kind::Name) note(part.text);
        });
        std::vector<std::string> locals;
        std::vector<std::string> globals;
        for (const auto& name : names)
            (isGlobalSlot(function, name) ? globals : locals).push_back(name);

        Exits exits;
        const std::size_t resultIndex = locals.size();
        rewriteExits(body, 0, exits, resultIndex, locals, function);

        const Type resultType = function.name == "main" ? Type(ValueType::Integer)
                                                        : function.returnType;
        Function task;
        task.name = "_kith_attempt_" + id;
        task.pos = pos;
        task.parameters = {kFrame};
        task.parameterTypes = {ValueType::Integer};
        task.returnType = ValueType::Integer;
        addVariable(task, kFrame, ValueType::Integer);
        for (const auto& name : locals) addVariable(task, name, slotType(function, name));
        for (const auto& name : globals) addVariable(task, name, slotType(function, name), true);
        for (std::size_t i = 0; i < locals.size(); ++i)
            task.body.push_back(assign(locals[i],
                readSlot(kFrame, i, slotType(function, locals[i]), pos)));
        for (auto& part : body) task.body.push_back(std::move(part));
        for (auto& part : exitWith(Finished, nullptr, resultIndex, locals, function, pos))
            task.body.push_back(std::move(part));

        const std::string frame = "_kith_attempt_frame_" + id;
        const std::string state = "_kith_attempt_state_" + id;
        const std::string result = "_kith_attempt_result_" + id;
        addVariable(function, frame, ValueType::Integer);
        addVariable(function, state, ValueType::Integer);
        const std::size_t words = locals.size() + (exits.returnsValue ? 1 : 0);

        std::vector<StmtPtr> lowered;
        lowered.push_back(assign(frame, words == 0 ? integer(0, pos)
            : callWith("_kith.frame", ValueType::Integer, pos,
                       integer(static_cast<std::int64_t>(words), pos))));
        for (std::size_t i = 0; i < locals.size(); ++i)
            lowered.push_back(writeSlot(frame, i,
                variable(locals[i], slotType(function, locals[i]), pos)));
        lowered.push_back(assign(state, callWith("_kith.attempt", ValueType::Integer, pos,
            variable(task.name, ValueType::Integer, pos), counter(frame, pos))));

        const auto stateIs = [&](const char* op, std::int64_t value) {
            return binary(op, counter(state, pos), integer(value, pos), ValueType::Integer);
        };
        std::vector<StmtPtr> copyBack;
        for (std::size_t i = 0; i < locals.size(); ++i)
            copyBack.push_back(assign(locals[i],
                readSlot(frame, i, slotType(function, locals[i]), pos)));
        if (!copyBack.empty()) lowered.push_back(when(stateIs(">=", 0), std::move(copyBack)));
        if (exits.returnsValue) {
            addVariable(function, result, resultType);
            std::vector<StmtPtr> take;
            take.push_back(assign(result, readSlot(frame, resultIndex, resultType, pos)));
            lowered.push_back(when(stateIs("==", Returned), std::move(take)));
        }
        if (exits.returns) {
            std::vector<StmtPtr> leave;
            leave.push_back(returning(exits.returnsValue ? variable(result, resultType, pos)
                                                         : nullptr, pos));
            lowered.push_back(when(stateIs("==", Returned), std::move(leave)));
        }
        if (exits.breaks) {
            std::vector<StmtPtr> leave;
            leave.push_back(jump(Stmt::Kind::Break, pos));
            lowered.push_back(when(stateIs("==", Broke), std::move(leave)));
        }
        if (exits.continues) {
            std::vector<StmtPtr> leave;
            leave.push_back(jump(Stmt::Kind::Continue, pos));
            lowered.push_back(when(stateIs("==", Continued), std::move(leave)));
        }
        if (!statement.elseBody.empty())
            lowered.push_back(when(stateIs("<", 0), std::move(statement.elseBody)));
        bodies_.push_back(std::move(task));
        return lowered;
    }

    Program& program_;
    std::vector<Function> bodies_;
    int next_ = 0;
};

class Instrumenter {
public:
    explicit Instrumenter(Program& program) : program_(program) {
        for (std::size_t i = 0; i < program_.functions.size(); ++i)
            index_[program_.functions[i].name] = i;
    }

    void instrumentInPlace(const std::vector<std::string>& roots) {
        for (const auto& root : roots) {
            if (!index_.count(root)) continue;
            roots_.insert(root);
            work_.push_back(index_.at(root));
        }
        drain();
    }

    void cloneEvery(bool (*wanted)(const Function&)) {
        std::vector<std::string> names;
        for (const auto& function : program_.functions)
            if (wanted(function)) names.push_back(function.name);
        for (const auto& name : names) cloneOf(name);
        flushPending();
        drain();
    }

private:
    void drain() {
        while (!work_.empty()) {
            const std::size_t at = work_.back();
            work_.pop_back();
            std::vector<StmtPtr> body = std::move(program_.functions[at].body);
            instrumentList(at, body);
            program_.functions[at].body = std::move(body);
            flushPending();
        }
    }

    void flushPending() {
        for (auto& function : pending_) program_.functions.push_back(std::move(function));
        pending_.clear();
    }

    std::string cloneOf(const std::string& name) {
        if (roots_.count(name)) return name;
        const std::string cloneName = name + kSuffix;
        if (index_.count(cloneName)) return cloneName;
        const Function& original = program_.functions[index_.at(name)];
        Function copy = copyFunction(original, cloneName);
        const bool hasBody = !copy.body.empty();
        const std::size_t at = program_.functions.size() + pending_.size();
        index_[cloneName] = at;
        pending_.push_back(std::move(copy));
        if (hasBody) work_.push_back(at);
        return cloneName;
    }

    Function& function(std::size_t at) { return program_.functions[at]; }

    ExprPtr plain(std::size_t at, ExprPtr& value, std::vector<StmtPtr>& before, bool hoist) {
        if (!containsCall(*value) || !hoist) return cloneExpr(*value);
        const std::string name = "_kith_attempt_hold_" + std::to_string(holds_++);
        const Type type = value->type;
        const SourcePos pos = value->pos;
        addVariable(function(at), name, type);
        before.push_back(assign(name, std::move(value)));
        value = variable(name, type, pos);
        return variable(name, type, pos);
    }

    static ExprPtr logWord(ExprPtr address) {
        const SourcePos pos = address->pos;
        return callWith("_kith.attempt_word", ValueType::Integer, pos, std::move(address));
    }

    void instrumentExpr(std::size_t at, ExprPtr& expression, std::vector<StmtPtr>& before,
                        bool hoist) {
        if (!expression) return;
        instrumentExpr(at, expression->left, before, hoist);
        instrumentExpr(at, expression->right, before, hoist);
        for (auto& argument : expression->arguments) instrumentExpr(at, argument, before, hoist);
        for (auto& part : expression->stringParts)
            instrumentExpr(at, part.expression, before, hoist);
        if (expression->kind != Expr::Kind::Call) return;
        std::string& name = expression->text;
        auto& arguments = expression->arguments;
        if (name == "_kith.together" && arguments.size() == 2) {
            arguments[0]->text = cloneOf(arguments[0]->text);
            name = "_kith.together_alone";
            return;
        }
        if ((name == "memory.write" || name == "memory.write8" || name == "memory.write64") &&
            arguments.size() == 2) {
            if (name == "memory.write8") {
                const SourcePos pos = arguments[0]->pos;
                arguments[0] = callWith("_kith.attempt_byte", ValueType::Integer, pos,
                                        std::move(arguments[0]));
            } else {
                arguments[0] = logWord(std::move(arguments[0]));
            }
            return;
        }
        if (name == "memory.copy") { name = "_kith.attempt_copy"; return; }
        if (name == "memory.clear") { name = "_kith.attempt_clear"; return; }
        if (name == "memory.fill") { name = "_kith.attempt_fill"; return; }
        if (name == "memory.write_string") { name = "_kith.attempt_write_string"; return; }
        if (name == "write" && arguments.size() == 3 &&
            arguments[0]->type == ValueType::Array) {
            ExprPtr list = plain(at, arguments[0], before, hoist);
            const SourcePos pos = arguments[1]->pos;
            arguments[1] = callWith("_kith.attempt_slot", ValueType::Integer, pos,
                                    std::move(list), std::move(arguments[1]));
            return;
        }
        if ((name == "array.push" || name == "array.pop" || name == "array.concat") &&
            !arguments.empty() && arguments[0]->type == ValueType::Array) {
            const Type type = arguments[0]->type;
            const SourcePos pos = arguments[0]->pos;
            ExprPtr extra = integer(name == "array.push" ? 1 : 0, pos);
            if (name == "array.concat" && arguments.size() >= 2) {
                if (containsCall(*arguments[1]) && !hoist) {
                    extra = integer(-1, pos);
                } else {
                    auto length = typed(Expr::Kind::Member, ValueType::Integer, pos);
                    length->text = "length";
                    length->left = plain(at, arguments[1], before, hoist);
                    extra = std::move(length);
                }
            }
            arguments[0] = callWith("_kith.attempt_list", type, pos, std::move(arguments[0]),
                                    std::move(extra));
            return;
        }
        if (name != "main" && index_.count(name)) name = cloneOf(name);
    }

    void instrumentStatement(std::size_t at, Stmt& statement, std::vector<StmtPtr>& before) {
        for (auto& branch : statement.branches) {
            instrumentExpr(at, branch.condition, before, &branch == &statement.branches.front());
            instrumentList(at, branch.body);
        }
        instrumentList(at, statement.elseBody);
        instrumentList(at, statement.body);
        instrumentNested(at, statement.initializer);
        instrumentNested(at, statement.step);
        const bool loop = statement.kind == Stmt::Kind::For ||
            statement.kind == Stmt::Kind::While || statement.kind == Stmt::Kind::Repeat;
        instrumentExpr(at, statement.expression, before,
                       !loop || statement.kind == Stmt::Kind::Repeat);
        if (statement.kind != Stmt::Kind::Assign) return;
        if (statement.target) {
            Expr& target = *statement.target;
            instrumentExpr(at, target.right, before, true);
            instrumentExpr(at, target.left, before, true);
            if (target.kind == Expr::Kind::Index && target.left &&
                target.left->type == ValueType::Array) {
                ExprPtr list = plain(at, target.left, before, true);
                const SourcePos pos = target.right->pos;
                target.right = callWith("_kith.attempt_slot", ValueType::Integer, pos,
                                        std::move(list), std::move(target.right));
            } else if (target.kind == Expr::Kind::Member && target.left &&
                       target.left->type == ValueType::Struct && target.fieldIndex >= 0) {
                ExprPtr owner = plain(at, target.left, before, true);
                const SourcePos pos = target.pos;
                ExprPtr address = binary("+",
                    callWith("_kith.address", ValueType::Integer, pos, std::move(owner)),
                    integer(static_cast<std::int64_t>(target.fieldIndex) * 8, pos),
                    ValueType::Integer);
                before.push_back(evaluate(logWord(std::move(address))));
            }
            return;
        }
        if (isGlobalSlot(function(at), statement.name)) {
            const SourcePos pos = statement.pos;
            const Type type = slotType(function(at), statement.name);
            before.push_back(evaluate(logWord(callWith("_kith.global", ValueType::Integer, pos,
                variable(statement.name, type, pos)))));
        }
    }

    void instrumentNested(std::size_t at, StmtPtr& statement) {
        if (!statement) return;
        std::vector<StmtPtr> before;
        instrumentStatement(at, *statement, before);
        if (before.empty()) return;
        const SourcePos pos = statement->pos;
        before.push_back(std::move(statement));
        statement = block(std::move(before), pos);
    }

    void instrumentList(std::size_t at, std::vector<StmtPtr>& list) {
        std::vector<StmtPtr> result;
        for (auto& statement : list) {
            std::vector<StmtPtr> before;
            instrumentStatement(at, *statement, before);
            for (auto& part : before) result.push_back(std::move(part));
            result.push_back(std::move(statement));
        }
        list = std::move(result);
    }

    Program& program_;
    std::unordered_map<std::string, std::size_t> index_;
    std::unordered_set<std::string> roots_;
    std::vector<std::size_t> work_;
    std::vector<Function> pending_;
    int holds_ = 0;
};

bool isLibraryBody(const Function& function) {
    return isPrecompiledName(function.name) && !function.body.empty() &&
        function.name.find(kSuffix) == std::string::npos;
}
}

bool usesAttempt(const Program& program) {
    bool found = false;
    for (const auto& function : program.functions)
        visitStatements(function.body, [&](const Stmt& statement) {
            if (statement.attempt) found = true;
        });
    return found;
}

void lowerAttempts(Program& program) {
    if (!usesAttempt(program)) return;
    const std::vector<std::string> bodies = Outliner(program).run();
    Instrumenter(program).instrumentInPlace(bodies);
}

void addAttemptLibrary(Program& program) {
    Instrumenter(program).cloneEvery(isLibraryBody);
}
}
