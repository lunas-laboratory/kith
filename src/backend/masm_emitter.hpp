#pragma once

#include "../core/builtins.hpp"
#include "../frontend/ast.hpp"
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kith {
class MasmEmitter {
public:
    std::string emit(const Program& program);

private:
    struct LoopLabels {
        std::string continueLabel;
        std::string breakLabel;
    };

    void emitFunction(const Function& function);
    void emitStatements(const Function& function, const std::vector<StmtPtr>& statements);
    void emitNewSlots(const Function& function, const Expr& call, int depth);
    void emitStatement(const Function& function, const Stmt& statement);
    void emitExpression(const Function& function, const Expr& expression, int depth = 0);
    void emitTruthyTest(ValueType type, const std::string& falseLabel);
    bool emitCondJump(const Function& function, const Expr& expression, const std::string& falseLabel, int depth);
    void emitProcessCall(const Function& function, const Expr& expression,
                         BuiltinOp op, int depth);
    void emitUserCall(const Function& function, const Expr& expression,
                      int depth, const std::string& tailJump);
    void emitFrameDown();
    void emitDrawCall(const Function& function, const Expr& expression,
                      BuiltinOp op, int depth);
    void emitOutput(const Function& function, const Expr& expression, int depth);
    void emitString(const Function& function, const Expr& expression, int depth);
    void emitStringValue(const Function& function, const Expr& expression, int depth);
    void emitError(const Function& function, const Expr& expression, int depth);
    void emitStringErr(const Function& function, const Expr& expression, int depth);
    void emitText(const std::string& text);
    std::string addString(const std::string& text);
    std::string newLabel(const std::string& prefix);
    BuiltinInfo resolveProcess(const std::string& name) const;
    BuiltinInfo resolveDraw(const std::string& name, std::size_t arity) const;
    int tempOffset(const Function& function, int depth) const;
    int loopOffset(const Function& function, int depth) const;
    int frameSize(const Function& function) const;
    int tempCount(const Function& function) const;
    void pickRegs(const Function& function);
    const char* slotReg(int slot) const;
    const char* nameReg(const Function& function, const Expr& expression) const;
    std::string slotMemory(int slot) const;
    void storeSlot(int slot);
    void loadSlot(int slot);
    const char* spillReg() const;
    bool makesCall(const Expr& expression) const;
    bool makesCall(const Stmt& statement) const;
    bool alwaysReturns(const Stmt& statement) const;
    bool alwaysReturns(const std::vector<StmtPtr>& statements) const;
    void countUses(const Function& function, const Stmt& statement,
                   std::unordered_map<int, int>& counts);
    void countUses(const Function& function, const Expr& expression,
                   std::unordered_map<int, int>& counts);
    int maxTemp(const Expr& expression) const;
    int maxTemp(const std::vector<StmtPtr>& statements) const;
    int maxLoop(const std::vector<StmtPtr>& statements, int depth = 0) const;
    std::string functionLabel(const std::string& name) const;
    std::string commandImports() const;
    std::string commandRuntime() const;
    std::string workerImports() const;
    std::string workerData() const;
    std::string workerRuntime() const;
    std::string fileRuntime() const;
    std::string stringRuntime() const;
    std::string mathRuntime() const;
    std::string processRuntime() const;
    std::string drawRuntime() const;
    void emitEpilogue();
    void emitAsFloat64(const Function& function, const Expr& expression, int depth);

    const Function* currentFunction_ = nullptr;
    std::unordered_map<int, std::string> slotRegs_;
    std::vector<std::string> usedRegs_;
    bool needSpill_ = false;
    bool needShadow_ = false;
    std::ostringstream code_;
    std::ostringstream data_;
    std::unordered_map<std::string, std::string> stringLabels_;
    std::unordered_map<std::string, std::vector<Type>> functionParameterTypes_;
    std::unordered_map<std::string, StructDef> structsByName_;
    std::unordered_set<std::string> functionNames_;
    bool processModuleActive_ = false;
    bool drawModuleActive_ = false;
    int nextString_ = 0;
    int nextLabel_ = 0;
    int currentLoopDepth_ = 0;
    std::vector<LoopLabels> loopStack_;
};
}
