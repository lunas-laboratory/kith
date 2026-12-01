#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
void addMapRuntime(Program& program, Diagnostics& diagnostics);
void lowerMaps(Program& program);
ExprPtr mapValueBits(ExprPtr value, ValueType stored);
}
