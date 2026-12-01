#include "linux_memory.hpp"
#include "../core/builtins.hpp"
#include "../core/target.hpp"
#include "../frontend/ast_walk.hpp"
#include "../frontend/parser.hpp"

namespace kith {
namespace {
const char* const kSharedRuntime = R"KITH(
func _kith_load(path) {
    fd = _kith.syscall(2, path, 0x80000, 0, 0, 0, 0)
    if fd < 0 {
        return 0
    }
    size = 65536
    block = _kith.syscall(9, 0, size, 3, 0x22, -1, 0)
    if block == -1 {
        _kith.syscall(3, fd, 0, 0, 0, 0, 0)
        return 0
    }
    used = 16
    while true {
        if size - used < 4097 {
            grown = _kith.syscall(25, block, size, size * 2, 1, 0, 0)
            if grown == -1 {
                break
            }
            block = grown
            size *= 2
        }
        got = _kith.syscall(0, fd, block + used, size - used - 1, 0, 0, 0)
        if got <= 0 {
            break
        }
        used += got
    }
    _kith.syscall(3, fd, 0, 0, 0, 0, 0)
    memory.write(block, size)
    return block
}

func _kith_unload(block) {
    if block != 0 {
        _kith.syscall(11, block, memory.read(block), 0, 0, 0, 0)
    }
    return 0
}

func _kith_hex_digit(byte) {
    match byte {
        48 to 58 { return byte - 48 }
        97 to 103 { return byte - 87 }
        65 to 71 { return byte - 55 }
        else { return -1 }
    }
    return -1
}

func _kith_hex(at) {
    value = 0
    digit = _kith_hex_digit(memory.read8(at))
    while digit >= 0 {
        value = (value << 4) | digit
        at += 1
        digit = _kith_hex_digit(memory.read8(at))
    }
    return value
}

func _kith_skip(at, stop) {
    byte = memory.read8(at)
    while byte != 0 && byte != stop {
        at += 1
        byte = memory.read8(at)
    }
    return at
}

func _kith_memory_info(address) {
    block = _kith_load("/proc/self/maps")
    if block == 0 {
        return 0
    }
    result = 0
    line = block + 16
    while memory.read8(line) != 0 {
        dash = _kith_skip(line, 45)
        if address >= _kith_hex(line) && address < _kith_hex(dash + 1) {
            flags = _kith_skip(dash, 32) + 1
            readable = memory.read8(flags) == 114
            writable = memory.read8(flags + 1) == 119
            runnable = memory.read8(flags + 2) == 120
            result = 1
            if readable { result = 2 }
            if writable { result = 4 }
            if runnable {
                result = 16
                if readable { result = 32 }
                if writable { result = 64 }
            }
            break
        }
        line = _kith_skip(line, 10)
        if memory.read8(line) == 10 { line += 1 }
    }
    _kith_unload(block)
    return result
}
)KITH";

const char* const kProcessRuntime = R"KITH(
func _kith_process_record(handle) {
    if handle < 1 || handle > 64 {
        return 0
    }
    record = _kith.table() + (handle - 1) * 24
    if memory.read(record) == 0 {
        return 0
    }
    return record
}

func _kith_process_alive(record) {
    return _kith.syscall(424, memory.read(record + 16), 0, 0, 0, 0, 0) == 0
}

func _kith_process_move(call, pid, address, buffer, bytes) {
    if bytes <= 0 {
        return 0
    }
    vectors = int(memory.allocate(32))
    memory.write(vectors, buffer)
    memory.write(vectors + 8, bytes)
    memory.write(vectors + 16, address)
    memory.write(vectors + 24, bytes)
    moved = _kith.syscall(call, pid, vectors, 1, vectors + 16, 1, 0)
    memory.free(vectors)
    return moved
}

func _kith_process_load(handle, address, width) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    cell = int(memory.allocate(8))
    memory.write(cell, 0)
    moved = _kith_process_move(310, memory.read(record), address, cell, width)
    value = memory.read(cell)
    memory.free(cell)
    if moved != width {
        return 0
    }
    return value
}

func _kith_process_write_bytes(handle, address, buffer, bytes) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    if !_kith_process_alive(record) {
        return 0
    }
    return _kith_process_move(311, memory.read(record), address, buffer, bytes) == bytes
}

