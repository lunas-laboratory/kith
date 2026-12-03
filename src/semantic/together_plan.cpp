#include "together_plan.hpp"
#include "../frontend/ast_walk.hpp"
#include "type_rules.hpp"

namespace kith {
namespace {
const char* const kCombineHint =
    "The rounds run at the same time. These forms can be combined safely: total += value, "
    "best = math.max(best, value), list = array.push(list, value), "
    "or if value > best { best = value }. Otherwise remove together.";

bool isName(const Expr& expression, const std::string& name) {
    return expression.kind == Expr::Kind::Name && expression.text == name;
}

const Expr* leftmostOperand(const Expr& expression, const char* first, const char* second) {
    const Expr* current = &expression;
    while (current->kind == Expr::Kind::Binary && current->left &&
           (current->text == first || current->text == second))
        current = current->left.get();
    return current == &expression ? nullptr : current;
}

std::string mirrored(const std::string& comparison) {
    if (comparison == "<") return ">";
    if (comparison == "<=") return ">=";
    if (comparison == ">") return "<";
    if (comparison == ">=") return "<=";
    return {};
}

bool startsWith(const std::string& text, const char* prefix) {
    return text.rfind(prefix, 0) == 0;
}

std::string described(const Expr* container) {
    if (!container) return "a shared list or struct";
    if (container->kind == Expr::Kind::Name && !isSyntheticName(container->text))
        return "'" + container->text + "'";
    return "a shared list or struct";
}
}

Type variableType(const Function& function, const std::string& name) {
    const auto found = function.slots.find(name);
    return found == function.slots.end()
        ? Type(ValueType::Integer) : function.slotTypes[static_cast<std::size_t>(found->second)];
}

LoopPlanner::LoopPlanner(const Program& program, const EffectTable& effects,
                         Diagnostics& diagnostics, const Function& function, Stmt& loop)
    : program_(program), effects_(effects), diagnostics_(diagnostics), function_(function),
      loop_(loop) {}

bool LoopPlanner::plan(LoopPlan& result) {
    plan_.counter = loop_.initializer->name;
    collectUsage();
    checkHeader();
    checkJumps(loop_.body, 0);
    findGuardedUpdates();
    findMergedVariables();
    findMapUpdates();
    findPrivateVariables();
    checkCalls();
    checkContentChanges();
    findOverlaps();
    findCaptured();
    if (failed_) return false;
    result = std::move(plan_);
    return true;
}

void LoopPlanner::fail(const SourcePos& pos, const char* code, std::string message,
                       std::string hint) {
    failed_ = true;
    diagnostics_.error(pos, code, std::move(message), std::move(hint));
}

bool LoopPlanner::isVariable(const std::string& name) const {
    return function_.slots.count(name) != 0;
}

void LoopPlanner::collectUsage() {
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Name && isVariable(expression.text))
            ++usage_[expression.text].reads;
    });
    visitStatements(loop_.body, [&](const Stmt& statement) {
        if (!isPlainAssign(statement)) return;
        Usage& usage = usage_[statement.name];
        if (usage.writes++ == 0) usage.firstWrite = statement.pos;
    });
}

void LoopPlanner::checkHeader() {
    const Expr& first = *loop_.initializer->expression;
    const Expr& limit = *loop_.expression->right;
    if (first.type != ValueType::Integer || limit.type != ValueType::Integer)
        fail(loop_.pos, "K265", "A together loop needs whole numbers for its start and end.",
             "Convert them first, for example for i = 0 to int(limit) together.");

    const auto counter = usage_.find(plan_.counter);
    if (counter != usage_.end() && counter->second.writes > 0)
        fail(counter->second.firstWrite, "K266",
             "The loop variable '" + plan_.counter + "' cannot be changed inside a together loop.",
             "Use a new variable, for example next = " + plan_.counter + " + 1.");

    visitExpressions(limit, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Name) return;
        const auto used = usage_.find(expression.text);
        if (used == usage_.end() || used->second.writes == 0) return;
        fail(expression.pos, "K260",
             "'" + expression.text + "' decides how many rounds run, but the loop changes it.",
             "Store the number of rounds in its own variable before the loop.");
    });
}

