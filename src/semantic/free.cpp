#include "free.hpp"
#include "../frontend/ast_walk.hpp"
#include "../frontend/parser.hpp"
#include "liveness.hpp"

namespace kith {
namespace {
const char* const kSeenRuntime = R"KITH(
func _kith_seen_slot(value, size) {
    return ((value >>> 4) * 0x9E3779B97F4A7C15 >>> 32) & (size - 1)
}

func _kith_seen_new() {
    seen = int(memory.allocate(24))
    table = int(memory.allocate(512))
    memory.clear(table, 512)
    memory.write(seen, table)
    memory.write(seen + 8, 64)
    memory.write(seen + 16, 0)
    return seen
}

func _kith_seen_put(table, size, value) {
    slot = _kith_seen_slot(value, size)
    while true {
        held = memory.read(table + slot * 8)
        if held == value {
            return 0
        }
        if held == 0 {
            memory.write(table + slot * 8, value)
            return 1
        }
        slot = (slot + 1) & (size - 1)
    }
    return 0
}

func _kith_seen_grow(seen) {
    old = memory.read(seen)
    size = memory.read(seen + 8)
    bigger = size * 2
    table = int(memory.allocate(bigger * 8))
    memory.clear(table, bigger * 8)
    for i = 0 to size {
        value = memory.read(old + i * 8)
        if value != 0 {
            _kith_seen_put(table, bigger, value)
        }
    }
    memory.free(old)
    memory.write(seen, table)
    memory.write(seen + 8, bigger)
    return 0
}

func _kith_seen_add(seen, value) {
    if value == 0 {
        return 0
    }
    size = memory.read(seen + 8)
    if _kith_seen_put(memory.read(seen), size, value) == 0 {
        return 0
    }
    count = memory.read(seen + 16) + 1
    memory.write(seen + 16, count)
    if count * 2 > size {
        _kith_seen_grow(seen)
    }
    return 1
}

func _kith_seen_drop(seen) {
    memory.free(memory.read(seen))
    memory.free(seen)
    return 0
}

func _kith_list_holds(list, value) {
    items = memory.read(list + 8)
    count = memory.read(list)
    for i = 0 to count {
        if memory.read(items + i * 8) == value {
            return 1
        }
    }
    return 0
}

func _kith_list_repeats(list) {
    count = memory.read(list)
    if count < 2 {
        return 0
    }
    items = memory.read(list + 8)
    seen = _kith_seen_new()
    result = 0
    for i = 0 to count {
        row = memory.read(items + i * 8)
        if row != 0 && _kith_seen_add(seen, row) == 0 {
            result = 1
        }
    }
    _kith_seen_drop(seen)
    return result
}

func _kith_list_shares(list, other) {
    if other == 0 {
        return 0
    }
    seen = _kith_seen_new()
    items = memory.read(list + 8)
    count = memory.read(list)
    for i = 0 to count {
        _kith_seen_add(seen, memory.read(items + i * 8))
    }
    result = 0
    others = memory.read(other + 8)
    total = memory.read(other)
    for i = 0 to total {
        row = memory.read(others + i * 8)
        if row != 0 && _kith_seen_add(seen, row) == 0 {
            result = 1
        }
    }
    _kith_seen_drop(seen)
    return result
}
)KITH";

void checkFunction(const Function& function, Diagnostics& diagnostics) {
    bool frees = false;
    visitAllExpressions(function.body, [&](const Expr& expression) {
        frees = frees || isFree(expression);
    });
    if (!frees) return;
    Liveness liveness = findLiveness(function, false);
    visitStatements(function.body, [&](const Stmt& statement) {
        if (statement.kind != Stmt::Kind::Expression || !statement.expression ||
            !isFree(*statement.expression) || statement.expression->arguments.empty())
            return;
        const Expr& value = *statement.expression->arguments.front();
        if (value.kind != Expr::Kind::Name || !liveness.after[&statement].count(value.text))
            return;
        diagnostics.error(statement.pos, "K271",
            "'" + value.text + "' may be used again after free " + value.text + ".",
            "Give " + value.text + " a new value before its next use, or free it after its "
                "last use.");
    });
}
}

bool isFree(const Expr& expression) {
    return expression.kind == Expr::Kind::Call && expression.text == "free";
}

const char* seenRuntimeSource() {
    return kSeenRuntime;
}

void addFreeRuntime(Program& program, Diagnostics& diagnostics, bool declarationsOnly) {
    bool used = false;
    for (const auto& function : program.functions) {
        visitAllExpressions(function.body, [&](const Expr& expression) {
            used = used || isFree(expression);
        });
        visitStatements(function.body, [&](const Stmt& statement) {
            used = used || statement.together;
        });
    }
    if (!used) return;
    Parser parser("<free>", kSeenRuntime, diagnostics);
    Program runtime = parser.parse(false);
    for (auto& function : runtime.functions) {
        if (declarationsOnly) function.body.clear();
        program.functions.push_back(std::move(function));
    }
}

void checkFreedUses(const Program& program, Diagnostics& diagnostics) {
    for (const auto& function : program.functions) checkFunction(function, diagnostics);
}
}
