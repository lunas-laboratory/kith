#pragma once

#include "../frontend/ast.hpp"

namespace kith {
class Optimizer {
public:
    void optimize(Program& program);
private:
    void optimizeStatements(std::vector<StmtPtr>& statements);
    void optimizeExpression(ExprPtr& expression);
};
}