void LoopPlanner::checkJumps(const std::vector<StmtPtr>& statements, int depth) {
    for (const auto& statement : statements) {
        if (statement->kind == Stmt::Kind::Return)
            fail(statement->pos, "K261", "return cannot be used inside a together loop.",
                 "Store the result in a variable and return it after the loop.");
        if (statement->kind == Stmt::Kind::Break && depth == 0)
            fail(statement->pos, "K261",
                 "break cannot stop a together loop, because later rounds may already be running.",
                 "Use continue to skip one round, or remove together. To stop early, run the loop "
                 "without together, or test each round's condition with an if and continue.");
        if (statement->kind == Stmt::Kind::Continue && depth == 0) skipsRounds_ = true;
        const bool loops = statement->kind == Stmt::Kind::For ||
            statement->kind == Stmt::Kind::While || statement->kind == Stmt::Kind::Repeat;
        if (loops) plan_.light = false;
        for (const auto& branch : statement->branches) checkJumps(branch.body, depth);
        checkJumps(statement->elseBody, depth);
        checkJumps(statement->body, loops ? depth + 1 : depth);
    }
}

bool LoopPlanner::repeatable(const Expr& expression) const {
    bool result = true;
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind != Expr::Kind::Call) return;
        const bool constructor = part.type == ValueType::Struct && !effects_.function(part.text);
        if (!constructor && part.text != "int" && part.text != "float" &&
            !startsWith(part.text, "math.") && !startsWith(part.text, "string."))
            result = false;
    });
    return result;
}

bool LoopPlanner::matchGuard(Stmt& statement, GuardedUpdate& update) const {
    if (statement.kind != Stmt::Kind::If || statement.branches.size() != 1 ||
        !statement.elseBody.empty())
        return false;
    const Expr& condition = *statement.branches.front().condition;
    if (condition.kind != Expr::Kind::Binary || mirrored(condition.text).empty()) return false;

    const auto& body = statement.branches.front().body;
    for (const auto& assignment : body)
        if (!isPlainAssign(*assignment) || !repeatable(*assignment->expression)) return false;

    for (const bool keyOnRight : {true, false}) {
        const Expr& key = keyOnRight ? *condition.right : *condition.left;
        const Expr& value = keyOnRight ? *condition.left : *condition.right;
        if (key.kind != Expr::Kind::Name || !isVariable(key.text)) continue;
        update.followers.clear();
        int updates = 0;
        bool distinct = true;
        for (const auto& assignment : body) {
            if (assignment->name == key.text) {
                if (!sameExpression(*assignment->expression, value)) distinct = false;
                ++updates;
            } else if (!update.followers.insert(assignment->name).second) {
                distinct = false;
            }
        }
        if (updates != 1 || !distinct) continue;
        update.key = key.text;
        update.comparison = keyOnRight ? condition.text : mirrored(condition.text);
        update.sites = {&statement};
        return true;
    }
    return false;
}

void LoopPlanner::findGuardedUpdates() {
    std::map<std::string, GuardedUpdate> found;
    NameSet mixed;
    visitStatements(loop_.body, [&](const Stmt& statement) {
        GuardedUpdate update;
        if (!matchGuard(const_cast<Stmt&>(statement), update)) return;
        const auto known = found.find(update.key);
        if (known == found.end()) {
            found.emplace(update.key, std::move(update));
            return;
        }
        if (known->second.comparison != update.comparison ||
            known->second.followers != update.followers)
            mixed.insert(update.key);
        known->second.sites.push_back(update.sites.front());
    });

    for (auto& [key, update] : found) {
        const int sites = static_cast<int>(update.sites.size());
        const Usage& usage = usage_[key];
        const ValueType type = variableType(function_, key);
        bool valid = !mixed.count(key) && usage.reads == sites && usage.writes == sites &&
            (type == ValueType::Integer || type == ValueType::Float || type == ValueType::String);
        for (const auto& follower : update.followers) {
            const Usage& follows = usage_[follower];
            valid = valid && follows.reads == 0 && follows.writes == sites &&
                !combined_.count(follower);
        }
        if (!valid || combined_.count(key)) continue;
        combined_.insert(key);
        combined_.insert(update.followers.begin(), update.followers.end());
        plan_.guarded.push_back(std::move(update));
    }
}

