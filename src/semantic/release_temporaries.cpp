#include "release_temporaries.hpp"
#include "build_ast.hpp"
#include "effects.hpp"
#include "release_plan.hpp"

namespace kith {
using namespace build;

namespace {
enum class Use { Read, Stored };

class TemporaryKeeper {
public:
    TemporaryKeeper(const Program& program, Function& function)
        : program_(program), function_(function) {}

    void run() { statements(function_.body); }

private:
    void statements(std::vector<StmtPtr>& list) {
        for (auto& entry : list) statement(*entry);
    }

    void statement(Stmt& statement) {
        if (statement.target) {
            expression(statement.target->left, Use::Read);
            expression(statement.target->right, Use::Read);
        }
        const bool stores = statement.kind == Stmt::Kind::Assign ||
            statement.kind == Stmt::Kind::Return;
        expression(statement.expression, stores ? Use::Stored : Use::Read);
        if (statement.initializer) this->statement(*statement.initializer);
        if (statement.step) this->statement(*statement.step);
        for (auto& branch : statement.branches) {
            expression(branch.condition, Use::Read);
            statements(branch.body);
        }
        statements(statement.elseBody);
        statements(statement.body);
    }

    Use argumentUse(const Expr& call, std::size_t index, Use use) const {
        const std::string& name = call.text;
        if (name == "array.push" || name == "array.concat") {
            if (index == 0) return use;
            return name == "array.push" ? Use::Stored : Use::Read;
        }
        if (name == "array.insert")
            return index == 0 ? use : index == 2 ? Use::Stored : Use::Read;
        if (name == "array.sort" || name == "array.reverse") return index == 0 ? use : Use::Read;
        if (name == "compiler.black_box") return use;
        if (name == "array") return index == 1 ? Use::Stored : Use::Read;
        if (name == "map.new") return index % 2 == 1 ? Use::Stored : Use::Read;
        if (name == "write" && call.arguments.front()->type == ValueType::Array)
            return index == 2 ? Use::Stored : Use::Read;
        for (const auto& definition : program_.structs)
            if (definition.name == name) return Use::Stored;
        for (const auto& function : program_.functions)
            if (function.name == name) return Use::Read;
        return readers_.onlyReads(call) ? Use::Read : Use::Stored;
    }

    void expression(ExprPtr& slot, Use use) {
        if (!slot) return;
        Expr& value = *slot;
        for (auto& part : value.stringParts) expression(part.expression, Use::Read);
        expression(value.left, Use::Read);
        expression(value.right, Use::Read);
        const bool call = value.kind == Expr::Kind::Call;
        const bool prints = call && value.text.rfind("output.", 0) == 0;
        for (std::size_t i = 0; i < value.arguments.size(); ++i) {
            ExprPtr& argument = value.arguments[i];
            if (prints && argument->kind == Expr::Kind::String) {
                for (auto& part : argument->stringParts) expression(part.expression, Use::Read);
                continue;
            }
            expression(argument, call ? argumentUse(value, i, use) : Use::Stored);
        }
        if (use != Use::Read || !makesNewValue(program_, value)) return;
        const std::string name = "_kith_temporary_" + std::to_string(next_++);
        const Type type = value.type;
        const SourcePos pos = value.pos;
        addVariable(function_, name, type);
        slot = callWith("_kith.keep", type, pos, variable(name, type, pos), std::move(slot));
    }

    const Program& program_;
    Function& function_;
    const EffectTable readers_{Program{}, Tracked::EverythingInMemory};
    int next_ = 0;
};
}

void keepTemporaries(const Program& program, Function& function) {
    TemporaryKeeper(program, function).run();
}
}
