#include "maps.hpp"
#include "../frontend/ast_walk.hpp"
#include "../frontend/parser.hpp"
#include "build_ast.hpp"
#include <filesystem>

namespace kith {
namespace {
const char* const kMapRuntime = R"KITH(
func _kith_map_hash(key, kind) {
    hash = 0xCBF29CE484222325
    if kind == 0 {
        hash = (key ^ (key >>> 32)) * 0x9E3779B97F4A7C15
    } else {
        at = key
        byte = memory.read8(at)
        while byte != 0 {
            hash = (hash ^ byte) * 0x100000001B3
            at += 1
            byte = memory.read8(at)
        }
    }
    hash ^= hash >>> 32
    if hash == 0 {
        return 1
    }
    return hash
}

func _kith_map_same(a, b, kind) {
    if a == b {
        return 1
    }
    if kind == 0 {
        return 0
    }
    i = 0
    while true {
        left = memory.read8(a + i)
        if left != memory.read8(b + i) {
            return 0
        }
        if left == 0 {
            return 1
        }
        i += 1
    }
    return 0
}

func _kith_map_slot(map, key, kind, hash) {
    size = memory.read(map + 24)
    if size == 0 {
        return 0
    }
    entries = memory.read(map + 8)
    table = memory.read(map + 16)
    mark = hash & 0xFFFFFFFF00000000
    slot = hash & (size - 1)
    while true {
        at = table + slot * 8
        stored = memory.read(at)
        if stored == 0 {
            return 0
        }
        if (stored & 0xFFFFFFFF00000000) == mark {
            entry = entries + ((stored & 0xFFFFFFFF) - 1) * 24
            if memory.read(entry) == hash {
                if _kith_map_same(memory.read(entry + 8), key, kind) {
                    return at
                }
            }
        }
        slot = (slot + 1) & (size - 1)
    }
    return 0
}

func _kith_map_find(map, key, kind, hash) {
    at = _kith_map_slot(map, key, kind, hash)
    if at == 0 {
        return 0
    }
    return memory.read(map + 8) + ((memory.read(at) & 0xFFFFFFFF) - 1) * 24
}

func _kith_map_link(table, size, hash, position) {
    slot = hash & (size - 1)
    while memory.read(table + slot * 8) != 0 {
        slot = (slot + 1) & (size - 1)
    }
    memory.write(table + slot * 8, (hash & 0xFFFFFFFF00000000) | position)
    return 0
}

func _kith_map_rebuild(map, size) {
    old = memory.read(map + 8)
    used = memory.read(map + 32)
    entries = int(memory.allocate(size * 12))
    table = int(memory.allocate(size * 8))
    memory.clear(table, size * 8)
    kept = 0
    for i = 0 to used {
        from = old + i * 24
        hash = memory.read(from)
        if hash != 0 {
            into = entries + kept * 24
            memory.write(into, hash)
            memory.write(into + 8, memory.read(from + 8))
            memory.write(into + 16, memory.read(from + 16))
            kept += 1
            _kith_map_link(table, size, hash, kept)
        }
    }
    if old != 0 {
        memory.free(old)
        memory.free(memory.read(map + 16))
    }
    memory.write(map + 8, entries)
    memory.write(map + 16, table)
    memory.write(map + 24, size)
    memory.write(map + 32, kept)
    return 0
}

func _kith_map_place(map, key, kind, hash) {
    entry = _kith_map_find(map, key, kind, hash)
    if entry != 0 {
        return entry + 16
    }
    size = memory.read(map + 24)
    if memory.read(map + 32) * 2 >= size {
        if memory.read(map) * 4 >= size {
            size = math.max(16, size * 2)
        }
        _kith_map_rebuild(map, size)
    }
    used = memory.read(map + 32)
    entry = memory.read(map + 8) + used * 24
    if kind != 0 {
        key = _kith.copy(key)
    }
    memory.write(entry, hash)
    memory.write(entry + 8, key)
    memory.write(map, memory.read(map) + 1)
    memory.write(map + 32, used + 1)
    _kith_map_link(memory.read(map + 16), size, hash, used + 1)
    return entry + 16
}

func _kith_map_number(map, key) {
    size = memory.read(map + 24)
    if size == 0 {
        return 0
    }
    hash = (key ^ (key >>> 32)) * 0x9E3779B97F4A7C15
    hash ^= hash >>> 32
    if hash == 0 {
        hash = 1
    }
    mark = hash & 0xFFFFFFFF00000000
    entries = memory.read(map + 8)
    table = memory.read(map + 16)
    last = size - 1
    slot = hash & last
    while true {
        stored = memory.read(table + slot * 8)
        if stored == 0 {
            return 0
        }
        if (stored & 0xFFFFFFFF00000000) == mark {
            entry = entries + ((stored & 0xFFFFFFFF) - 1) * 24
            if memory.read(entry + 8) == key {
                return entry
            }
        }
        slot = (slot + 1) & last
    }
    return 0
}

func _kith_map_entry(map, key, kind) {
    if kind == 0 {
        return _kith_map_number(map, key)
    }
    return _kith_map_find(map, key, kind, _kith_map_hash(key, kind))
}

func _kith_map_put(map, key, kind, value) {
    if kind == 0 {
        entry = _kith_map_number(map, key)
        if entry != 0 {
            memory.write(entry + 16, value)
            return 0
        }
    }
    memory.write(_kith_map_place(map, key, kind, _kith_map_hash(key, kind)), value)
    return 0
}

func _kith_map_from(keys, values, kind) {
    map = int(memory.allocate(40))
    memory.clear(map, 40)
    count = memory.read(keys)
    key_items = memory.read(keys + 8)
    value_items = memory.read(values + 8)
    for i = 0 to count {
        _kith_map_put(map, memory.read(key_items + i * 8), kind, memory.read(value_items + i * 8))
    }
    memory.free(keys)
    memory.free(values)
    return map
}

func _kith_map_value_or(map, key, kind, other) {
    if kind == 0 {
        entry = _kith_map_number(map, key)
        if entry != 0 {
            return entry + 16
        }
    }
    count = memory.read(map)
    at = _kith_map_place(map, key, kind, _kith_map_hash(key, kind))
    if memory.read(map) != count {
        memory.write(at, other)
    }
    return at
}

func _kith_map_value_at(map, key, kind, place) {
    entry = _kith_map_entry(map, key, kind)
    if entry == 0 {
        if kind == 0 {
            _kith.fail("{memory.read_string(place)}: error: the map has no key {key}\n  help: Use map.has(key) to check first, or map.get(key, default) for a fallback.\n")
        }
        _kith.fail("{memory.read_string(place)}: error: the map has no key \"{memory.read_string(key)}\"\n  help: Use map.has(key) to check first, or map.get(key, default) for a fallback.\n")
    }
    return entry + 16
}

func _kith_map_read(map, key, kind, place) {
    return memory.read(_kith_map_value_at(map, key, kind, place))
}

func _kith_map_get(map, key, kind, other) {
    entry = _kith_map_entry(map, key, kind)
    if entry == 0 {
        return other
    }
    return memory.read(entry + 16)
}

func _kith_map_has(map, key, kind) {
    return _kith_map_entry(map, key, kind) != 0
}

func _kith_map_remove(map, key, kind) {
    at = _kith_map_slot(map, key, kind, _kith_map_hash(key, kind))
    if at == 0 {
        return 0
    }
    _kith_map_unlink(map, at)
    return 1
}

func _kith_map_drop(map, key, kind) {
    at = _kith_map_slot(map, key, kind, _kith_map_hash(key, kind))
    if at == 0 {
        return 0
    }
    stored = _kith_map_unlink(map, at)
    if kind != 0 {
        _kith.release(stored)
    }
    return 1
}

func _kith_map_unlink(map, at) {
    entries = memory.read(map + 8)
    table = memory.read(map + 16)
    last = memory.read(map + 24) - 1
    entry = entries + ((memory.read(at) & 0xFFFFFFFF) - 1) * 24
    held = memory.read(entry + 8)
    memory.write(entry, 0)
    memory.write(map, memory.read(map) - 1)
    hole = (at - table) / 8
    slot = (hole + 1) & last
    stored = memory.read(table + slot * 8)
    while stored != 0 {
        home = memory.read(entries + ((stored & 0xFFFFFFFF) - 1) * 24) & last
        if ((slot - home) & last) >= ((slot - hole) & last) {
            memory.write(table + hole * 8, stored)
            hole = slot
        }
        slot = (slot + 1) & last
        stored = memory.read(table + slot * 8)
    }
    memory.write(table + hole * 8, 0)
    return held
}

func _kith_map_release(map, kind) {
    if map == 0 {
        return 0
    }
    if kind != 0 {
        used = memory.read(map + 32)
        entries = memory.read(map + 8)
        for i = 0 to used {
            if memory.read(entries + i * 24) != 0 {
                _kith.release(memory.read(entries + i * 24 + 8))
            }
        }
    }
    return _kith_map_free(map)
}

func _kith_map_free(map) {
    if map == 0 {
        return 0
    }
    if memory.read(map + 24) != 0 {
        memory.free(memory.read(map + 8))
        memory.free(memory.read(map + 16))
    }
    memory.free(map)
    return 0
}

func _kith_map_holds(map, value) {
    used = memory.read(map + 32)
    entries = memory.read(map + 8)
    for i = 0 to used {
        entry = entries + i * 24
        if memory.read(entry) != 0 && memory.read(entry + 16) == value {
            return 1
        }
    }
    return 0
}

func _kith_map_repeats(map) {
    if memory.read(map) < 2 {
        return 0
    }
    seen = int(memory.allocate(40))
    memory.clear(seen, 40)
    used = memory.read(map + 32)
    entries = memory.read(map + 8)
    result = 0
    for i = 0 to used {
        entry = entries + i * 24
        if memory.read(entry) != 0 {
            _kith_map_put(seen, memory.read(entry + 16), 0, 1)
        }
    }
    if memory.read(seen) != memory.read(map) {
        result = 1
    }
    _kith_map_free(seen)
    return result
}

func _kith_map_column(map, offset) {
    list = array(memory.read(map))
    used = memory.read(map + 32)
    entries = memory.read(map + 8)
    filled = 0
    for i = 0 to used {
        if memory.read(entries + i * 24) != 0 {
            list[filled] = memory.read(entries + i * 24 + offset)
            filled += 1
        }
    }
    return list
}
)KITH";

ExprPtr integer(std::int64_t value, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->type = ValueType::Integer;
    expression->pos = pos;
    expression->integer = value;
    return expression;
}

ExprPtr call(const char* name, const Type& type, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Call;
    expression->text = name;
    expression->type = type;
    expression->pos = pos;
    return expression;
}

ExprPtr wrapped(const char* name, const Type& type, ExprPtr value) {
    auto result = call(name, type, value->pos);
    result->arguments.push_back(std::move(value));
    return result;
}

ExprPtr access(const char* name, ExprPtr map, ExprPtr key) {
    auto result = call(name, ValueType::Integer, key->pos);
    const bool text = key->type == ValueType::String;
    const SourcePos pos = key->pos;
    result->arguments.push_back(std::move(map));
    result->arguments.push_back(std::move(key));
    result->arguments.push_back(integer(text ? 1 : 0, pos));
    return result;
}

ExprPtr literal(Expr& source) {
    auto result = call("_kith_map_from", ValueType::Map, source.pos);
    const bool text = !source.arguments.empty() &&
        source.arguments.front()->type == ValueType::String;
    for (std::size_t first = 0; first < 2; ++first) {
        auto list = std::make_unique<Expr>();
        list->kind = Expr::Kind::ArrayLiteral;
        list->type = listSharing(first == 1 ? source.type.element : source.type.key);
        list->pos = source.pos;
        for (std::size_t i = first; i < source.arguments.size(); i += 2)
            list->arguments.push_back(std::move(source.arguments[i]));
        result->arguments.push_back(std::move(list));
    }
    result->arguments.push_back(integer(text ? 1 : 0, source.pos));
    return result;
}

void lower(ExprPtr& expression) {
    if (!expression) return;
    lower(expression->left);
    lower(expression->right);
    for (auto& argument : expression->arguments) lower(argument);
    for (auto& part : expression->stringParts) lower(part.expression);

    const Type type = expression->type;
    auto& arguments = expression->arguments;
    if (expression->kind == Expr::Kind::Index && expression->left->type == ValueType::Map) {
        auto place = std::make_unique<Expr>();
        place->kind = Expr::Kind::String;
        place->type = ValueType::String;
        place->pos = expression->pos;
        place->stringParts.push_back({placeName(expression->left->pos), nullptr, expression->pos});
        auto read = access("_kith_map_read", std::move(expression->left),
                           std::move(expression->right));
        read->arguments.push_back(std::move(place));
        expression = wrapped("_kith.value", type, std::move(read));
        return;
    }
    if (expression->kind != Expr::Kind::Call) return;
    if (expression->text == "map.new") {
        expression = literal(*expression);
    } else if (expression->text == "map.has") {
        expression = access("_kith_map_has", std::move(arguments[0]), std::move(arguments[1]));
    } else if (expression->text == "map.remove" || expression->text == "map.drop") {
        expression = access(expression->text == "map.drop" ? "_kith_map_drop" : "_kith_map_remove",
                            std::move(arguments[0]), std::move(arguments[1]));
    } else if (expression->text == "map.get") {
        ExprPtr other = mapValueBits(std::move(arguments[2]), type);
        auto result = access("_kith_map_get", std::move(arguments[0]), std::move(arguments[1]));
        result->arguments.push_back(std::move(other));
        expression = wrapped("_kith.value", type, std::move(result));
    } else if (expression->text == "map.keys" || expression->text == "map.values") {
        arguments.push_back(integer(expression->text == "map.keys" ? 8 : 16, expression->pos));
        expression->text = "_kith_map_column";
    }
}

void lower(Stmt& statement) {
    const bool put = statement.target && statement.target->kind == Expr::Kind::Index &&
        statement.target->left->type == ValueType::Map;
    lower(statement.expression);
    if (put) {
        lower(statement.target->left);
        lower(statement.target->right);
        const ValueType stored = statement.target->left->type.elementType();
        auto result = access("_kith_map_put", std::move(statement.target->left),
                             std::move(statement.target->right));
        result->arguments.push_back(mapValueBits(std::move(statement.expression), stored));
        statement.expression = std::move(result);
        statement.target.reset();
        statement.kind = Stmt::Kind::Expression;
    } else {
        lower(statement.target);
    }
    for (auto& branch : statement.branches) lower(branch.condition);
}

bool onlyReads(const Expr& expression) {
    if (expression.type == ValueType::Map) return false;
    switch (expression.kind) {
        case Expr::Kind::Integer:
        case Expr::Kind::Float:
        case Expr::Kind::Name:
            return true;
        case Expr::Kind::String:
            for (const auto& part : expression.stringParts)
                if (part.expression && !onlyReads(*part.expression)) return false;
            return true;
        case Expr::Kind::Unary:
        case Expr::Kind::Member:
            return onlyReads(*expression.left);
        case Expr::Kind::Binary:
        case Expr::Kind::Index:
            return onlyReads(*expression.left) && onlyReads(*expression.right);
        case Expr::Kind::Call: {
            const bool pure = expression.text.rfind("math.", 0) == 0 ||
                expression.text == "int" || expression.text == "float";
            if (!pure) return false;
            for (const auto& argument : expression.arguments)
                if (!onlyReads(*argument)) return false;
            return true;
        }
        default:
            return false;
    }
}

bool mapPlace(const Expr& expression) {
    if (expression.kind == Expr::Kind::Name) return true;
    if (expression.kind == Expr::Kind::Member) return onlyReads(*expression.left);
    if (expression.kind == Expr::Kind::Index)
        return onlyReads(*expression.left) && onlyReads(*expression.right);
    return false;
}

class UpdateFinder {
public:
    UpdateFinder(const Expr& map, const Expr& key) : map_(map), key_(key) {}