bool LoopPlanner::matchMerge(const Expr& value, ValueType type, const IsOld& isOld,
                             Merge& merge) const {
    if (value.kind == Expr::Kind::Call && value.arguments.size() == 2) {
        const bool first = isOld(*value.arguments[0]);
        const bool second = !first && isOld(*value.arguments[1]);
        if (type == ValueType::Array && first && value.text == "array.push") {
            merge = Merge::Append;
            return true;
        }
        if (type == ValueType::Array && first && value.text == "array.concat") {
            merge = Merge::Append;
            return true;
        }
        if (type == ValueType::String && first && value.text == "string.concat") {
            merge = Merge::Text;
            return true;
        }
        if ((first || second) && (value.text == "math.max" || value.text == "math.min")) {
            merge = value.text == "math.max" ? Merge::Max : Merge::Min;
            return true;
        }
        return false;
    }

    if (value.kind != Expr::Kind::Binary || !isNumber(type)) return false;
    struct Form {
        const char* first;
        const char* second;
        Merge merge;
    };
    static const Form forms[] = {
        {"+", "-", Merge::Sum}, {"*", "*", Merge::Product}, {"&", "&", Merge::BitAnd},
        {"|", "|", Merge::BitOr}, {"^", "^", Merge::BitXor}
    };
    for (const Form& form : forms) {
        if (value.text != form.first && value.text != form.second) continue;
        const Expr* leftmost = leftmostOperand(value, form.first, form.second);
        const bool onLeft = leftmost && isOld(*leftmost);
        if (!onLeft && !(value.text == form.first && isOld(*value.right))) return false;
        merge = form.merge;
        return true;
    }
    return false;
}

void LoopPlanner::findMergedVariables() {
    struct Sites {
        Merge merge = Merge::Sum;
        int count = 0;
        bool mixed = false;
        std::vector<const Expr*> reads;
    };
    std::map<std::string, Sites> found;
    visitStatements(loop_.body, [&](const Stmt& statement) {
        Merge merge = Merge::Sum;
        const auto isOld = [&](const Expr& part) { return isName(part, statement.name); };
        if (!isPlainAssign(statement) || combined_.count(statement.name) ||
            !matchMerge(*statement.expression, variableType(function_, statement.name), isOld,
                        merge))
            return;
        Sites& sites = found[statement.name];
        if (sites.count++ == 0) sites.merge = merge;
        else if (sites.merge != merge) sites.mixed = true;
        visitExpressions(*statement.expression, [&](const Expr& expression) {
            if (isName(expression, statement.name)) sites.reads.push_back(&expression);
        });
    });

    for (const auto& [name, sites] : found) {
        const Usage& usage = usage_[name];
        if (sites.mixed || usage.writes != sites.count) continue;
        combined_.insert(name);
        plan_.merged.push_back({name, sites.merge});
        if (usage.reads == sites.count) continue;
        const std::set<const Expr*> combining(sites.reads.begin(), sites.reads.end());
        const bool selfDependent = combining.size() != static_cast<std::size_t>(sites.count);
        visitAllExpressions(loop_.body, [&](const Expr& expression) {
            if (!isName(expression, name) ||
                (combining.count(&expression) && !selfDependent) ||
                !reported_.insert(name).second)
                return;
            fail(expression.pos, "K260",
                 "'" + name + "' is still being built by the other rounds, so it cannot be read here.",
                 "Read " + name + " after the loop, or remove together.");
        });
    }
}

