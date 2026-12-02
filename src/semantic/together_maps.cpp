#include "together_plan.hpp"
#include "../frontend/ast_walk.hpp"
#include "type_rules.hpp"
#include <algorithm>

namespace kith {
namespace {
const char* const kMapHint =
    "Change the map in one of these ways in every round: map[key] = value, "
    "map[key] = map.get(key, 0) + value, array.push(map[key], value), or "
    "if !map.has(key) { map[key] = value }. Otherwise remove together.";

bool isName(const Expr& expression, const std::string& name) {
    return expression.kind == Expr::Kind::Name && expression.text == name;
}

bool isEntry(const Expr& expression, const std::string& map, const Expr& key) {
    return expression.kind == Expr::Kind::Index && isName(*expression.left, map) &&
        sameExpression(*expression.right, key);
}

bool isLookup(const Expr& expression, const std::string& map, const Expr& key) {
    return expression.kind == Expr::Kind::Call && expression.text == "map.get" &&
        expression.arguments.size() == 3 && isName(*expression.arguments[0], map) &&
        sameExpression(*expression.arguments[1], key);
}

const Expr* presenceCheck(const Expr& condition, bool& missing) {
    missing = condition.kind == Expr::Kind::Unary && condition.text == "!";
    const Expr& call = missing ? *condition.left : condition;
    const bool checks = call.kind == Expr::Kind::Call && call.text == "map.has" &&
        call.arguments.size() == 2 && call.arguments[0]->kind == Expr::Kind::Name;
    return checks ? &call : nullptr;
}

const Expr* addedValue(const Expr& value, const Expr* old) {
    if (value.kind == Expr::Kind::Call && value.arguments.size() == 2 &&
        value.text != "array.concat")
        return value.arguments[value.arguments[0].get() == old ? 1 : 0].get();
    if (value.kind != Expr::Kind::Binary || value.text == "-") return nullptr;
    if (value.left.get() == old) return value.right.get();
    return value.right.get() == old ? value.left.get() : nullptr;
}

bool cannotFail(const Expr& expression) {
    bool result = true;
    visitExpressions(expression, [&](const Expr& part) {
        const bool missingKey = part.kind == Expr::Kind::Index &&
            part.left->type == ValueType::Map;
        const bool division = part.kind == Expr::Kind::Binary &&
            part.type != ValueType::Float && (part.text == "/" || part.text == "%");
        if (missingKey || division) result = false;
    });
    return result;
}

template <typename Visit>
void visitNames(const Stmt& statement, const std::string& name, Visit&& visit) {
    visitStatement(statement, [&](const Stmt& part) {
        visitOwnExpressions(part, [&](const Expr& expression) {
            if (isName(expression, name)) visit(expression);
        });
    });
}
}

bool LoopPlanner::isSharedMap(const Expr& expression) const {
    if (expression.kind != Expr::Kind::Name || !isVariable(expression.text) ||
        variableType(function_, expression.text) != ValueType::Map)
        return false;
    const auto used = usage_.find(expression.text);
    return used != usage_.end() && used->second.writes == 0;
}

bool LoopPlanner::matchMapMerge(const Expr& value, MapSite& site) const {
    const ValueType stored = variableType(function_, site.name).elementType();
    const auto isOld = [&](const Expr& part) {
        if (!isEntry(part, site.name, *site.key) && !isLookup(part, site.name, *site.key))
            return false;
        site.old = &part;
        return true;
    };
    if (!repeatable(*site.key) || !matchMerge(value, stored, isOld, site.merge)) return false;
    if (site.old->kind == Expr::Kind::Call) site.start = site.old->arguments[2].get();
    site.kind = MapSite::Kind::Update;
    return true;
}

bool LoopPlanner::matchMapPut(const Stmt& statement, MapSite& site) const {
    if (statement.kind != Stmt::Kind::Assign || !statement.target ||
        statement.target->kind != Expr::Kind::Index || !isSharedMap(*statement.target->left))
        return false;
    site.name = statement.target->left->text;
    site.key = statement.target->right.get();
    site.mentions = 1;
    bool readsMap = false;
    visitExpressions(*statement.expression, [&](const Expr& expression) {
        readsMap = readsMap || isName(expression, site.name);
    });
    if (!readsMap) return true;
    site.mentions = 2;
    return matchMapMerge(*statement.expression, site);
}

bool LoopPlanner::matchMapGrowth(const Stmt& statement, MapSite& site) const {
    if (statement.kind != Stmt::Kind::Expression ||
        statement.expression->kind != Expr::Kind::Call || statement.expression->arguments.empty())
        return false;
    const Expr& entry = *statement.expression->arguments.front();
    if (entry.kind != Expr::Kind::Index || !isSharedMap(*entry.left)) return false;
    site.name = entry.left->text;
    site.key = entry.right.get();
    site.mentions = 1;
    return matchMapMerge(*statement.expression, site) && site.merge == Merge::Append;
}

bool LoopPlanner::matchMapEnsure(const Stmt& statement, MapSite& site) const {
    if (statement.branches.size() != 1 || !statement.elseBody.empty() ||
        statement.branches.front().body.size() != 1)
        return false;
    bool missing = false;
    const Expr* check = presenceCheck(*statement.branches.front().condition, missing);
    const Stmt& put = *statement.branches.front().body.front();
    if (!check || !missing || !matchMapPut(put, site) || site.kind != MapSite::Kind::Replace ||
        !isLookupKey(*check, site))
        return false;
    site.kind = MapSite::Kind::Ensure;
    site.start = put.expression.get();
    site.mentions = 2;
    return true;
}

bool LoopPlanner::matchMapChoice(const Stmt& statement, MapSite& site) const {
    if (statement.branches.size() != 1 || statement.elseBody.size() != 1 ||
        statement.branches.front().body.size() != 1)
        return false;
    bool missing = false;
    const Expr* check = presenceCheck(*statement.branches.front().condition, missing);
    const Stmt& first = *statement.branches.front().body.front();
    const Stmt& second = *statement.elseBody.front();
    const Stmt& update = missing ? second : first;
    MapSite created;
    if (!check || (!matchMapPut(update, site) && !matchMapGrowth(update, site)) ||
        site.kind != MapSite::Kind::Update || site.start || !isLookupKey(*check, site) ||
        !matchMapPut(missing ? first : second, created) ||
        created.kind != MapSite::Kind::Replace || !isLookupKey(*check, created))
        return false;
    const Expr* added = addedValue(*update.expression, site.old);
    const Expr* initial = (missing ? first : second).expression.get();
    if (added && site.merge == Merge::Append) {
        if (initial->kind != Expr::Kind::ArrayLiteral || initial->arguments.size() != 1)
            return false;
        initial = initial->arguments.front().get();
    }
    if (!added || !sameExpression(*added, *initial)) return false;
    site.startsNeutral = true;
    site.mentions += 2;
    return true;
}

bool LoopPlanner::isLookupKey(const Expr& check, const MapSite& site) const {
    return isName(*check.arguments[0], site.name) && repeatable(*site.key) &&
        sameExpression(*check.arguments[1], *site.key);
}

bool LoopPlanner::matchMapSite(Stmt& statement, MapSite& site) const {
    const bool choice = statement.kind == Stmt::Kind::If;
    MapSite found;
    bool matched = choice ? matchMapEnsure(statement, found) : matchMapPut(statement, found);
    if (!matched) {
        found = MapSite();
        matched = choice ? matchMapChoice(statement, found) : matchMapGrowth(statement, found);
    }
    if (!matched) return false;
    int mentions = 0;
    visitNames(statement, found.name, [&](const Expr&) { ++mentions; });
    if (mentions != found.mentions) return false;
    site = found;
    site.statement = &statement;
    return true;
}

bool LoopPlanner::mayChange(const Expr& key, const Stmt& statement) const {
    NameSet names;
    bool readsContents = false;
    visitExpressions(key, [&](const Expr& part) {
        if (part.kind == Expr::Kind::Name) names.insert(part.text);
        readsContents = readsContents || part.kind == Expr::Kind::Index ||
            part.kind == Expr::Kind::Member;
    });
    const auto changesContents = [&](const Expr& call) {
        if (call.kind != Expr::Kind::Call) return false;
        if (const Effects* callee = effects_.effects(call.text)) return callee->changes.any();
        const bool changes = call.text == "array.push" || call.text == "array.concat" ||
            call.text == "array.pop" || call.text == "write" || call.text == "map.remove" ||
            call.text == "array.insert" || call.text == "array.sort" ||
            call.text == "array.reverse";
        return changes && !(call.arguments.front()->kind == Expr::Kind::Index &&
                            isSharedMap(*call.arguments.front()->left));
    };
    bool changed = false;
    visitStatement(statement, [&](const Stmt& part) {
        if (isPlainAssign(part) && names.count(part.name)) changed = true;
        if (!readsContents) return;
        if (part.target && part.target->left && !isSharedMap(*part.target->left)) changed = true;
        visitOwnExpressions(part, [&](const Expr& expression) {
            changed = changed || changesContents(expression);
        });
    });
    return changed;
}

void LoopPlanner::scanMapSites(const std::vector<StmtPtr>& statements,
                               std::vector<const MapSite*> ensured) {
    for (const auto& statement : statements) {
        std::erase_if(ensured, [&](const MapSite* site) {
            return mayChange(*site->key, *statement);
        });
        MapSite site;
        if (!matchMapSite(*statement, site)) {
            for (const auto& branch : statement->branches) scanMapSites(branch.body, ensured);
            scanMapSites(statement->elseBody, ensured);
            scanMapSites(statement->body, ensured);
            continue;
        }
        site.ensured = std::any_of(ensured.begin(), ensured.end(), [&](const MapSite* earlier) {
            return earlier->name == site.name && sameExpression(*earlier->key, *site.key);
        });
        mapSites_.push_back(site);
        if (site.kind == MapSite::Kind::Ensure) ensured.push_back(&mapSites_.back());
    }
}

bool LoopPlanner::steadyStart(const Expr& start, Merge merge) const {
    if (!cannotFail(start)) return false;
    if (merge != Merge::Append) return !isContainer(start.type) && unchanging(start);
    return start.kind == Expr::Kind::ArrayLiteral &&
        std::all_of(start.arguments.begin(), start.arguments.end(), [&](const ExprPtr& item) {
            return !isContainer(item->type) && unchanging(*item);
        });
}

bool LoopPlanner::settleCombined(const std::vector<MapSite*>& sites, MapUpdate& update) const {
    bool started = false;
    bool unstarted = false;
    bool merged = false;
    for (const MapSite* site : sites) {
        if (site->kind == MapSite::Kind::Replace) return false;
        started = started || site->start || site->startsNeutral;
        if (site->kind == MapSite::Kind::Ensure) continue;
        if (merged && site->merge != update.merge) return false;
        update.merge = site->merge;
        merged = true;
        unstarted = unstarted || !(site->start || site->startsNeutral || site->ensured);
    }
    if (started && unstarted) return false;
    for (MapSite* site : sites) {
        if (unstarted) update.required.push_back({site->statement, site->key});
        update.startsNeutral = update.startsNeutral || site->startsNeutral;
        if (!site->start) continue;
        if (!steadyStart(*site->start, update.merge) ||
            (update.start && !sameExpression(*update.start, *site->start)))
            return false;
        if (!update.start) update.start = cloneExpr(*site->start);
        update.starts.push_back(site->start);
    }
    return !(update.start && update.startsNeutral);
}

bool LoopPlanner::settleMap(const std::vector<MapSite*>& sites, MapUpdate& update) const {
    const auto all = [&](MapSite::Kind kind) {
        return std::all_of(sites.begin(), sites.end(),
                           [&](const MapSite* site) { return site->kind == kind; });
    };
    if (all(MapSite::Kind::Replace)) return true;
    if (all(MapSite::Kind::Ensure)) {
        update.kind = MapUpdate::Kind::First;
        return std::all_of(sites.begin(), sites.end(), [&](const MapSite* site) {
            return repeatable(*site->start) && cannotFail(*site->start);
        });
    }
    update.kind = MapUpdate::Kind::Combine;
    return settleCombined(sites, update);
}

void LoopPlanner::checkMapReads(const std::string& map, const std::vector<MapSite*>& sites) {
    std::set<const Expr*> known;
    for (const MapSite* site : sites)
        visitNames(*site->statement, map, [&](const Expr& name) { known.insert(&name); });
    visitAllExpressions(loop_.body, [&](const Expr& expression) {
        if (!isName(expression, map) || known.count(&expression) || !reported_.insert(map).second)
            return;
        fail(expression.pos, "K260",
             "'" + map + "' is still being built by the other rounds, so it cannot be used here.",
             kMapHint);
    });
    visitExpressions(*loop_.expression->right, [&](const Expr& expression) {
        if (isName(expression, map))
            fail(expression.pos, "K260",
                 "'" + map + "' decides how many rounds run, but the loop changes it.",
                 "Store the number of rounds in its own variable before the loop.");
    });
    checkCalleeReads(map);
}

void LoopPlanner::findMapUpdates() {
    scanMapSites(loop_.body, {});
    std::map<std::string, std::vector<MapSite*>> found;
    for (MapSite& site : mapSites_) found[site.name].push_back(&site);
    for (const auto& [name, sites] : found) {
        collectedMaps_.insert(name);
        checkMapReads(name, sites);
        MapUpdate update;
        update.name = name;
        if (settleMap(sites, update)) {
            plan_.maps.push_back(std::move(update));
        } else if (reported_.insert(name).second) {
            fail(sites.front()->statement->pos, "K262",
                 "The rounds change '" + name + "' in ways that cannot be combined.", kMapHint);
        }
    }
}
}
