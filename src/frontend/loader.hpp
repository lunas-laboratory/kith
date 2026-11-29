#pragma once

#include "../core/diagnostic.hpp"
#include "ast.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace kith {
Program loadProgram(const std::filesystem::path& entryPath,
                    Diagnostics& diagnostics,
                    std::unordered_map<std::string, std::string>& sources,
                    std::vector<std::string>& loadedFiles);
}