bool LoopPlanner::usedOutside(const std::string& name) const {
    if (isGlobalVariable(function_, name)) return true;
    int reads = 0;
    visitAllExpressions(function_.body, [&](const Expr& expression) {
        if (isName(expression, name)) ++reads;
    });
    const auto inside = usage_.find(name);
    return reads > (inside == usage_.end() ? 0 : inside->second.reads);
}

void LoopPlanner::findPrivateVariables() {
    for (const auto& [name, usage] : usage_)
        if (usage.writes > 0 && !combined_.count(name) && name != plan_.counter)
            private_.insert(name);

    NameSet ready;
    readyStatements(loop_.body, ready);
    for (const auto& name : private_)
        if (usedOutside(name))
            plan_.lastValues.push_back({name, !skipsRounds_ && ready.count(name) != 0});
}

void LoopPlanner::reportDependency(const Expr& read) {
    if (!reported_.insert(read.text).second) return;
    fail(read.pos, "K260",
         "'" + read.text + "' still holds a value from an earlier round here, so the rounds "
             "cannot run at the same time.",
         kCombineHint);
}

void LoopPlanner::readyExpression(const Expr& expression, const NameSet& ready) {
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind == Expr::Kind::Name && private_.count(part.text) && !ready.count(part.text)) {
            reportDependency(part);
        }
    });
}

void LoopPlanner::readyStatements(const std::vector<StmtPtr>& statements, NameSet& ready) {
    for (const auto& statement : statements) readyStatement(*statement, ready);
}

void LoopPlanner::readyStatement(const Stmt& statement, NameSet& ready) {
    switch (statement.kind) {
        case Stmt::Kind::If: {
            std::vector<NameSet> exits;
            for (const auto& branch : statement.branches) {
                readyExpression(*branch.condition, ready);
                exits.push_back(ready);
                readyStatements(branch.body, exits.back());
            }
            exits.push_back(ready);
            readyStatements(statement.elseBody, exits.back());
            NameSet merged;
            for (const auto& name : exits.front()) {
                bool everywhere = true;
                for (const auto& exit : exits) everywhere = everywhere && exit.count(name) != 0;
                if (everywhere) merged.insert(name);
            }
            ready = std::move(merged);
            return;
        }
        case Stmt::Kind::For: {
            if (statement.initializer) readyStatement(*statement.initializer, ready);
            if (statement.expression) readyExpression(*statement.expression, ready);
            NameSet inside = ready;
            readyStatements(statement.body, inside);
            if (!statement.step) return;
            NameSet afterBody = ready;
            readyStatement(*statement.step, afterBody);
            if (isPlainAssign(*statement.step) && private_.count(statement.step->name) &&
                !ready.count(statement.step->name) && reported_.insert(statement.step->name).second)
                fail(statement.step->pos, "K260",
                     "'" + statement.step->name + "' needs a value before this loop starts counting.",
                     "Give it a start value, for example for " + statement.step->name + " = 0; ...");
            return;
        }
        case Stmt::Kind::While:
        case Stmt::Kind::Repeat: {
            readyExpression(*statement.expression, ready);
            NameSet inside = ready;
            readyStatements(statement.body, inside);
            return;
        }
        default:
            break;
    }
    if (statement.target) readyExpression(*statement.target, ready);
    if (statement.expression) readyExpression(*statement.expression, ready);
    readyStatements(statement.body, ready);
    if (isPlainAssign(statement)) ready.insert(statement.name);
}

