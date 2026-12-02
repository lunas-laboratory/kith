#pragma once

#include "../frontend/ast.hpp"
#include <cstddef>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace kith {
using NameSet = std::set<std::string>;
constexpr std::size_t kMostParameters = 32;
constexpr std::size_t kSharedRoot = 2 * kMostParameters;

class Roots {
public:
    bool test(std::size_t root) const { return roots_.count(root) != 0; }
    void set(std::size_t root) { roots_.insert(root); }
    void reset(std::size_t root) { roots_.erase(root); }
    bool any() const { return !roots_.empty(); }
    bool none() const { return roots_.empty(); }
    bool meets(const Roots& other) const;
    void remove(const Roots& other);
    Roots& operator|=(const Roots& other);
    Roots operator|(const Roots& other) const { return Roots(*this) |= other; }
    bool operator==(const Roots&) const = default;

private:
    std::set<std::size_t> roots_;
};

enum class Tracked { Containers, EverythingInMemory };

struct Reach {
    Roots self;
    Roots inside;

    Roots all() const { return self | inside; }
    bool operator==(const Reach&) const = default;
};

struct Effects {
    NameSet readsGlobals;
    NameSet writesGlobals;
    Roots changes;
    Roots stores;
    Roots receives;
    Reach returns;
    std::string blocked;
    bool waits = false;

    bool operator==(const Effects&) const = default;
};

struct RootScope {
    const Function* function = nullptr;
    std::unordered_map<std::string, Reach> names;
    Roots stored;
};

struct ContentChange {
    SourcePos pos;
    const Expr* container = nullptr;
    const Stmt* assignment = nullptr;
    std::string through;
    Roots roots;
    const Expr* place = nullptr;
};

class EffectTable {
public:
    explicit EffectTable(const Program& program, Tracked tracked = Tracked::Containers);

    const Function* function(const std::string& name) const;
    const Effects* effects(const std::string& name) const;
    std::string blockedBuiltin(const Expr& call) const;
    bool waitingBuiltin(const Expr& call) const;
    void settleRoots(RootScope& scope, const std::vector<StmtPtr>& statements) const;
    std::vector<ContentChange> contentChanges(const RootScope& scope,
                                              const std::vector<StmtPtr>& statements) const;
    bool tracks(const Type& type) const;
    bool onlyReads(const Expr& call) const;
    Reach reachOf(const RootScope& scope, const Expr& expression) const;
    const Effects* calledEffects(const Expr& call, std::vector<const Expr*>& arguments) const;
    Roots throughArguments(const RootScope& scope, const std::vector<const Expr*>& arguments,
                           const Roots& roots) const;

private:
    Effects scan(const Function& function) const;
    Reach reachOfCall(const RootScope& scope, const Expr& call) const;
    Roots storedBy(const RootScope& scope, const Stmt& statement) const;
    Roots storedByCall(const RootScope& scope, const Expr& call) const;
    Roots receivedBy(const RootScope& scope, const Stmt& statement) const;
    bool assign(RootScope& scope, const std::string& name, const Expr& value) const;
    void addCallChanges(const RootScope& scope, const Expr& call,
                        std::vector<ContentChange>& changes) const;

    std::unordered_map<std::string, const Function*> functions_;
    std::unordered_map<std::string, Effects> effects_;
    Tracked tracked_;
    bool processModule_ = false;
    bool drawModule_ = false;
};

Reach parameterReach(std::size_t index);
bool isGlobalVariable(const Function& function, const std::string& name);
}
