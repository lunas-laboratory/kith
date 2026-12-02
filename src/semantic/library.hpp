#pragma once

#include "../core/diagnostic.hpp"
#include "../frontend/ast.hpp"
#include <cstdint>
#include <string>

namespace kith {
enum class FormatKind { None, Decimal, Hex, HexUpper, Binary, Octal, Fixed, Percent };
enum class LibraryCode { Bodies, Declarations };

FormatKind formatKind(std::int64_t flags);
bool isListHelper(const std::string& name);
bool isListMethod(const std::string& name);
bool returnsFirstList(const Expr& call);
bool isFreshText(const std::string& name);
ExprPtr buildFormatCall(Expr& call);
void addLibraryRuntime(Program& program, Diagnostics& diagnostics, LibraryCode code);
void addWholeLibrary(Program& program);
void showWholeValues(Program& program, LibraryCode code);
void buildTextInLoops(Program& program, LibraryCode code);
void lowerLibraryCalls(Program& program, LibraryCode code);
}