void LoopPlanner::checkCalls() {
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Call) return;
        const Effects* callee = effects_.effects(expression.text);
        if (!callee) {
            const std::string blocked = effects_.blockedBuiltin(expression);
            if (!blocked.empty())
                fail(expression.pos, "K264", blocked + " cannot be used inside a together loop.",
                     "It only makes sense one at a time; call it before or after the loop.");
            plan_.waits = plan_.waits || effects_.waitingBuiltin(expression);
            if (!startsWith(expression.text, "math.") && expression.text != "int" &&
                expression.text != "float")
                plan_.light = false;
            return;
        }
        plan_.light = false;
        plan_.waits = plan_.waits || callee->waits;
        if (!callee->blocked.empty())
            fail(expression.pos, "K264",
                 "'" + expression.text + "' uses " + callee->blocked +
                     ", which cannot be used inside a together loop.",
                 "Call " + expression.text + " before or after the loop.");
        if (!callee->writesGlobals.empty()) {
            const std::string& name = *callee->writesGlobals.begin();
            fail(expression.pos, "K263",
                 "'" + expression.text + "' changes the top-level variable '" + name +
                     "', and several rounds would do that at the same time.",
                 "Return the value instead and combine it in the loop, for example " + name +
                     " += " + expression.text + "(...).");
        }
        for (const auto& name : callee->readsGlobals) {
            const auto used = usage_.find(name);
            const bool changing = name == plan_.counter ||
                (used != usage_.end() && used->second.writes > 0);
            if (!isGlobalVariable(function_, name) || callee->writesGlobals.count(name) ||
                !changing)
                continue;
            fail(expression.pos, "K263",
                 "'" + expression.text + "' reads the top-level variable '" + name +
                     "', which this loop is changing.",
                 "Use a different variable in the loop, or pass the value to " +
                     expression.text + " as a parameter.");
        }
    });
}

void LoopPlanner::checkContentChanges() {
    RootScope scope;
    scope.function = &function_;
    for (const auto& name : private_) scope.names[name] = {};
    for (const auto& variable : plan_.merged) scope.names[variable.name] = {};
    for (const auto& map : collectedMaps_) scope.names[map] = {};
    std::set<const Expr*> collected;
    for (const auto& site : mapSites_) collected.insert(site.old);
    effects_.settleRoots(scope, loop_.body);

    for (const auto& change : effects_.contentChanges(scope, loop_.body)) {
        if (change.roots.none() || collected.count(change.container)) continue;
        const Expr* target = change.assignment ? change.assignment->target.get() : change.place;
        const bool ownSlot = target && target->kind == Expr::Kind::Index &&
            change.container->type == ValueType::Array &&
            change.container->kind == Expr::Kind::Name && !private_.count(change.container->text) &&
            !combined_.count(change.container->text);
        const std::string row = ownSlot ? std::string() : ownRow(change);
        if (ownSlot) {
            slotLists_.insert(change.container->text);
        } else if (!row.empty()) {
            slotLists_.insert(row);
            rowLists_.insert(row);
        } else if (!change.through.empty()) {
            fail(change.pos, "K262",
                 "'" + change.through + "' changes the contents of " + described(change.container) +
                     ", and several rounds would do that at the same time.",
                 "Give each round its own copy, or return the new value and combine it in the loop.");
        } else {
            fail(change.pos, "K262",
                 "Several rounds would change " + described(change.container) + " at the same time.",
                 "Each round may only change its own slot, such as list[i] = value or "
                 "grid[i][x] = value with the loop's counter i. To collect results, write "
                 "list = array.push(list, value). For a list of lists of lists, build the "
                 "inner lists inside the round and store them with cubes[i] = layer.");
        }
    }
    for (const auto& list : slotLists_) checkSlotAccess(list);
}

bool LoopPlanner::unchanging(const Expr& expression) const {
    bool result = true;
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind == Expr::Kind::Call || part.kind == Expr::Kind::Index) result = false;
        if (part.kind != Expr::Kind::Name) return;
        const auto used = usage_.find(part.text);
        if (part.text == plan_.counter || (used != usage_.end() && used->second.writes > 0))
            result = false;
    });
    return result;
}

