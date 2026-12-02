#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
bool isFree(const Expr& expression);
void addFreeRuntime(Program& program, Diagnostics& diagnostics);
void checkFreedUses(const Program& program, Diagnostics& diagnostics);
}