    bool scan(ExprPtr& expression) {
        if (!expression) return true;
        Expr& value = *expression;
        const bool lookup = value.kind == Expr::Kind::Call && value.text == "map.get" &&
            value.arguments.size() == 3 && sameExpression(*value.arguments[0], map_) &&
            sameExpression(*value.arguments[1], key_) && onlyReads(*value.arguments[2]);
        const bool read = value.kind == Expr::Kind::Index && value.left->type == ValueType::Map &&
            sameExpression(*value.left, map_) && sameExpression(*value.right, key_);
        if (lookup || read) {
            if (found_) return false;
            found_ = &expression;
            fallback_ = lookup ? value.arguments[2].get() : nullptr;
            return true;
        }
        if (value.type == ValueType::Map) return false;
        switch (value.kind) {
            case Expr::Kind::Integer:
            case Expr::Kind::Float:
            case Expr::Kind::Name:
                return true;
            case Expr::Kind::String:
                for (auto& part : value.stringParts)
                    if (!scan(part.expression)) return false;
                return true;
            case Expr::Kind::Unary:
            case Expr::Kind::Member:
                return scan(value.left);
            case Expr::Kind::Binary:
            case Expr::Kind::Index:
                return scan(value.left) && scan(value.right);
            case Expr::Kind::Call:
                if (value.text.rfind("math.", 0) != 0 && value.text != "int" &&
                    value.text != "float")
                    return false;
                for (auto& argument : value.arguments)
                    if (!scan(argument)) return false;
                return true;
            default:
                return false;
        }
    }

