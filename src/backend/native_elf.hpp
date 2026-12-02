#pragma once

#include "native_codegen.hpp"
#include <string>
#include <vector>

namespace kith::native {
bool linkElf(const Module& module, const CodeOutput& code, const std::vector<std::uint8_t>& runtime,
             const std::string& output, std::string& error);
}