bool LoopPlanner::countsBelow(const std::string& name, const Expr& width,
                              const std::vector<const Stmt*>& loops) const {
    for (const Stmt* loop : loops) {
        const bool counts = loop->initializer && isPlainAssign(*loop->initializer) &&
            loop->initializer->name == name &&
            loop->initializer->expression->kind == Expr::Kind::Integer &&
            loop->initializer->expression->integer >= 0 && loop->expression &&
            loop->expression->kind == Expr::Kind::Binary && loop->expression->text == "<" &&
            isName(*loop->expression->left, name) &&
            sameExpression(*loop->expression->right, width) && loop->step &&
            isPlainAssign(*loop->step) && loop->step->name == name &&
            loop->step->expression->kind == Expr::Kind::Binary &&
            loop->step->expression->text == "+" && isName(*loop->step->expression->left, name) &&
            loop->step->expression->right->kind == Expr::Kind::Integer &&
            loop->step->expression->right->integer > 0;
        if (!counts) continue;
        bool changed = false;
        visitStatements(loop->body, [&](const Stmt& statement) {
            changed = changed || (isPlainAssign(statement) && statement.name == name);
        });
        return !changed;
    }
    return false;
}

bool LoopPlanner::sameShape(const SlotShape& a, const SlotShape& b) {
    const auto same = [](const Expr* left, const Expr* right) {
        return left && right ? sameExpression(*left, *right) : left == right;
    };
    return same(a.shift, b.shift) && a.backwards == b.backwards && same(a.width, b.width);
}

bool LoopPlanner::slotShape(const Expr& index, const std::vector<const Stmt*>& loops,
                            SlotShape& shape) const {
    if (isName(index, plan_.counter)) return true;

    const auto rowWidth = [&](const Expr& part) -> const Expr* {
        if (part.kind != Expr::Kind::Binary || part.text != "*") return nullptr;
        if (isName(*part.left, plan_.counter) && unchanging(*part.right)) return part.right.get();
        if (isName(*part.right, plan_.counter) && unchanging(*part.left)) return part.left.get();
        return nullptr;
    };
    if (const Expr* width = rowWidth(index)) {
        shape.width = width;
        return width->kind == Expr::Kind::Integer && width->integer > 0;
    }
    if (index.kind != Expr::Kind::Binary || (index.text != "+" && index.text != "-")) return false;

    if (isName(*index.left, plan_.counter) && unchanging(*index.right)) {
        shape.shift = index.right.get();
        shape.backwards = index.text == "-";
        return true;
    }
    if (index.text != "+") return false;
    if (isName(*index.right, plan_.counter) && unchanging(*index.left)) {
        shape.shift = index.left.get();
        return true;
    }
    for (const bool rowFirst : {true, false}) {
        const Expr* width = rowWidth(rowFirst ? *index.left : *index.right);
        if (!width) continue;
        const Expr& column = rowFirst ? *index.right : *index.left;
        shape.width = width;
        if (column.kind == Expr::Kind::Integer)
            return width->kind == Expr::Kind::Integer && column.integer >= 0 &&
                column.integer < width->integer;
        return column.kind == Expr::Kind::Name && countsBelow(column.text, *width, loops);
    }
    return false;
}

void LoopPlanner::checkSlotAccess(const std::string& list) {
    slotShapeKnown_ = false;
    std::vector<const Stmt*> loops;
    checkSlotStatements(list, loop_.body, loops);
    checkCalleeReads(list);
}

void LoopPlanner::checkCalleeReads(const std::string& name) {
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Call) return;
        const Effects* callee = effects_.effects(expression.text);
        if (callee && callee->readsGlobals.count(name) && isGlobalVariable(function_, name) &&
            reported_.insert(name).second)
            fail(expression.pos, "K263",
                 "'" + expression.text + "' reads '" + name + "' while this loop is filling it.",
                 "Fill a different list or map, or pass the values " + expression.text +
                     " needs as parameters.");
    });
}