    ExprPtr* found() const { return found_; }
    const Expr* fallback() const { return fallback_; }

private:
    const Expr& map_;
    const Expr& key_;
    ExprPtr* found_ = nullptr;
    const Expr* fallback_ = nullptr;
};

bool fuseUpdate(Function& function, Stmt& statement, int& next) {
    if (statement.kind != Stmt::Kind::Assign || !statement.target ||
        statement.target->kind != Expr::Kind::Index ||
        statement.target->left->type != ValueType::Map)
        return false;
    Expr& map = *statement.target->left;
    Expr& key = *statement.target->right;
    const ValueType stored = map.type.elementType().kind;
    if ((stored != ValueType::Integer && stored != ValueType::Float) || !mapPlace(map) ||
        !onlyReads(key) || (key.type != ValueType::Integer && key.type != ValueType::String))
        return false;
    UpdateFinder finder(map, key);
    if (!finder.scan(statement.expression) || !finder.found()) return false;

    const SourcePos pos = statement.pos;
    const std::string name = "_kith_value_slot_" + std::to_string(next++);
    build::addVariable(function, name, ValueType::Integer);
    ExprPtr slot;
    if (const Expr* fallback = finder.fallback()) {
        slot = access("_kith_map_value_or", cloneExpr(map), cloneExpr(key));
        slot->arguments.push_back(mapValueBits(cloneExpr(*fallback), stored));
    } else {
        auto place = std::make_unique<Expr>();
        place->kind = Expr::Kind::String;
        place->type = ValueType::String;
        place->pos = map.pos;
        place->stringParts.push_back({placeName(map.pos), nullptr, map.pos});
        slot = access("_kith_map_value_at", cloneExpr(map), cloneExpr(key));
        slot->arguments.push_back(std::move(place));
    }
    ExprPtr current = build::callWith("memory.read", ValueType::Integer, pos,
                                      build::variable(name, ValueType::Integer, pos));
    if (stored == ValueType::Float) current = wrapped("_kith.value", ValueType::Float, std::move(current));
    *finder.found() = std::move(current);
    auto write = std::make_unique<Stmt>();
    write->kind = Stmt::Kind::Expression;
    write->pos = pos;
    write->expression = build::callWith("memory.write", ValueType::Integer, pos,
        build::variable(name, ValueType::Integer, pos),
        mapValueBits(std::move(statement.expression), stored));
    auto start = std::make_unique<Stmt>();
    start->kind = Stmt::Kind::Assign;
    start->pos = pos;
    start->name = name;
    start->expression = std::move(slot);
    statement.kind = Stmt::Kind::Block;
    statement.target.reset();
    statement.expression.reset();
    statement.body.clear();
    statement.body.push_back(std::move(start));
    statement.body.push_back(std::move(write));
    return true;
}

void hideMap(Type& type) {
    if (type == ValueType::Map) type.kind = ValueType::Array;
}
}

