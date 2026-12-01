#pragma once

#include "../frontend/ast.hpp"
#include <bitset>
#include <cstddef>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace kith {
using NameSet = std::set<std::string>;
constexpr std::size_t kMostParameters = 32;
constexpr std::size_t kSharedRoot = 2 * kMostParameters;
using Roots = std::bitset<kSharedRoot + 1>;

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
};

class EffectTable {
public:
    explicit EffectTable(const Program& program);

    const Function* function(const std::string& name) const;
    const Effects* effects(const std::string& name) const;
    std::string blockedBuiltin(const Expr& call) const;
    bool waitingBuiltin(const Expr& call) const;
    void settleRoots(RootScope& scope, const std::vector<StmtPtr>& statements) const;
    std::vector<ContentChange> contentChanges(const RootScope& scope,
                                              const std::vector<StmtPtr>& statements) const;

private:
    Effects scan(const Function& function) const;
    Reach reachOf(const RootScope& scope, const Expr& expression) const;
    Reach reachOfCall(const RootScope& scope, const Expr& call) const;
    Roots throughCall(const RootScope& scope, const Expr& call, const Roots& roots) const;
    Roots storedBy(const RootScope& scope, const Stmt& statement) const;
    void addCallChanges(const RootScope& scope, const Expr& call,
                        std::vector<ContentChange>& changes) const;

    std::unordered_map<std::string, const Function*> functions_;
    std::unordered_map<std::string, Effects> effects_;
    bool processModule_ = false;
    bool drawModule_ = false;
};

bool isGlobalVariable(const Function& function, const std::string& name);
}
