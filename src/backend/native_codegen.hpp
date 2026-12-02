#pragma once

#include "native_ir.hpp"
#include "native_x64.hpp"

namespace kith::native {
struct CodeOutput {
    Assembler assembler;
    std::vector<std::pair<int, std::uint32_t>> functions;
    std::vector<std::uint8_t> pool;
    int poolSymbol = -1;
};

enum class Target { Linux, Windows };

bool generateCode(Module& module, CodeOutput& output, std::string& error, Target target);
}
