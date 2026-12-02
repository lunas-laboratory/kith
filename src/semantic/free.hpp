#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
bool isFree(const Expr& expression);
void addFreeRuntime(Program& program, Diagnostics& diagnostics, bool declarationsOnly);
const char* seenRuntimeSource();
void checkFreedUses(const Program& program, Diagnostics& diagnostics);
}