func _kith_process_read_bytes(handle, address, buffer, bytes) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    if _kith_process_move(310, memory.read(record), address, buffer, bytes) != bytes {
        return 0
    }
    return bytes
}

func _kith_process_save(handle, address, value, width) {
    cell = int(memory.allocate(8))
    memory.write(cell, value)
    done = _kith_process_write_bytes(handle, address, cell, width)
    memory.free(cell)
    return done
}

func _kith_process_width(handle) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 8
    }
    return memory.read(record + 8)
}

func _kith_process_read8(handle, address) {
    return _kith_process_load(handle, address, 1)
}

func _kith_process_read16(handle, address) {
    return _kith_process_load(handle, address, 2)
}

func _kith_process_read32(handle, address) {
    return _kith_process_load(handle, address, 4)
}

func _kith_process_read64(handle, address) {
    return _kith_process_load(handle, address, 8)
}

func _kith_process_read_auto(handle, address) {
    return _kith_process_load(handle, address, _kith_process_width(handle))
}

func _kith_process_read_float(handle, address) {
    return _kith.value32(_kith_process_load(handle, address, 4))
}

func _kith_process_read_double(handle, address) {
    return _kith.value(_kith_process_load(handle, address, 8))
}

func _kith_process_write8(handle, address, value) {
    return _kith_process_save(handle, address, value, 1)
}

func _kith_process_write16(handle, address, value) {
    return _kith_process_save(handle, address, value, 2)
}

func _kith_process_write32(handle, address, value) {
    return _kith_process_save(handle, address, value, 4)
}

func _kith_process_write64(handle, address, value) {
    return _kith_process_save(handle, address, value, 8)
}

func _kith_process_write_auto(handle, address, value) {
    width = _kith_process_width(handle)
    if !_kith_process_save(handle, address, value, width) {
        return 0
    }
    if width == 4 {
        return value & 0xFFFFFFFF
    }
    return value
}

func _kith_process_write_float(handle, address, value) {
    value = value * 1.0
    return _kith_process_save(handle, address, _kith.bits32(value), 4)
}

func _kith_process_write_double(handle, address, value) {
    value = value * 1.0
    return _kith_process_save(handle, address, _kith.bits(value), 8)
}

func _kith_base_name(text) {
    at = _kith.bits(text)
    start = at
    byte = memory.read8(at)
    while byte != 0 {
        at += 1
        if byte == 47 || byte == 92 {
            start = at
        }
        byte = memory.read8(at)
    }
    return memory.read_string(start)
}

func _kith_process_text(pid, file) {
    block = _kith_load("/proc/{pid}/{file}")
    if block == 0 {
        return ""
    }
    end = _kith_skip(block + 16, 10)
    memory.write8(end, 0)
    text = memory.read_string(block + 16)
    _kith_unload(block)
    return text
}

func _kith_process_path(pid) {
    buffer = int(memory.allocate(4097))
    memory.clear(buffer, 4097)
    _kith.syscall(89, "/proc/{pid}/exe", buffer, 4096, 0, 0, 0)
    path = memory.read_string(buffer)
    memory.free(buffer)
    return path
}

func _kith_process_name(pid) {
    short = _kith_process_text(pid, "comm")
    if short.length < 15 {
        return short
    }
    name = _kith_base_name(_kith_process_path(pid))
    if string.starts_with(name, short) {
        return name
    }
    name = _kith_base_name(_kith_process_text(pid, "cmdline"))
    if string.starts_with(name, short) {
        return name
    }
    return short
}

func _kith_same_name(a, b) {
    return string.lower(a) == string.lower(b)
}

func _kith_process_matches(pid, name) {
    if _kith_same_name(_kith_process_name(pid), name) {
        return 1
    }
    if _kith_same_name(_kith_base_name(_kith_process_path(pid)), name) {
        return 1
    }
    return _kith_same_name(_kith_base_name(_kith_process_text(pid, "cmdline")), name)
}

func _kith_process_id(name) {
    name = string.concat(name, "")
    if name == "" {
        return 0
    }
    for entry in file.list("/proc") {
        pid = string.parse_int(entry)
        if pid > 0 {
            if _kith_process_matches(pid, name) {
                return pid
            }
        }
    }
    return 0
}

