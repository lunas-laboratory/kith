#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
#include "effects.hpp"
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace kith {
inline const char* const kMapStart = "_kith_start_";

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

struct MapUpdate {
    enum class Kind { Replace, First, Combine };
    std::string name;
    Kind kind = Kind::Replace;
    Merge merge = Merge::Sum;
    bool startsNeutral = false;
    ExprPtr start;
    std::vector<Expr*> starts;
    std::vector<std::pair<Stmt*, const Expr*>> required;
};

struct Overlap {
    enum class Kind { Same, Holds, Repeats, RowHolds, RowRepeats, RowShares };
    Kind kind = Kind::Same;
    std::string first;
    std::string second;
};

struct LoopPlan {
    std::string counter;
    std::vector<std::string> captured;
    std::vector<MergedVariable> merged;
    std::vector<GuardedUpdate> guarded;
    std::vector<LastValue> lastValues;
    std::vector<MapUpdate> maps;
    std::vector<Overlap> overlaps;
    bool waits = false;
    bool light = true;
};

Type variableType(const Function& function, const std::string& name);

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

    struct MapSite {
        enum class Kind { Replace, Update, Ensure };
        Kind kind = Kind::Replace;
        std::string name;
        const Expr* key = nullptr;
        const Expr* old = nullptr;
        Expr* start = nullptr;
        Stmt* statement = nullptr;
        Merge merge = Merge::Sum;
        bool startsNeutral = false;
        bool ensured = false;
        int mentions = 0;
    };

    using IsOld = std::function<bool(const Expr&)>;

    void fail(const SourcePos& pos, const char* code, std::string message, std::string hint);
    bool isVariable(const std::string& name) const;
    void collectUsage();
    void checkHeader();
    void checkJumps(const std::vector<StmtPtr>& statements, int depth);
    void findGuardedUpdates();
    void findMergedVariables();
    void findMapUpdates();
    void findPrivateVariables();
    void checkCalls();
    void checkContentChanges();
    void checkSlotAccess(const std::string& list);
    void checkCalleeReads(const std::string& name);
    void findOverlaps();
    void checkOverlap(const std::string& name, const Type& type, Overlap::Kind kind);
    void checkRows(const std::string& list);
    std::string ownRow(const ContentChange& change) const;
    void findCaptured();

    bool matchGuard(Stmt& statement, GuardedUpdate& update) const;
    bool matchMerge(const Expr& value, ValueType type, const IsOld& isOld, Merge& merge) const;
    bool repeatable(const Expr& expression) const;
    bool unchanging(const Expr& expression) const;
    bool usedOutside(const std::string& name) const;
    bool mayHold(const Type& type, const Type& wanted, NameSet& seen) const;

    bool isSharedMap(const Expr& expression) const;
    bool matchMapSite(Stmt& statement, MapSite& site) const;
    bool matchMapPut(const Stmt& statement, MapSite& site) const;
    bool matchMapGrowth(const Stmt& statement, MapSite& site) const;
    bool matchMapEnsure(const Stmt& statement, MapSite& site) const;
    bool matchMapChoice(const Stmt& statement, MapSite& site) const;
    bool matchMapMerge(const Expr& value, MapSite& site) const;
    bool isLookupKey(const Expr& check, const MapSite& site) const;
    bool mayChange(const Expr& key, const Stmt& statement) const;
    void scanMapSites(const std::vector<StmtPtr>& statements,
                      std::vector<const MapSite*> ensured);
    bool steadyStart(const Expr& start, Merge merge) const;
    bool settleMap(const std::vector<MapSite*>& sites, MapUpdate& update) const;
    bool settleCombined(const std::vector<MapSite*>& sites, MapUpdate& update) const;
    void checkMapReads(const std::string& map, const std::vector<MapSite*>& sites);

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
    NameSet rowLists_;
    NameSet collectedMaps_;
    std::deque<MapSite> mapSites_;
    bool skipsRounds_ = false;
    bool slotShapeKnown_ = false;
    SlotShape slotShape_;
    bool failed_ = false;
};
}
