#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
#include <cstdint>
#include <string>

namespace kith {
enum class FormatKind { None, Decimal, Hex, HexUpper, Binary, Octal, Fixed, Percent };

FormatKind formatKind(std::int64_t flags);
bool isListHelper(const std::string& name);
bool isListMethod(const std::string& name);
bool returnsFirstList(const Expr& call);
bool isFreshText(const std::string& name);
ExprPtr buildFormatCall(Expr& call);
void addLibraryRuntime(Program& program, Diagnostics& diagnostics);
void buildTextInLoops(Program& program);
void lowerLibraryCalls(Program& program);
}