func _kith_process_list() {
    names = []
    for entry in file.list("/proc") {
        pid = string.parse_int(entry)
        if pid > 0 {
            name = _kith_process_name(pid)
            if name.length > 0 {
                names = array.push(names, name)
            }
        }
    }
    return names
}

func _kith_process_readable(pid) {
    block = _kith_load("/proc/{pid}/maps")
    if block == 0 {
        return 0
    }
    cell = int(memory.allocate(8))
    found = 0
    line = block + 16
    while memory.read8(line) != 0 {
        flags = _kith_skip(line, 32) + 1
        if memory.read8(flags) == 114 {
            found = _kith_process_move(310, pid, _kith_hex(line), cell, 1) == 1
            break
        }
        line = _kith_skip(line, 10)
        if memory.read8(line) == 10 { line += 1 }
    }
    memory.free(cell)
    _kith_unload(block)
    return found
}

func _kith_process_pointer_width(pid) {
    fd = _kith.syscall(2, "/proc/{pid}/exe", 0x80000, 0, 0, 0, 0)
    if fd < 0 {
        return 8
    }
    cell = int(memory.allocate(8))
    memory.write(cell, 0)
    _kith.syscall(0, fd, cell, 5, 0, 0, 0)
    _kith.syscall(3, fd, 0, 0, 0, 0, 0)
    class = memory.read8(cell + 4)
    memory.free(cell)
    if class == 1 {
        return 4
    }
    return 8
}

func _kith_process_open_by_id(pid) {
    if pid <= 0 {
        return 0
    }
    fd = _kith.syscall(434, pid, 0, 0, 0, 0, 0)
    if fd < 0 {
        return 0
    }
    if _kith_process_readable(pid) {
        for i = 0 to 64 {
            record = _kith.table() + i * 24
            if memory.read(record) == 0 {
                memory.write(record, pid)
                memory.write(record + 8, _kith_process_pointer_width(pid))
                memory.write(record + 16, fd)
                return i + 1
            }
        }
    }
    _kith.syscall(3, fd, 0, 0, 0, 0, 0)
    return 0
}

func _kith_process_open_by_name(name) {
    name = string.concat(name, "")
    return _kith_process_open_by_id(_kith_process_id(name))
}

func _kith_process_close(handle) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    _kith.syscall(3, memory.read(record + 16), 0, 0, 0, 0, 0)
    memory.write(record, 0)
    return 1
}

