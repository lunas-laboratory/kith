#pragma once

#include "../frontend/type.hpp"

namespace kith {
bool isNumber(ValueType type);
bool isContainer(ValueType type);
ValueType mergeKinds(ValueType left, ValueType right);
bool learnType(Type& known, const Type& found);
bool learnCell(const TypeCellPtr& cell, const Type& found);
bool joinCells(const TypeCellPtr& left, const TypeCellPtr& right);
bool sameContents(const Type& left, const Type& right);
bool sameShape(const Type& left, const Type& right);
bool fitsType(const Type& expected, const Type& actual);
bool fitsCell(const TypeCellPtr& cell, const Type& actual);
}
