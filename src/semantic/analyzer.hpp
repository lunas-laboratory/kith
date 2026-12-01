#pragma once

#include "../core/builtins.hpp"
#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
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
    void collectSlots(Function& function);
    void addSlot(Function& function, const std::string& name, const SourcePos& pos);
    void collectStatements(Function& function, const std::vector<StmtPtr>& statements);
    void inferTypes(Program& program);
    void inferStatements(Function& function, const std::vector<StmtPtr>& statements);
    ValueType inferExpression(Function& function, Expr& expression);
    ValueType mergeTypes(ValueType left, ValueType right) const;
    ValueType refineType(ValueType known, ValueType found) const;
    void setSlotType(Function& function, int slot, ValueType type);
    void setSlotElementType(Function& function, int slot, ValueType elementType);
    void setSlotStructName(Function& function, int slot, const std::string& structName);
    void setReturnType(Function& function, ValueType type);
    void setReturnValue(Function& function, Expr& value);
    void setSlotDetails(Function& function, int slot, const Expr& value);
    void learnDetails(Function& function, const Expr& target, ValueType elementType,
                      const std::string& structName);
    void learnMap(Function& function, const Expr& map, ValueType key, ValueType value);
    bool inferMapCall(Function& function, Expr& call);
    bool checkMapCall(const Expr& call);
    void checkMapKey(const Expr& map, const Expr& key);
    void checkMapValue(const Expr& map, const Expr& value);
    void checkArgumentDetails(const Function& target, const Expr& call);
    void setStructFieldType(StructDef& definition, std::size_t field, ValueType type);
    bool isArrayOperation(const Expr& expression) const;
    bool isStructConstructor(const std::string& name) const;
    StructDef* findStruct(const std::string& name);
    const StructDef* findStruct(const std::string& name) const;
    int findFieldIndex(const StructDef& definition, const std::string& field) const;
    bool compatible(ValueType expected, ValueType actual) const;
    bool numeric(ValueType type) const;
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
