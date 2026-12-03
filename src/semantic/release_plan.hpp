#pragma once

#include "effects.hpp"
#include "liveness.hpp"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace kith {
enum class Release { None, Shallow, Deep };

struct Ownership {
    bool value = false;
    bool contents = false;

    bool all() const { return value && contents; }
    bool operator==(const Ownership&) const = default;
};

struct OwnedVariable {
    Type type;
    std::size_t own = 0;
    std::size_t inside = 0;
    Roots values;
    bool owns = true;
    bool contents = true;
    bool always = true;
    bool ever = false;

    bool released() const { return owns && ever; }
    bool needsFlag() const { return released() && !always; }
};

struct ReleasePlan {
    std::map<std::string, OwnedVariable> variables;
    std::map<const Stmt*, Release> assignments;
    std::map<const Stmt*, Release> replaced;
    std::map<const Stmt*, bool> takesOwnership;
    std::map<const Expr*, Release> temporaries;
    std::map<const Stmt*, NameSet> moves;
    std::map<const Stmt*, std::map<std::string, Release>> returns;
    std::map<std::string, Release> end;
    Ownership result{true, true};
};

using ResultOwnership = std::map<std::string, Ownership>;

struct PlanBasis {
    RootScope scope;
    Liveness liveness;
    std::map<std::string, OwnedVariable> variables;
};

PlanBasis preparePlan(const EffectTable& effects, const Function& function);

bool livesInMemory(const Type& type);
bool makesNewValue(const Program& program, const Expr& expression);

class ReleasePlanner {
public:
    ReleasePlanner(const Program& program, const EffectTable& effects,
                   const ResultOwnership& results, const Function& function, const PlanBasis& basis);
    ReleasePlan plan();

private:
    void addStatements(const std::vector<StmtPtr>& statements);
    void addStatement(const Stmt& statement, bool clause);
    void markConditional(const Expr& expression, bool conditional);

    bool settleOnce();
    void settleStatement(const Stmt& statement);
    void settleAssignment(const std::string& name, const Expr& value, const Stmt* statement);
    void settleCall(const Expr& call);
    void store(const Expr* container, const Expr& value);
    void dropContents(const Roots& containers);

    Ownership ownership(const Expr& expression);
    Ownership ownershipOfAll(const Expr& expression, std::size_t first, std::size_t step);
    Ownership ownershipOfCall(const Expr& call);
    bool movesOut(const Expr& name);
    bool growsItself(const std::string& name, const Expr& value) const;
    OwnedVariable* find(const std::string& name);

    Roots freshlyMoved(const Stmt* statement, const std::string& target) const;
    Release depth(const std::string& name, const Stmt* statement, const Expr* kept,
                  const NameSet& live) const;
    void chooseReleases();
    Release replacedItem(const Stmt& statement) const;
    bool changesNothing(const Expr& expression) const;
    const NameSet& liveAfter(const Stmt* statement) const;
    const NameSet& liveDuring(const Stmt* statement) const;

    const Program& program_;
    const EffectTable& effects_;
    const ResultOwnership& results_;
    const Function& function_;
    const RootScope& scope_;
    const Liveness& liveness_;
    ReleasePlan plan_;
    std::vector<const Stmt*> statements_;
    std::set<const Stmt*> clauses_;
    std::set<const Expr*> conditional_;
    Roots escaped_;
    Roots movedRoots_;
    const Stmt* current_ = nullptr;
    bool movesAllowed_ = true;
};
}
