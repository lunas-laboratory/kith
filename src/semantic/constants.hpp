#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
void resolveConstants(Program& program, Diagnostics& diagnostics);
}
