#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
void addMapRuntime(Program& program, Diagnostics& diagnostics, bool declarationsOnly);
const char* mapRuntimeSource();
void lowerMaps(Program& program);
ExprPtr mapValueBits(ExprPtr value, ValueType stored);
}