func _kith_process_kill(handle) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    return _kith.syscall(424, memory.read(record + 16), 9, 0, 0, 0, 0) == 0
}
)KITH" R"KITH(
func _kith_process_region(handle, name, main, want_size) {
    record = _kith_process_record(handle)
    if record == 0 {
        return 0
    }
    pid = memory.read(record)
    block = _kith_load("/proc/{pid}/maps")
    if block == 0 {
        return 0
    }
    wanted = ""
    if main {
        wanted = _kith_process_path(pid)
    }
    base = 0
    last = 0
    line = block + 16
    while memory.read8(line) != 0 {
        dash = _kith_skip(line, 45)
        next = _kith_skip(line, 10)
        if memory.read8(next) == 10 {
            memory.write8(next, 0)
            next += 1
        }
        path = _kith_skip(line, 47)
        if memory.read8(path) == 47 {
            text = memory.read_string(path)
            same = 0
            if main {
                same = text == wanted
            } else {
                same = _kith_same_name(_kith_base_name(text), name)
            }
            if same {
                if base == 0 {
                    base = _kith_hex(line)
                }
                last = _kith_hex(dash + 1)
            }
        }
        line = next
    }
    _kith_unload(block)
    if want_size {
        return last - base
    }
    return base
}

func _kith_process_module(handle, name) {
    name = string.concat(name, "")
    return _kith_process_region(handle, name, 0, 0)
}

func _kith_process_module_size(handle, name) {
    name = string.concat(name, "")
    return _kith_process_region(handle, name, 0, 1)
}

func _kith_process_main_module(handle) {
    return _kith_process_region(handle, "", 1, 0)
}

func _kith_pattern(pattern) {
    bytes = []
    at = _kith.bits(pattern)
    byte = memory.read8(at)
    while byte != 0 && bytes.length < 64 {
        if byte == 32 || byte == 9 {
            at += 1
        } elif byte == 63 {
            bytes = array.push(bytes, -1)
            at += 1
            if memory.read8(at) == 63 {
                at += 1
            }
        } else {
            high = _kith_hex_digit(byte)
            if high < 0 {
                return array(0)
            }
            low = _kith_hex_digit(memory.read8(at + 1))
            if low < 0 {
                return array(0)
            }
            bytes = array.push(bytes, high * 16 + low)
            at += 2
        }
        byte = memory.read8(at)
    }
    return bytes
}

func _kith_scan(buffer, size, bytes) {
    for start = 0 to size - bytes.length + 1 {
        i = 0
        while i < bytes.length {
            if bytes[i] >= 0 && bytes[i] != memory.read8(buffer + start + i) {
                break
            }
            i += 1
        }
        if i == bytes.length {
            return start
        }
    }
    return -1
}

func _kith_memory_find(handle, base, size, pattern) {
    record = _kith_process_record(handle)
    bytes = _kith_pattern(pattern)
    if record == 0 || bytes.length == 0 || size < bytes.length || size > 0x10000000 {
        return 0
    }
    buffer = int(memory.allocate(size))
    at = 0
    found = 0
    while at < size && found == 0 {
        got = _kith_process_move(310, memory.read(record), base + at, buffer, size - at)
        if got > 0 {
            hit = _kith_scan(buffer, got, bytes)
            if hit >= 0 {
                found = base + at + hit
            }
            at += got
        } else {
            at += 4096 - ((base + at) & 4095)
        }
    }
    memory.free(buffer)
    return found
}
)KITH";

bool usesMemoryInfo(const Program& program) {
    bool used = false;
    for (const auto& function : program.functions)
        visitAllExpressions(function.body, [&](const Expr& expression) {
            used = used || expression.text == "memory.info";
        });
    return used;
}

void addRuntime(Program& program, const char* source, Diagnostics& diagnostics) {
    Parser parser("<linux>", source, diagnostics);
    Program runtime = parser.parse(false);
    for (auto& function : runtime.functions) program.functions.push_back(std::move(function));
}

std::string replacement(const Expr& call, const Program& program) {
    if (call.text == "memory.info") return "_kith_memory_info";
    const bool array = !call.arguments.empty() &&
        call.arguments.front()->type == ValueType::Array &&
        (call.text == "read" || call.text == "write");
    if (array) return {};
    bool declared = false;
    for (const auto& function : program.functions)
        declared = declared || function.name == call.text;
    const BuiltinOp op =
        lookupProcessBuiltin(call.text, program.modules.count("process") != 0, declared).op;
    return op == BuiltinOp::None ? std::string() : std::string("_") + processHelperSymbol(op);
}

void lowerCall(Expr& expression, const Program& program) {
    if (expression.kind != Expr::Kind::Call) return;
    const std::string name = replacement(expression, program);
    if (name.empty()) return;
    if (expression.type != ValueType::Pointer) {
        expression.text = name;
        return;
    }
    auto call = std::make_unique<Expr>();
    call->kind = Expr::Kind::Call;
    call->type = ValueType::Integer;
    call->pos = expression.pos;
    call->text = name;
    call->arguments = std::move(expression.arguments);
    expression.text = "_kith.value";
    expression.arguments.clear();
    expression.arguments.push_back(std::move(call));
}
}

void addLinuxMemory(Program& program, Diagnostics& diagnostics) {
    if (!portableTarget()) return;
    const bool process = program.modules.count("process") != 0;
    if (process || usesMemoryInfo(program)) addRuntime(program, kSharedRuntime, diagnostics);
    if (process) addRuntime(program, kProcessRuntime, diagnostics);
}

void lowerLinuxMemory(Program& program) {
    if (!portableTarget()) return;
    for (auto& function : program.functions)
        visitAllExpressions(function.body, [&](const Expr& expression) {
            lowerCall(const_cast<Expr&>(expression), program);
        });
    program.modules.erase("process");
}
}
