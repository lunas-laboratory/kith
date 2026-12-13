#pragma once

#include "../core/builtins.hpp"
#include "../frontend/ast.hpp"
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kith {

enum class EmitMode { Full, Program, Runtime };

class LlvmEmitter {
public:
    std::string emit(const Program& program, EmitMode mode = EmitMode::Full);
    bool hasError() const { return !error_.empty(); }
    const std::string& error() const { return error_; }

private:
    struct Value {
        std::string operand;
        ValueType type = ValueType::Integer;
    };

    struct LoopLabels {
        std::string continueLabel;
        std::string breakLabel;
    };

    void emitFunction(const Function& function);
    std::string listSlot(const Value& list, const Value& index, const SourcePos& pos);
    std::string divide(const Value& left, const Value& right, bool quotient, const SourcePos& pos);
    void emitStatements(const std::vector<StmtPtr>& statements);
    void emitStatement(const Stmt& statement);
    Value emitExpression(const Expr& expression);
    Value emitProcessCall(const Expr& expression, BuiltinOp op);
    Value emitDrawCall(const Expr& expression, BuiltinOp op);
    void emitStringParts(const Expr& expression);
    Value emitStringValue(const Expr& expression);
    void emitOutput(const Expr& expression);
    void emitValuePrint(const Value& value);
    void emitStringPartsErr(const Expr& expression);
    void emitOutputErr(const Expr& expression);
    void emitValuePrintErr(const Value& value);
    std::string addString(const std::string& text);
    std::string stringPointer(const std::string& text);
    std::string newValue();
    std::string newLabel(const std::string& prefix);
    std::string newAlloca(const std::string& type, const std::string& prefix);
    std::string slotPointer(int slot) const;
    std::string llvmType(ValueType type) const;
    Value castValue(Value value, ValueType target);
    std::string runtimeFunctions() const;
    std::string commandRuntime() const;
    std::string workerRuntime() const;
    std::string attemptRuntime() const;
    std::string withAttempts(std::string text, bool runtime) const;
    std::string posixWorkerRuntime() const;
    std::string posixRuntime() const;
    std::string mathRuntime() const;
    std::string processRuntime() const;
    std::string drawRuntime() const;
    std::string windowsDrawRuntime() const;
    std::string posixDrawRuntime() const;
    BuiltinInfo resolveProcess(const std::string& name) const;
    BuiltinInfo resolveDraw(const std::string& name, std::size_t arity) const;
    void branchTo(const std::string& label);

    const Function* currentFunction_ = nullptr;
    std::ostringstream allocas_;
    std::ostringstream body_;
    std::ostringstream functions_;
    std::unordered_map<std::string, std::string> stringLabels_;
    std::unordered_map<std::string, std::vector<Type>> functionParameterTypes_;
    std::unordered_map<std::string, ValueType> functionReturnTypes_;
    std::unordered_map<std::string, StructDef> structsByName_;
    std::unordered_set<std::string> functionNames_;
    std::vector<std::string> stringDefinitions_;
    bool processModuleActive_ = false;
    bool drawModuleActive_ = false;
    int nextString_ = 0;
    int nextValue_ = 0;
    int nextLabel_ = 0;
    int nextAlloca_ = 0;
    bool terminated_ = false;
    std::vector<LoopLabels> loopStack_;
    std::string error_;
};

}
