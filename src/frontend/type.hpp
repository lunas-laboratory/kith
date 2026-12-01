#pragma once

#include <memory>
#include <string>
#include <utility>

namespace kith {
enum class ValueType { Unknown, Integer, Float, String, Pointer, Array, Struct, Map };

struct TypeCell;
using TypeCellPtr = std::shared_ptr<TypeCell>;

struct Type {
    ValueType kind = ValueType::Unknown;
    std::string structName;
    TypeCellPtr key;
    TypeCellPtr element;

    Type() = default;
    Type(ValueType value) : kind(value) {}
    operator ValueType() const { return kind; }

    Type keyType() const;
    Type elementType() const;
};

struct TypeCell {
    Type type;
    bool exact = false;
    TypeCellPtr same;
};

inline TypeCellPtr settled(TypeCellPtr cell) {
    while (cell && cell->same) cell = cell->same;
    return cell;
}

inline Type Type::keyType() const {
    const TypeCellPtr cell = settled(key);
    return cell ? cell->type : Type();
}

inline Type Type::elementType() const {
    const TypeCellPtr cell = settled(element);
    return cell ? cell->type : Type();
}

inline Type listType(const Type& element = {}) {
    Type type(ValueType::Array);
    type.element = std::make_shared<TypeCell>();
    type.element->type = element;
    return type;
}

inline Type listSharing(TypeCellPtr element) {
    Type type(ValueType::Array);
    type.element = std::move(element);
    return type;
}

inline Type mapType() {
    Type type(ValueType::Map);
    type.key = std::make_shared<TypeCell>();
    type.key->exact = true;
    type.element = std::make_shared<TypeCell>();
    return type;
}

inline Type structType(std::string name) {
    Type type(ValueType::Struct);
    type.structName = std::move(name);
    return type;
}
}
