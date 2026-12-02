#pragma once

#include "../core/builtins.hpp"
#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
#include "type_rules.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kith {
class Analyzer {
public:
    explicit Analyzer(Diagnostics& diagnostics) : diagnostics_(diagnostics) {}
    bool analyze(Program& program);

private:
    using Names = std::unordered_set<std::string>;
    enum class Guess { None, Uses, Lengths, Numbers };
    void collectSlots(Function& function);
    void addSlot(Function& function, const std::string& name, const SourcePos& pos);
    void collectStatements(Function& function, const std::vector<StmtPtr>& statements);
    void inferTypes(Program& program);
    void inferUntilStable(Program& program);
    void inferRound(Program& program, bool backwards);
    void inferFunction(Function& function);
    void inferStatements(Function& function, const std::vector<StmtPtr>& statements);
    void inferAssign(Function& function, Stmt& statement);
    Type inferExpression(Function& function, Expr& expression);
    void note(bool changed) { typesChanged_ = typesChanged_ || changed; }
    Type readable(const Type& type) const;
    Type makeList(Expr& expression, const Type& element);
    void setSlotType(Function& function, int slot, const Type& type);
    void setReturnType(Function& function, const Type& type);
    void learnStore(const Expr& target, const Type& value);
    void guessArguments(Function& function, Expr& call);
    void noteLoopSource(const Stmt& assignment);
    Type indexedType(const Expr& index) const;
    void guessFromUse(Function& function, Expr& value, const Type& use);
    void learnKey(const Type& map, const Type& key);
    bool inferMapCall(Expr& call);
    bool storesMaps(const std::string& name) const;
    void checkListCall(const Expr& call);
    void prepareMethods(Program& program);
    bool lowerSpecialCall(Function& function, Expr& call);
    void resolveCallTarget(Function& function, Expr& call);
    void fillArguments(Expr& call);
    bool checkLibraryCall(Function& function, const Expr& call, const Names& initialized);
    void checkFree(Function& function, const Expr& call, const Names& initialized);
    void checkConstructor(const StructDef& definition, const Expr& call);
    void checkImplicitReturn(const Function& function);
    bool checkMapCall(const Expr& call);
    void checkMapKey(const Expr& map, const Expr& key);
    void checkMapValue(const Expr& map, const Expr& value);
    void checkArgumentDetails(const Function& target, const Expr& call);
    void setStructFieldType(StructDef& definition, std::size_t field, const Type& type);
    bool isArrayOperation(const Expr& expression) const;
    bool isStructConstructor(const std::string& name) const;
    StructDef* findStruct(const std::string& name);
    const StructDef* findStruct(const std::string& name) const;
    Type structWithField(const std::string& field) const;
    Type methodOwner(const std::string& method) const;
    int findFieldIndex(const StructDef& definition, const std::string& field) const;
    bool intrinsic(const std::string& name, std::size_t& arity) const;
    BuiltinInfo resolveProcess(const std::string& name) const;
    BuiltinInfo resolveDraw(const std::string& name, std::size_t arity) const;
    void checkStatements(Function& function, const std::vector<StmtPtr>& statements,
                         Names& initialized, Names& fixedNames, int loopDepth = 0);
    void checkExpression(Function& function, const Expr& expression, const Names& initialized);
    bool isGlobalSlot(const Function& function, const std::string& name) const;
    void markGlobal(Function& function, const std::string& name);
    void resolveGlobals(Program& program);
    void syncGlobals(Program& program);
    void computeGlobalNeeds(Program& program);
    void needsInStatements(const Function& function, const std::vector<StmtPtr>& statements,
                           Names& ready, Names& needs);
    void needsInStatement(const Function& function, const Stmt& statement, Names& ready, Names& needs);
    void needsInExpression(const Function& function, const Expr& expression,
                           const Names& ready, Names& needs);
    void checkGlobalsReady(const Expr& call, const Names& initialized);

    Diagnostics& diagnostics_;
    Program* program_ = nullptr;
    bool typesChanged_ = false;
    Guess guess_ = Guess::None;
    std::unordered_map<std::string, std::string> loopSources_;
    bool processModuleActive_ = false;
    bool drawModuleActive_ = false;
    std::unordered_map<std::string, std::size_t> functionArities_;
    std::unordered_map<std::string, Function*> functionsByName_;
    std::unordered_map<std::string, StructDef*> structsByName_;
    Function* script_ = nullptr;
    Names topLevelVariables_;
    Names topLevelFixed_;
    std::unordered_map<std::string, Names> globalNeeds_;
};
}
