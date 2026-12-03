#include "type_rules.hpp"

namespace kith {
namespace {
bool holds(const Type& type, const TypeCellPtr& cell) {
    for (const TypeCellPtr& part : {settled(type.key), settled(type.element)}) {
        if (!part) continue;
        if (part == cell || holds(part->type, cell)) return true;
    }
    return false;
}

bool mayJoin(const Type& left, const Type& right);

bool mayJoinCells(const TypeCellPtr& left, const TypeCellPtr& right) {
    const TypeCellPtr a = settled(left);
    const TypeCellPtr b = settled(right);
    if (!a || !b || a == b) return true;
    if (holds(a->type, b) || holds(b->type, a)) return false;
    if ((a->exact || b->exact) && a->type.kind != b->type.kind &&
        a->type.kind != ValueType::Unknown && b->type.kind != ValueType::Unknown)
        return false;
    return mayJoin(a->type, b->type);
}

bool mayJoin(const Type& left, const Type& right) {
    if (left.kind == ValueType::Unknown || right.kind == ValueType::Unknown) return true;
    if (left.kind != right.kind) return mergeKinds(left.kind, right.kind) != ValueType::Unknown;
    if (left.kind == ValueType::Struct) return left.structName == right.structName;
    return mayJoinCells(left.key, right.key) && mayJoinCells(left.element, right.element);
}

bool joinContents(Type& known, const Type& found) {
    bool changed = false;
    if (known.key && found.key) changed = joinCells(known.key, found.key);
    if (known.element && found.element)
        changed = joinCells(known.element, found.element) || changed;
    return changed;
}
}

bool isNumber(ValueType type) {
    return type == ValueType::Integer || type == ValueType::Float;
}

bool isContainer(ValueType type) {
    return type == ValueType::Array || type == ValueType::Struct || type == ValueType::Map;
}

ValueType mergeKinds(ValueType left, ValueType right) {
    if (left == ValueType::Unknown) return right;
    if (right == ValueType::Unknown) return left;
    if (left == right) return left;
    if (isNumber(left) && isNumber(right)) return ValueType::Float;
    if ((left == ValueType::Pointer && right == ValueType::Integer) ||
        (right == ValueType::Pointer && left == ValueType::Integer))
        return ValueType::Pointer;
    return ValueType::Unknown;
}

bool learnType(Type& known, const Type& found) {
    if (found.kind == ValueType::Unknown) return false;
    if (known.kind == ValueType::Unknown) {
        known = found;
        return true;
    }
    if (known.kind == found.kind)
        return mayJoin(known, found) && joinContents(known, found);
    const ValueType merged = mergeKinds(known.kind, found.kind);
    if (merged == ValueType::Unknown || merged == known.kind) return false;
    known = merged;
    return true;
}

bool learnCell(const TypeCellPtr& target, const Type& found) {
    const TypeCellPtr cell = settled(target);
    if (!cell || found.kind == ValueType::Unknown || holds(found, cell)) return false;
    Type& known = cell->type;
    if (known.kind == ValueType::Unknown) {
        known = found;
        return true;
    }
    if (known.kind == found.kind)
        return mayJoin(known, found) && joinContents(known, found);
    const ValueType merged = mergeKinds(known.kind, found.kind);
    if (cell->exact || merged == ValueType::Unknown || merged == known.kind) return false;
    known = merged;
    return true;
}

bool joinCells(const TypeCellPtr& left, const TypeCellPtr& right) {
    const TypeCellPtr a = settled(left);
    const TypeCellPtr b = settled(right);
    if (!a || !b || a == b || !mayJoinCells(a, b)) return false;
    const Type other = b->type;
    a->exact = a->exact || b->exact;
    b->same = a;
    b->type = {};
    if (a->type.kind == ValueType::Unknown) a->type = other;
    else if (other.kind == a->type.kind) joinContents(a->type, other);
    else if (other.kind != ValueType::Unknown) a->type = mergeKinds(a->type.kind, other.kind);
    return true;
}

bool sameContents(const Type& left, const Type& right) {
    if (left.kind == ValueType::Struct) return left.structName == right.structName;
    return settled(left.key) == settled(right.key) &&
        settled(left.element) == settled(right.element);
}

bool sameShape(const Type& left, const Type& right) {
    if (left.kind == ValueType::Unknown || right.kind == ValueType::Unknown) return true;
    if (left.kind != right.kind) return false;
    if (left.kind == ValueType::Struct) return left.structName == right.structName;
    if (left.kind == ValueType::Map && !sameShape(left.keyType(), right.keyType())) return false;
    if (left.kind == ValueType::Array || left.kind == ValueType::Map)
        return sameShape(left.elementType(), right.elementType());
    return true;
}

bool fitsType(const Type& expected, const Type& actual) {
    if (expected.kind == ValueType::Unknown || actual.kind == ValueType::Unknown) return true;
    if (expected.kind == actual.kind) return sameContents(expected, actual);
    return actual.kind == ValueType::Integer &&
        (expected.kind == ValueType::Float || expected.kind == ValueType::Pointer);
}

bool fitsCell(const TypeCellPtr& cell, const Type& actual) {
    const TypeCellPtr known = settled(cell);
    if (!known || actual.kind == ValueType::Unknown) return true;
    return known->type.kind != ValueType::Unknown && fitsType(known->type, actual);
}
}
