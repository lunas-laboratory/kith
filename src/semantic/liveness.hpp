#pragma once

#include "../frontend/ast.hpp"
#include "effects.hpp"
#include <unordered_map>

namespace kith {
struct Liveness {
    std::unordered_map<const Stmt*, NameSet> during;
    std::unordered_map<const Stmt*, NameSet> after;
};

Liveness findLiveness(const Function& function, bool freeUses = true);
}
