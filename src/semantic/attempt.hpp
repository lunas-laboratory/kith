#pragma once

#include "../frontend/ast.hpp"

namespace kith {
bool usesAttempt(const Program& program);
void lowerAttempts(Program& program);
void addAttemptLibrary(Program& program);
}
