#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
void addLinuxMemory(Program& program, Diagnostics& diagnostics);
void lowerLinuxMemory(Program& program);
}