ExprPtr mapValueBits(ExprPtr value, ValueType stored) {
    if (stored == ValueType::Float && value->type == ValueType::Integer)
        value = wrapped("float", ValueType::Float, std::move(value));
    return wrapped("_kith.bits", ValueType::Integer, std::move(value));
}

const char* mapRuntimeSource() {
    return kMapRuntime;
}

void addMapRuntime(Program& program, Diagnostics& diagnostics, bool declarationsOnly) {
    bool used = false;
    const auto look = [&](const Expr& expression) {
        const bool textKey = expression.kind == Expr::Kind::Index &&
            expression.right->kind == Expr::Kind::String;
        used = used || textKey || (expression.kind == Expr::Kind::Call &&
                                   expression.text.rfind("map.", 0) == 0);
    };
    const auto lookAll = [&](const std::vector<std::shared_ptr<Expr>>& defaults) {
        for (const auto& value : defaults)
            if (value) visitExpressions(*value, look);
    };
    for (const auto& function : program.functions) {
        visitAllExpressions(function.body, look);
        lookAll(function.defaults);
    }
    for (const auto& definition : program.structs) lookAll(definition.defaults);
    if (!used) return;
    Parser parser("<map>", kMapRuntime, diagnostics);
    Program runtime = parser.parse(false);
    for (auto& function : runtime.functions) {
        if (declarationsOnly) function.body.clear();
        program.functions.push_back(std::move(function));
    }
}

void lowerMaps(Program& program) {
    int next = 0;
    for (auto& function : program.functions)
        visitStatements(function.body, [&](const Stmt& statement) {
            Stmt& place = const_cast<Stmt&>(statement);
            if (!fuseUpdate(function, place, next)) lower(place);
        });
    for (auto& function : program.functions) {
        visitAllExpressions(function.body, [](const Expr& expression) {
            hideMap(const_cast<Expr&>(expression).type);
        });
        for (auto& type : function.slotTypes) hideMap(type);
        for (auto& type : function.parameterTypes) hideMap(type);
        hideMap(function.returnType);
    }
    for (auto& definition : program.structs)
        for (auto& type : definition.fieldTypes) hideMap(type);
}
}
