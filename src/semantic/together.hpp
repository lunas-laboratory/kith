#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"

namespace kith {
void lowerTogetherLoops(Program& program, Diagnostics& diagnostics, bool noteSerialLoops = false);
}