void LoopPlanner::checkSlotStatements(const std::string& list,
                                      const std::vector<StmtPtr>& statements,
                                      std::vector<const Stmt*>& loops) {
    for (const auto& statement : statements) {
        const bool counted = statement->kind == Stmt::Kind::For;
        if (statement->initializer && statement->initializer->expression)
            checkSlotExpression(list, *statement->initializer->expression, loops);
        if (statement->initializer && statement->initializer->target)
            checkSlotExpression(list, *statement->initializer->target, loops);
        if (counted && statement->expression)
            checkSlotExpression(list, *statement->expression, loops);
        if (counted) loops.push_back(statement.get());
        if (statement->target) checkSlotExpression(list, *statement->target, loops);
        if (!counted && statement->expression)
            checkSlotExpression(list, *statement->expression, loops);
        for (const auto& branch : statement->branches) {
            checkSlotExpression(list, *branch.condition, loops);
            checkSlotStatements(list, branch.body, loops);
        }
        checkSlotStatements(list, statement->elseBody, loops);
        checkSlotStatements(list, statement->body, loops);
        if (counted) loops.pop_back();
        if (statement->step && statement->step->expression)
            checkSlotExpression(list, *statement->step->expression, loops);
        if (statement->step && statement->step->target)
            checkSlotExpression(list, *statement->step->target, loops);
    }
}

void LoopPlanner::checkSlotExpression(const std::string& list, const Expr& expression,
                                      const std::vector<const Stmt*>& loops) {
    if (expression.kind == Expr::Kind::Member && expression.text == "length" &&
        isName(*expression.left, list))
        return;
    if (expression.kind == Expr::Kind::Index && isName(*expression.left, list)) {
        SlotShape shape;
        bool valid = slotShape(*expression.right, loops, shape);
        if (valid && slotShapeKnown_) valid = sameShape(shape, slotShape_);
        if (valid) {
            slotShape_ = shape;
            slotShapeKnown_ = true;
            checkSlotExpression(list, *expression.right, loops);
        } else if (reported_.insert(list).second) {
            fail(expression.left->pos, "K262",
                 "This slot of '" + list + "' may belong to another round that runs at the same time.",
                 "Use the same slot pattern everywhere, such as " + list + "[i] or " + list +
                     "[row * width + column] with for column = 0 to width. To look at "
                     "neighbours, read from a second list.");
        }
        return;
    }
    if (isName(expression, list)) {
        if (reported_.insert(list).second)
            fail(expression.pos, "K262",
                 "'" + list + "' is being filled by several rounds, so it cannot be used as a whole here.",
                 "Use only this round's slot, or use the whole list after the loop.");
        return;
    }
    if (expression.left) checkSlotExpression(list, *expression.left, loops);
    if (expression.right) checkSlotExpression(list, *expression.right, loops);
    for (const auto& argument : expression.arguments) checkSlotExpression(list, *argument, loops);
    for (const auto& part : expression.stringParts)
        if (part.expression) checkSlotExpression(list, *part.expression, loops);
}

bool LoopPlanner::mayHold(const Type& type, const Type& wanted, NameSet& seen) const {
    const auto found = [&](const Type& part) {
        return (part == wanted && sameContents(part, wanted)) || mayHold(part, wanted, seen);
    };
    if (type == ValueType::Array || type == ValueType::Map) return found(type.elementType());
    if (type != ValueType::Struct || !seen.insert(type.structName).second) return false;
    for (const auto& definition : program_.structs) {
        if (definition.name != type.structName) continue;
        for (const Type& field : definition.fieldTypes)
            if (found(field)) return true;
    }
    return false;
}

std::string LoopPlanner::ownRow(const ContentChange& change) const {
    if (!change.through.empty() || !change.container) return {};
    const Expr& container = *change.container;
    if (container.kind != Expr::Kind::Index || !container.left ||
        container.left->kind != Expr::Kind::Name || !isContainer(container.type.kind))
        return {};
    const std::string& list = container.left->text;
    if (container.left->type != ValueType::Array || !isVariable(list) || private_.count(list) ||
        combined_.count(list))
        return {};
    return list;
}

