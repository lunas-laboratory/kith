#pragma once

#include "../core/diagnostic.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace kith {
enum class ValueType { Unknown, Integer, Float, String, Pointer, Array, Struct, Map };

struct Expr;
struct Stmt;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

struct StringPart {
    std::string text;
    ExprPtr expression;
    SourcePos pos;
};

struct StructDef {
    std::string name;
    SourcePos pos;
    std::vector<std::string> fields;
    std::vector<ValueType> fieldTypes;
};

struct Expr {
    enum class Kind { Integer, Float, String, Name, Unary, Binary, Call, ArrayLiteral, Member, Index };
    Kind kind = Kind::Integer;
    ValueType type = ValueType::Unknown;
    ValueType elementType = ValueType::Unknown;
    std::string structName;
    int fieldIndex = -1;
    SourcePos pos;
    std::int64_t integer = 0;
    double floating = 0.0;
    std::string text;
    std::vector<StringPart> stringParts;
    std::vector<ExprPtr> arguments;
    ExprPtr left;
    ExprPtr right;
};

inline ExprPtr cloneExpr(const Expr& expression) {
    auto copy = std::make_unique<Expr>();
    copy->kind = expression.kind;
    copy->type = expression.type;
    copy->elementType = expression.elementType;
    copy->structName = expression.structName;
    copy->fieldIndex = expression.fieldIndex;
    copy->pos = expression.pos;
    copy->integer = expression.integer;
    copy->floating = expression.floating;
    copy->text = expression.text;
    for (const auto& part : expression.stringParts)
        copy->stringParts.push_back({part.text,
            part.expression ? cloneExpr(*part.expression) : nullptr, part.pos});
    for (const auto& argument : expression.arguments)
        copy->arguments.push_back(cloneExpr(*argument));
    if (expression.left) copy->left = cloneExpr(*expression.left);
    if (expression.right) copy->right = cloneExpr(*expression.right);
    return copy;
}

struct Branch {
    ExprPtr condition;
    std::vector<StmtPtr> body;
};

struct Stmt {
    enum class Kind { Assign, Expression, If, While, For, Repeat, Break, Continue, Return, Block };
    Kind kind = Kind::Expression;
    SourcePos pos;
    std::string name;
    bool isFixed = false;
    bool together = false;
    ExprPtr target;
    ExprPtr expression;
    StmtPtr initializer;
    StmtPtr step;
    std::vector<Branch> branches;
    std::vector<StmtPtr> elseBody;
    std::vector<StmtPtr> body;
};

struct GlobalDecl {
    std::string name;
    SourcePos pos;
};

struct Function {
    Function() = default;
    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;
    Function(Function&&) noexcept = default;
    Function& operator=(Function&&) noexcept = default;

    std::string name;
    SourcePos pos;
    std::vector<std::string> parameters;
    std::vector<ValueType> parameterTypes;
    ValueType returnType = ValueType::Unknown;
    ValueType returnElementType = ValueType::Unknown;
    std::string returnStructName;
    std::vector<StmtPtr> body;
    std::unordered_map<std::string, int> slots;
    std::vector<std::string> slotNames;
    std::vector<ValueType> slotTypes;
    std::vector<ValueType> slotElementTypes;
    std::vector<std::string> slotStructNames;
    std::vector<bool> slotGlobal;
    std::vector<GlobalDecl> globalDecls;
    bool topLevel = false;
};

struct Constant {
    std::string name;
    SourcePos pos;
    ExprPtr value;
};

struct SourceImport {
    std::string path;
    SourcePos pos;
};

struct Program {
    std::vector<StructDef> structs;
    std::vector<Function> functions;
    std::vector<Constant> constants;
    std::unordered_map<std::string, bool> modules;
    std::vector<SourceImport> imports;
};
}
