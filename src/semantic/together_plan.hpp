#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
#include "effects.hpp"
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace kith {
enum class Merge { Sum, Product, BitAnd, BitOr, BitXor, Max, Min, Append, Text };

struct MergedVariable {
    std::string name;
    Merge merge = Merge::Sum;
};

struct GuardedUpdate {
    std::string key;
    std::string comparison;
    NameSet followers;
    std::vector<Stmt*> sites;
};

struct LastValue {
    std::string name;
    bool everyRound = false;
};

struct VariableInfo {
    ValueType type = ValueType::Integer;
    ValueType elementType = ValueType::Unknown;
    std::string structName;
};

struct LoopPlan {
    std::string counter;
    std::vector<std::string> captured;
    std::vector<MergedVariable> merged;
    std::vector<GuardedUpdate> guarded;
    std::vector<LastValue> lastValues;
    std::vector<std::pair<std::string, std::string>> mustDiffer;
    bool waits = false;
    bool light = true;
};

VariableInfo variableInfo(const Function& function, const std::string& name);

class LoopPlanner {
public:
    LoopPlanner(const Program& program, const EffectTable& effects, Diagnostics& diagnostics,
                const Function& function, Stmt& loop);
    bool plan(LoopPlan& result);

private:
    struct Usage {
        int reads = 0;
        int writes = 0;
        SourcePos firstWrite;
    };

    struct SlotShape {
        const Expr* shift = nullptr;
        bool backwards = false;
        const Expr* width = nullptr;
    };

    void fail(const SourcePos& pos, const char* code, std::string message, std::string hint);
    bool isVariable(const std::string& name) const;
    void collectUsage();
    void checkHeader();
    void checkJumps(const std::vector<StmtPtr>& statements, int depth);
    void findGuardedUpdates();
    void findMergedVariables();
    void findPrivateVariables();
    void checkCalls();
    void checkContentChanges();
    void checkSlotAccess(const std::string& list);
    void requireDistinct(const std::string& list);
    void findCaptured();

    bool matchGuard(Stmt& statement, GuardedUpdate& update) const;
    bool matchMerge(const Stmt& statement, Merge& merge) const;
    bool repeatable(const Expr& expression) const;
    bool unchanging(const Expr& expression) const;
    bool usedOutside(const std::string& name) const;
    bool mayHoldLists(const VariableInfo& variable) const;

    void readyStatements(const std::vector<StmtPtr>& statements, NameSet& ready);
    void readyStatement(const Stmt& statement, NameSet& ready);
    void readyExpression(const Expr& expression, const NameSet& ready);
    void reportDependency(const Expr& read);

    static bool sameShape(const SlotShape& a, const SlotShape& b);
    bool slotShape(const Expr& index, const std::vector<const Stmt*>& loops, SlotShape& shape) const;
    bool countsBelow(const std::string& name, const Expr& width,
                     const std::vector<const Stmt*>& loops) const;
    void checkSlotStatements(const std::string& list, const std::vector<StmtPtr>& statements,
                             std::vector<const Stmt*>& loops);
    void checkSlotExpression(const std::string& list, const Expr& expression,
                             const std::vector<const Stmt*>& loops);

    const Program& program_;
    const EffectTable& effects_;
    Diagnostics& diagnostics_;
    const Function& function_;
    Stmt& loop_;
    LoopPlan plan_;
    std::map<std::string, Usage> usage_;
    NameSet combined_;
    NameSet private_;
    NameSet reported_;
    NameSet slotLists_;
    bool skipsRounds_ = false;
    bool slotShapeKnown_ = false;
    SlotShape slotShape_;
    bool failed_ = false;
};
}