void LoopPlanner::checkRows(const std::string& list) {
    const Type type = variableType(function_, list);
    const Type row = type.elementType();
    plan_.overlaps.push_back({Overlap::Kind::RowRepeats, list, {}});
    NameSet others;
    for (const auto& [other, usage] : usage_)
        if (usage.writes == 0) others.insert(other);
    const auto check = [&](const Function& source, const std::string& other) {
        if (other == list || startsWith(other, kMapStart)) return;
        const Type known = variableType(source, other);
        NameSet seen;
        if (known == row && sameContents(known, row)) {
            plan_.overlaps.push_back({Overlap::Kind::RowHolds, list, other});
        } else if (known == type && sameContents(known, type)) {
            plan_.overlaps.push_back({Overlap::Kind::RowShares, list, other});
        } else if (mayHold(known, row, seen) && reported_.insert(other).second) {
            fail(loop_.pos, "K262",
                 "'" + other + "' holds data that could also be a row of '" + list +
                     "', which this loop is changing.",
                 "Store the parts you need in plain variables before the loop.");
        }
    };
    for (const auto& other : others) check(function_, other);
    const Function* script = nullptr;
    for (const auto& function : program_.functions)
        if (function.topLevel) script = &function;
    if (!script) return;
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Call) return;
        const Effects* callee = effects_.effects(expression.text);
        if (!callee) return;
        for (const auto& other : callee->readsGlobals)
            if (others.insert(other).second) check(*script, other);
    });
}

void LoopPlanner::findOverlaps() {
    for (const auto& list : rowLists_) checkRows(list);
    for (const auto& list : slotLists_)
        checkOverlap(list, variableType(function_, list), Overlap::Kind::Same);
    for (const auto& variable : plan_.merged)
        if (variable.merge == Merge::Append)
            checkOverlap(variable.name, variableType(function_, variable.name),
                         Overlap::Kind::Same);
    for (const auto& map : plan_.maps) {
        const Type type = variableType(function_, map.name);
        checkOverlap(map.name, type, Overlap::Kind::Same);
        if (map.kind != MapUpdate::Kind::Combine || map.merge != Merge::Append) continue;
        plan_.overlaps.push_back({Overlap::Kind::Repeats, map.name, {}});
        checkOverlap(map.name, type.elementType(), Overlap::Kind::Holds);
    }
}

void LoopPlanner::checkOverlap(const std::string& name, const Type& type, Overlap::Kind kind) {
    NameSet others;
    for (const auto& [other, usage] : usage_)
        if (usage.writes == 0) others.insert(other);
    for (const auto& variable : plan_.merged)
        if (variable.merge == Merge::Append) others.insert(variable.name);

    const auto check = [&](const Function& source, const std::string& other) {
        if (other == name || startsWith(other, kMapStart)) return;
        const Type known = variableType(source, other);
        NameSet seen;
        if (mayHold(known, type, seen)) {
            if (reported_.insert(other).second)
                fail(loop_.pos, "K262",
                     "'" + other + "' holds lists or maps that could also be part of '" + name +
                         "', which this loop is filling.",
                     "Store the parts you need in plain variables before the loop.");
        } else if (known == type && sameContents(known, type)) {
            plan_.overlaps.push_back({kind, name, other});
        }
    };
    for (const auto& other : others) check(function_, other);

    const Function* script = nullptr;
    for (const auto& function : program_.functions)
        if (function.topLevel) script = &function;
    if (!script) return;
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (expression.kind != Expr::Kind::Call) return;
        const Effects* callee = effects_.effects(expression.text);
        if (!callee) return;
        for (const auto& other : callee->readsGlobals)
            if (others.insert(other).second) check(*script, other);
    });
}

void LoopPlanner::findCaptured() {
    for (const auto& [name, usage] : usage_)
        if (usage.reads > 0 && usage.writes == 0 && name != plan_.counter &&
            !collectedMaps_.count(name))
            plan_.captured.push_back(name);
}
}
