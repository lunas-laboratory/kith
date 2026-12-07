#include "library.hpp"
#include "../frontend/ast_walk.hpp"
#include "../frontend/parser.hpp"
#include "analyzer.hpp"
#include "free.hpp"
#include "build_ast.hpp"
#include "maps.hpp"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace kith {
namespace {
const char* const kListRuntime = R"KITH(
func _kith_list_room(list, needed) {
    items = memory.read(list + 8)
    room = memory.read(list + 16)
    if room >= needed {
        return items
    }
    next = room * 2 + 4
    if next < needed {
        next = needed
    }
    fresh = 0
    if items == list + 24 {
        fresh = int(memory.allocate(next * 8))
        memory.copy(fresh, items, memory.read(list) * 8)
    } else {
        fresh = int(memory.resize(items, next * 8))
    }
    memory.write(list + 8, fresh)
    memory.write(list + 16, next)
    return fresh
}

func _kith_list_insert(list, at, value, place) {
    count = memory.read(list)
    if at < 0 || at > count {
        _kith.fail(string.concat(place, ": error: cannot insert at list position {at} in a list of length {count}\n  help: Check the position against .length before inserting.\n"))
    }
    items = _kith_list_room(list, count + 1)
    i = count
    while i > at {
        memory.write(items + i * 8, memory.read(items + i * 8 - 8))
        i -= 1
    }
    memory.write(items + at * 8, value)
    memory.write(list, count + 1)
    return list
}

func _kith_list_take(list, at, place) {
    count = memory.read(list)
    if at < 0 || at >= count {
        _kith.fail(string.concat(place, ": error: list position {at} is outside the list of length {count}\n  help: Check the position against .length before removing.\n"))
    }
    items = memory.read(list + 8)
    value = memory.read(items + at * 8)
    last = count - 1
    i = at
    while i < last {
        memory.write(items + i * 8, memory.read(items + i * 8 + 8))
        i += 1
    }
    memory.write(list, last)
    return value
}

func _kith_list_reverse(list) {
    low = memory.read(list + 8)
    high = low + (memory.read(list) - 1) * 8
    while low < high {
        first = memory.read(low)
        memory.write(low, memory.read(high))
        memory.write(high, first)
        low += 8
        high -= 8
    }
    return list
}

func _kith_text_order(a, b) {
    if a == b {
        return 0
    }
    while true {
        x = memory.read8(a)
        y = memory.read8(b)
        if x != y {
            return x - y
        }
        if x == 0 {
            return 0
        }
        a += 1
        b += 1
    }
    return 0
}

func _kith_list_find(list, value, kind) {
    count = memory.read(list)
    items = memory.read(list + 8)
    i = 0
    if kind == 1 {
        wanted = _kith.value(value)
        while i < count {
            if _kith.value(memory.read(items + i * 8)) == wanted {
                return i
            }
            i += 1
        }
        return -1
    }
    if kind == 2 {
        while i < count {
            if _kith_text_order(memory.read(items + i * 8), value) == 0 {
                return i
            }
            i += 1
        }
        return -1
    }
    while i < count {
        if memory.read(items + i * 8) == value {
            return i
        }
        i += 1
    }
    return -1
}

func _kith_sort_flip(items, count) {
    at = items
    end = items + count * 8
    while at < end {
        bits = memory.read(at)
        memory.write(at, bits ^ ((bits >> 63) >>> 1))
        at += 8
    }
    return 0
}

func _kith_sort_insert(items, low, high) {
    i = low + 1
    while i < high {
        value = memory.read(items + i * 8)
        j = i
        while j > low && memory.read(items + j * 8 - 8) > value {
            memory.write(items + j * 8, memory.read(items + j * 8 - 8))
            j -= 1
        }
        memory.write(items + j * 8, value)
        i += 1
    }
    return 0
}

func _kith_sort_radix(items, count) {
    counts = int(memory.allocate(16384))
    memory.clear(counts, 16384)
    sign = 0x8000000000000000
    at = items
    end = items + count * 8
    while at < end {
        key = memory.read(at) ^ sign
        slot = counts + (key & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 2048 + ((key >>> 8) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 4096 + ((key >>> 16) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 6144 + ((key >>> 24) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 8192 + ((key >>> 32) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 10240 + ((key >>> 40) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 12288 + ((key >>> 48) & 255) * 8
        memory.write(slot, memory.read(slot) + 1)
        slot = counts + 14336 + (key >>> 56) * 8
        memory.write(slot, memory.read(slot) + 1)
        at += 8
    }
    spare = int(memory.allocate(count * 8))
    source = items
    target = spare
    round = 0
    while round < 8 {
        table = counts + round * 2048
        shift = round * 8
        first = ((memory.read(source) ^ sign) >>> shift) & 255
        if memory.read(table + first * 8) != count {
            total = 0
            digit = 0
            while digit < 256 {
                slot = table + digit * 8
                here = memory.read(slot)
                memory.write(slot, total)
                total += here
                digit += 1
            }
            at = source
            end = source + count * 8
            while at < end {
                value = memory.read(at)
                slot = table + (((value ^ sign) >>> shift) & 255) * 8
                place = memory.read(slot)
                memory.write(target + place * 8, value)
                memory.write(slot, place + 1)
                at += 8
            }
            swap = source
            source = target
            target = swap
        }
        round += 1
    }
    if source != items {
        memory.copy(items, source, count * 8)
    }
    memory.free(spare)
    memory.free(counts)
    return 0
}

func _kith_sort_quick(items, low, high, depth) {
    while high - low > 24 {
        if depth == 0 {
            _kith_sort_radix(items + low * 8, high - low)
            return 0
        }
        depth -= 1
        a = memory.read(items + low * 8)
        b = memory.read(items + (low + (high - low) / 2) * 8)
        c = memory.read(items + high * 8 - 8)
        if a > b {
            swap = a
            a = b
            b = swap
        }
        if b > c {
            b = c
        }
        if a > b {
            b = a
        }
        i = low - 1
        j = high
        while true {
            i += 1
            while memory.read(items + i * 8) < b {
                i += 1
            }
            j -= 1
            while memory.read(items + j * 8) > b {
                j -= 1
            }
            if i >= j {
                break
            }
            swap = memory.read(items + i * 8)
            memory.write(items + i * 8, memory.read(items + j * 8))
            memory.write(items + j * 8, swap)
        }
        if j + 1 - low < high - j - 1 {
            _kith_sort_quick(items, low, j + 1, depth)
            low = j + 1
        } else {
            _kith_sort_quick(items, j + 1, high, depth)
            high = j + 1
        }
    }
    _kith_sort_insert(items, low, high)
    return 0
}

func _kith_sort_texts(items, count) {
    start = 0
    while start < count {
        stop = start + 16
        if stop > count {
            stop = count
        }
        i = start + 1
        while i < stop {
            value = memory.read(items + i * 8)
            j = i
            while j > start && _kith_text_order(memory.read(items + j * 8 - 8), value) > 0 {
                memory.write(items + j * 8, memory.read(items + j * 8 - 8))
                j -= 1
            }
            memory.write(items + j * 8, value)
            i += 1
        }
        start = stop
    }
    if count <= 16 {
        return 0
    }
    spare = int(memory.allocate(count * 8))
    source = items
    target = spare
    width = 16
    while width < count {
        start = 0
        while start < count {
            middle = start + width
            if middle > count {
                middle = count
            }
            stop = middle + width
            if stop > count {
                stop = count
            }
            left = start
            right = middle
            out = start
            while left < middle && right < stop {
                first = memory.read(source + left * 8)
                second = memory.read(source + right * 8)
                if _kith_text_order(second, first) < 0 {
                    memory.write(target + out * 8, second)
                    right += 1
                } else {
                    memory.write(target + out * 8, first)
                    left += 1
                }
                out += 1
            }
            while left < middle {
                memory.write(target + out * 8, memory.read(source + left * 8))
                left += 1
                out += 1
            }
            while right < stop {
                memory.write(target + out * 8, memory.read(source + right * 8))
                right += 1
                out += 1
            }
            start = stop
        }
        swap = source
        source = target
        target = swap
        width *= 2
    }
    if source != items {
        memory.copy(items, source, count * 8)
    }
    memory.free(spare)
    return 0
}

func _kith_list_sort(list, kind) {
    count = memory.read(list)
    if count < 2 {
        return list
    }
    items = memory.read(list + 8)
    if kind == 2 {
        _kith_sort_texts(items, count)
        return list
    }
    if kind == 1 {
        _kith_sort_flip(items, count)
    }
    if count >= 4096 {
        _kith_sort_radix(items, count)
    } else {
        depth = 0
        size = count
        while size > 1 {
            depth += 2
            size = size >>> 1
        }
        _kith_sort_quick(items, 0, count, depth)
    }
    if kind == 1 {
        _kith_sort_flip(items, count)
    }
    return list
}
)KITH";

const char* const kFormatRuntime = R"KITH(
func _kith_fmt_reverse(buffer, low, high) {
    high -= 1
    while low < high {
        first = memory.read8(buffer + low)
        memory.write8(buffer + low, memory.read8(buffer + high))
        memory.write8(buffer + high, first)
        low += 1
        high -= 1
    }
    return 0
}

func _kith_fmt_whole(buffer, at, value, kind) {
    start = at
    if kind <= 1 {
        if value > 0 {
            value = -value
        }
        while true {
            memory.write8(buffer + at, 48 - value % 10)
            at += 1
            value = value / 10
            if value == 0 {
                break
            }
        }
    } else {
        shift = 4
        mask = 15
        letters = 87
        if kind == 3 {
            letters = 55
        } elif kind == 4 {
            shift = 1
            mask = 1
        } elif kind == 5 {
            shift = 3
            mask = 7
        }
        while true {
            digit = value & mask
            if digit < 10 {
                memory.write8(buffer + at, 48 + digit)
            } else {
                memory.write8(buffer + at, letters + digit)
            }
            at += 1
            value = value >>> shift
            if value == 0 {
                break
            }
        }
    }
    _kith_fmt_reverse(buffer, start, at)
    return at
}

func _kith_fmt_group(buffer, whole, size) {
    commas = (whole - 1) / 3
    if commas <= 0 {
        return size
    }
    at = size - 1
    while at >= whole {
        memory.write8(buffer + at + commas, memory.read8(buffer + at))
        at -= 1
    }
    read = whole - 1
    write = whole - 1 + commas
    placed = 0
    while read >= 0 {
        memory.write8(buffer + write, memory.read8(buffer + read))
        write -= 1
        read -= 1
        placed += 1
        if placed % 3 == 0 && read >= 0 {
            memory.write8(buffer + write, 44)
            write -= 1
        }
    }
    return size + commas
}

func _kith_fmt_zeros(buffer, at, count) {
    repeat count {
        memory.write8(buffer + at, 48)
        at += 1
    }
    return at
}

func _kith_fmt_fixed(buffer, at, x, digits) {
    if x > 1.7976931348623157e308 {
        memory.write8(buffer + at, 105)
        memory.write8(buffer + at + 1, 110)
        memory.write8(buffer + at + 2, 102)
        return at + 3
    }
    if x >= 1000000000000000000.0 {
        bits = _kith.bits(x)
        shift = ((bits >>> 52) & 2047) - 1075
        significand = (bits & 0x000FFFFFFFFFFFFF) | 0x0010000000000000
        limbs = int(memory.allocate(320))
        memory.write(limbs, significand % 1000000000)
        memory.write(limbs + 8, significand / 1000000000)
        count = 2
        while shift > 0 {
            step = 29
            if shift < 29 {
                step = shift
            }
            shift -= step
            carry = 0
            for i = 0 to count {
                total = (memory.read(limbs + i * 8) << step) + carry
                memory.write(limbs + i * 8, total % 1000000000)
                carry = total / 1000000000
            }
            if carry != 0 {
                memory.write(limbs + count * 8, carry)
                count += 1
            }
        }
        count -= 1
        at = _kith_fmt_whole(buffer, at, memory.read(limbs + count * 8), 1)
        while count > 0 {
            count -= 1
            part = memory.read(limbs + count * 8)
            place = at + 8
            repeat 9 {
                memory.write8(buffer + place, 48 + part % 10)
                part = part / 10
                place -= 1
            }
            at += 9
        }
        memory.free(limbs)
        if digits > 0 {
            memory.write8(buffer + at, 46)
            at = _kith_fmt_zeros(buffer, at + 1, digits)
        }
        return at
    }
    whole = int(x)
    scale = 1
    repeat digits {
        scale *= 10
    }
    fraction = int((x - float(whole)) * float(scale) + 0.5)
    if fraction >= scale {
        fraction -= scale
        whole += 1
    }
    at = _kith_fmt_whole(buffer, at, whole, 1)
    if digits > 0 {
        memory.write8(buffer + at, 46)
        at += digits
        place = at
        repeat digits {
            memory.write8(buffer + place, 48 + fraction % 10)
            fraction = fraction / 10
            place -= 1
        }
        at += 1
    }
    return at
}

func _kith_fmt_number(value, flags, digits, width) {
    kind = flags >> 8
    room = width + 520
    buffer = int(memory.allocate(room * 2))
    size = 0
    negative = 0
    if kind >= 6 {
        if value < 0 {
            negative = 1
        }
        if (value & 0x7FF0000000000000) == 0x7FF0000000000000 && (value & 0x000FFFFFFFFFFFFF) != 0 {
            negative = 0
            memory.write8(buffer, 110)
            memory.write8(buffer + 1, 97)
            memory.write8(buffer + 2, 110)
            size = 3
        } else {
            x = math.abs(_kith.value(value))
            if kind == 7 {
                x = x * 100.0
            }
            size = _kith_fmt_fixed(buffer, 0, x, digits)
            if (flags & 8) != 0 {
                whole = 0
                while whole < size && memory.read8(buffer + whole) != 46 {
                    whole += 1
                }
                size = _kith_fmt_group(buffer, whole, size)
            }
        }
        if kind == 7 {
            memory.write8(buffer + size, 37)
            size += 1
        }
    } else {
        if kind <= 1 && value < 0 {
            negative = 1
        }
        size = _kith_fmt_whole(buffer, 0, value, kind)
        if kind <= 1 && (flags & 8) != 0 {
            size = _kith_fmt_group(buffer, size, size)
        }
    }
    prefix = 0
    if (flags & 16) != 0 && kind >= 2 && kind <= 5 {
        prefix = 2
    }
    pad = width - size - negative - prefix
    if pad < 0 {
        pad = 0
    }
    align = flags & 3
    left = pad
    if align == 1 {
        left = 0
    } elif align == 3 {
        left = pad / 2
    }
    zero = (flags & 4) != 0 && align == 0
    out = buffer + room
    at = 0
    if zero == 0 {
        repeat left {
            memory.write8(out + at, 32)
            at += 1
        }
    }
    if negative {
        memory.write8(out + at, 45)
        at += 1
    }
    if prefix > 0 {
        letter = 120
        if kind == 3 {
            letter = 88
        } elif kind == 4 {
            letter = 98
        } elif kind == 5 {
            letter = 111
        }
        memory.write8(out + at, 48)
        memory.write8(out + at + 1, letter)
        at += 2
    }
    if zero {
        at = _kith_fmt_zeros(out, at, pad)
    }
    memory.copy(out + at, buffer, size)
    at += size
    if zero == 0 {
        repeat pad - left {
            memory.write8(out + at, 32)
            at += 1
        }
    }
    memory.write8(out + at, 0)
    result = int(memory.allocate(at + 1))
    memory.copy(result, out, at + 1)
    memory.free(buffer)
    return result
}

func _kith_fmt_text(text, flags, limit, width) {
    size = 0
    count = 0
    while true {
        byte = memory.read8(text + size)
        if byte == 0 {
            break
        }
        if (byte & 192) != 128 {
            if count == limit {
                break
            }
            count += 1
        }
        size += 1
    }
    pad = width - count
    if pad < 0 {
        pad = 0
    }
    align = flags & 3
    left = 0
    if align == 2 {
        left = pad
    } elif align == 3 {
        left = pad / 2
    }
    fill = 32
    if (flags & 4) != 0 {
        fill = 48
    }
    out = int(memory.allocate(size + pad + 1))
    at = 0
    repeat left {
        memory.write8(out + at, fill)
        at += 1
    }
    memory.copy(out + at, text, size)
    at += size
    repeat pad - left {
        memory.write8(out + at, fill)
        at += 1
    }
    memory.write8(out + at, 0)
    return out
}
)KITH";

const char* const kArgsRuntime = R"KITH(
func _kith_sys_args(index, fallback) {
    if index < 0 || index >= sys.args_count() {
        return fallback
    }
    return sys.args(index)
}

func _kith_sys_int(index, fallback) {
    if index < 0 || index >= sys.args_count() {
        return fallback
    }
    return string.parse_int(sys.args(index))
}
)KITH";

const char* const kNetRuntime = R"KITH(
func _kith_net_open(host, port) {
    c = net.connect(host, port)
    if c == 0 {
        return 0
    }
    net.close(c)
    return 1
}
)KITH";

const char* const kNumberRuntime = R"KITH(
func _kith_text_start(text) {
    at = text
    while memory.read8(at) == 32 || memory.read8(at) == 9 {
        at += 1
    }
    return at
}

func _kith_text_int(text) {
    at = _kith_text_start(text)
    negative = 0
    first = memory.read8(at)
    if first == 43 || first == 45 {
        negative = first == 45
        at += 1
    }
    value = 0
    cap = 7 + negative
    while true {
        digit = memory.read8(at) - 48
        if digit < 0 || digit > 9 {
            break
        }
        if value < -922337203685477580 || (value == -922337203685477580 && digit > cap) {
            if negative {
                return -9223372036854775807 - 1
            }
            return 9223372036854775807
        }
        value = value * 10 - digit
        at += 1
    }
    if negative {
        return value
    }
    return -value
}

func _kith_text_word(at, word) {
    i = 0
    while memory.read8(word + i) != 0 {
        if (memory.read8(at + i) | 32) != memory.read8(word + i) {
            return 0
        }
        i += 1
    }
    return 1
}

func _kith_scale_ten(mantissa, exponent) {
    value = float(mantissa)
    if exponent == 0 || mantissa == 0 {
        return value
    }
    if exponent > 22 && exponent <= 37 {
        widened = mantissa
        extra = exponent - 22
        while extra > 0 && widened < 900719925474099 {
            widened *= 10
            extra -= 1
        }
        if extra == 0 {
            return float(widened) * 10000000000000000000000.0
        }
    }
    if mantissa < 9007199254740992 && exponent >= -22 && exponent <= 22 {
        power = 1.0
        repeat math.abs(exponent) {
            power *= 10.0
        }
        if exponent > 0 {
            return value * power
        }
        return value / power
    }
    while exponent > 22 {
        value *= 10000000000000000000000.0
        exponent -= 22
    }
    while exponent < -22 {
        value /= 10000000000000000000000.0
        exponent += 22
    }
    power = 1.0
    repeat math.abs(exponent) {
        power *= 10.0
    }
    if exponent > 0 {
        return value * power
    }
    return value / power
}

func _kith_text_float(text) {
    at = _kith_text_start(text)
    negative = 0
    first = memory.read8(at)
    if first == 43 || first == 45 {
        negative = first == 45
        at += 1
    }
    mantissa = 0
    kept = 0
    exponent = 0
    seen = 0
    while true {
        digit = memory.read8(at) - 48
        if digit < 0 || digit > 9 {
            break
        }
        seen = 1
        if kept < 18 {
            mantissa = mantissa * 10 + digit
            if mantissa != 0 {
                kept += 1
            }
        } else {
            exponent += 1
        }
        at += 1
    }
    if memory.read8(at) == 46 {
        at += 1
        while true {
            digit = memory.read8(at) - 48
            if digit < 0 || digit > 9 {
                break
            }
            seen = 1
            if kept < 18 {
                mantissa = mantissa * 10 + digit
                if mantissa != 0 {
                    kept += 1
                }
                exponent -= 1
            }
            at += 1
        }
    }
    value = 0.0
    if seen == 0 {
        zero = 0.0
        if _kith_text_word(at, _kith.bits("inf")) {
            value = 1.0 / zero
        } elif _kith_text_word(at, _kith.bits("nan")) {
            value = zero / zero
        }
    } else {
        letter = memory.read8(at) | 32
        if letter == 101 {
            look = at + 1
            sign = 1
            mark = memory.read8(look)
            if mark == 43 || mark == 45 {
                if mark == 45 {
                    sign = -1
                }
                look += 1
            }
            power = 0
            found = 0
            while true {
                digit = memory.read8(look) - 48
                if digit < 0 || digit > 9 {
                    break
                }
                found = 1
                if power < 100000 {
                    power = power * 10 + digit
                }
                look += 1
            }
            if found {
                exponent += sign * power
            }
        }
        value = _kith_scale_ten(mantissa, exponent)
    }
    if negative {
        return -value
    }
    return value
}
)KITH";

const char* const kBuilderRuntime = R"KITH(
func _kith_builder_start(text) {
    length = 0
    while memory.read8(text + length) != 0 {
        length += 1
    }
    room = length * 2 + 64
    builder = int(memory.allocate(24))
    buffer = int(memory.allocate(room))
    memory.copy(buffer, text, length)
    memory.write(builder, buffer)
    memory.write(builder + 8, length)
    memory.write(builder + 16, room)
    return builder
}

func _kith_builder_add(builder, text) {
    size = 0
    while memory.read8(text + size) != 0 {
        size += 1
    }
    return _kith_builder_bytes(builder, text, size)
}

func _kith_builder_room(builder, extra) {
    length = memory.read(builder + 8)
    room = memory.read(builder + 16)
    if length + extra + 1 > room {
        room = room * 2
        if room < length + extra + 1 {
            room = length + extra + 1
        }
        memory.write(builder, int(memory.resize(memory.read(builder), room)))
        memory.write(builder + 16, room)
    }
    return memory.read(builder) + length
}

func _kith_builder_bytes(builder, text, size) {
    memory.copy(_kith_builder_room(builder, size), text, size)
    memory.write(builder + 8, memory.read(builder + 8) + size)
    return 0
}

func _kith_builder_byte(builder, byte) {
    memory.write8(_kith_builder_room(builder, 1), byte)
    memory.write(builder + 8, memory.read(builder + 8) + 1)
    return 0
}

func _kith_builder_text(builder) {
    buffer = memory.read(builder)
    memory.write8(buffer + memory.read(builder + 8), 0)
    return buffer
}

func _kith_builder_drop(builder) {
    memory.free(memory.read(builder))
    memory.free(builder)
    return 0
}
)KITH";

const char* const kShowRuntime = R"KITH(
func _kith_show_skip(desc, at) {
    kind = memory.read8(desc + at)
    if kind == 76 {
        return _kith_show_skip(desc, at + 1)
    }
    if kind == 77 {
        return _kith_show_skip(desc, at + 2)
    }
    if kind == 83 {
        at += 1
        while memory.read8(desc + at) != 46 {
            at += 1
        }
    }
    return at + 1
}

func _kith_show_layout(desc, number) {
    at = 0
    seen = -1
    while true {
        letter = memory.read8(desc + at)
        if letter == 0 {
            return at
        }
        at += 1
        if letter == 59 {
            seen += 1
            if seen == number {
                return at
            }
        }
    }
    return at
}

func _kith_show_number(builder, value, flags, digits) {
    text = _kith_fmt_number(value, flags, digits, 0)
    size = 0
    while memory.read8(text + size) != 0 {
        size += 1
    }
    if digits > 0 {
        point = size
        while point > 0 && memory.read8(text + point) != 46 {
            point -= 1
        }
        if point > 0 {
            trimmed = size
            while trimmed > point + 2 && memory.read8(text + trimmed - 1) == 48 {
                trimmed -= 1
            }
            size = trimmed
        }
    }
    _kith_builder_bytes(builder, text, size)
    memory.free(text)
    return 0
}

func _kith_show_quoted(builder, value) {
    _kith_builder_byte(builder, 34)
    start = value
    at = value
    while true {
        byte = memory.read8(at)
        if byte == 0 {
            break
        }
        escape = 0
        if byte == 34 || byte == 92 {
            escape = byte
        } elif byte == 10 {
            escape = 110
        } elif byte == 9 {
            escape = 116
        } elif byte == 13 {
            escape = 114
        }
        if escape != 0 {
            _kith_builder_bytes(builder, start, at - start)
            _kith_builder_byte(builder, 92)
            _kith_builder_byte(builder, escape)
            start = at + 1
        }
        at += 1
    }
    _kith_builder_bytes(builder, start, at - start)
    _kith_builder_byte(builder, 34)
    return 0
}

func _kith_show_gap(builder, first) {
    if first == 0 {
        _kith_builder_byte(builder, 44)
        _kith_builder_byte(builder, 32)
    }
    return 0
}

func _kith_show_add(builder, value, desc, at, depth) {
    kind = memory.read8(desc + at)
    if kind == 105 {
        return _kith_show_number(builder, value, 0, -1)
    }
    if kind == 102 {
        return _kith_show_number(builder, value, 1536, 9)
    }
    if kind == 115 {
        if depth == 0 {
            return _kith_builder_add(builder, value)
        }
        return _kith_show_quoted(builder, value)
    }
    if depth > 40 {
        return _kith_builder_add(builder, _kith.bits("..."))
    }
    if kind == 76 {
        _kith_builder_byte(builder, 91)
        if value != 0 {
            count = memory.read(value)
            items = memory.read(value + 8)
            for i = 0 to count {
                _kith_show_gap(builder, i == 0)
                _kith_show_add(builder, memory.read(items + i * 8), desc, at + 1, depth + 1)
            }
        }
        _kith_builder_byte(builder, 93)
        return 0
    }
    if kind == 77 {
        _kith_builder_byte(builder, 123)
        if value != 0 {
            used = memory.read(value + 32)
            entries = memory.read(value + 8)
            first = 1
            for i = 0 to used {
                entry = entries + i * 24
                if memory.read(entry) != 0 {
                    _kith_show_gap(builder, first)
                    first = 0
                    _kith_show_add(builder, memory.read(entry + 8), desc, at + 1, depth + 1)
                    _kith_builder_byte(builder, 58)
                    _kith_builder_byte(builder, 32)
                    _kith_show_add(builder, memory.read(entry + 16), desc, at + 2, depth + 1)
                }
            }
        }
        _kith_builder_byte(builder, 125)
        return 0
    }
    if value == 0 {
        return _kith_builder_add(builder, _kith.bits("none"))
    }
    number = 0
    look = at + 1
    while memory.read8(desc + look) != 46 {
        number = number * 10 + memory.read8(desc + look) - 48
        look += 1
    }
    start = _kith_show_layout(desc, number)
    position = start
    while memory.read8(desc + position) != 58 {
        position += 1
    }
    _kith_builder_bytes(builder, desc + start, position - start)
    _kith_builder_byte(builder, 40)
    position += 1
    field = 0
    while true {
        letter = memory.read8(desc + position)
        if letter == 0 || letter == 59 {
            break
        }
        _kith_show_gap(builder, field == 0)
        start = position
        while memory.read8(desc + position) != 61 {
            position += 1
        }
        _kith_builder_bytes(builder, desc + start, position - start + 1)
        position += 1
        _kith_show_add(builder, memory.read(value + field * 8), desc, position, depth + 1)
        position = _kith_show_skip(desc, position)
        if memory.read8(desc + position) == 44 {
            position += 1
        }
        field += 1
    }
    _kith_builder_byte(builder, 41)
    return 0
}

func _kith_show_equal_text(a, b) {
    while true {
        x = memory.read8(a)
        if x != memory.read8(b) {
            return 0
        }
        if x == 0 {
            return 1
        }
        a += 1
        b += 1
    }
    return 0
}

func _kith_show_equal(a, b, desc, at) {
    kind = memory.read8(desc + at)
    if kind == 105 {
        return a == b
    }
    if kind == 102 {
        return _kith.value(a) == _kith.value(b)
    }
    if kind == 115 {
        return _kith_show_equal_text(a, b)
    }
    if a == b {
        return 1
    }
    if a == 0 || b == 0 {
        return 0
    }
    if kind == 76 {
        count = memory.read(a)
        if count != memory.read(b) {
            return 0
        }
        left = memory.read(a + 8)
        right = memory.read(b + 8)
        for i = 0 to count {
            if _kith_show_equal(memory.read(left + i * 8), memory.read(right + i * 8), desc, at + 1) == 0 {
                return 0
            }
        }
        return 1
    }
    if kind == 77 {
        if memory.read(a) != memory.read(b) {
            return 0
        }
        keys = 0
        if memory.read8(desc + at + 1) == 115 {
            keys = 1
        }
        used = memory.read(a + 32)
        entries = memory.read(a + 8)
        for i = 0 to used {
            entry = entries + i * 24
            if memory.read(entry) != 0 {
                other = _kith_map_entry(b, memory.read(entry + 8), keys)
                if other == 0 {
                    return 0
                }
                if _kith_show_equal(memory.read(entry + 16), memory.read(other + 16), desc, at + 2) == 0 {
                    return 0
                }
            }
        }
        return 1
    }
    number = 0
    look = at + 1
    while memory.read8(desc + look) != 46 {
        number = number * 10 + memory.read8(desc + look) - 48
        look += 1
    }
    position = _kith_show_layout(desc, number)
    while memory.read8(desc + position) != 58 {
        position += 1
    }
    position += 1
    field = 0
    while true {
        letter = memory.read8(desc + position)
        if letter == 0 || letter == 59 {
            break
        }
        while memory.read8(desc + position) != 61 {
            position += 1
        }
        position += 1
        if _kith_show_equal(memory.read(a + field * 8), memory.read(b + field * 8), desc, position) == 0 {
            return 0
        }
        position = _kith_show_skip(desc, position)
        if memory.read8(desc + position) == 44 {
            position += 1
        }
        field += 1
    }
    return 1
}

func _kith_show(value, desc) {
    builder = _kith_builder_start(_kith.bits(""))
    _kith_show_add(builder, value, desc, 0, 0)
    text = _kith_builder_text(builder)
    memory.free(builder)
    return text
}
)KITH";

bool isLibraryFunction(const std::string& name) {
    return isLibraryName(name);
}

ExprPtr integer(std::int64_t value, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->type = ValueType::Integer;
    expression->pos = pos;
    expression->integer = value;
    return expression;
}

ExprPtr text(const std::string& value, const SourcePos& pos) {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::String;
    expression->type = ValueType::String;
    expression->pos = pos;
    expression->stringParts.push_back({value, nullptr, pos});
    return expression;
}

ExprPtr call(const char* name, const Type& type, const SourcePos& pos,
             std::vector<ExprPtr> arguments) {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Call;
    expression->text = name;
    expression->type = type;
    expression->pos = pos;
    expression->arguments = std::move(arguments);
    return expression;
}

ExprPtr wrap(const char* name, const Type& type, ExprPtr value) {
    const SourcePos pos = value->pos;
    std::vector<ExprPtr> arguments;
    arguments.push_back(std::move(value));
    return call(name, type, pos, std::move(arguments));
}

std::int64_t itemKind(const Type& list) {
    const ValueType item = list.elementType().kind;
    return item == ValueType::Float ? 1 : item == ValueType::String ? 2 : 0;
}

ExprPtr lowerListCall(Expr& expression) {
    auto& arguments = expression.arguments;
    const SourcePos pos = expression.pos;
    const std::string& name = expression.text;
    if (name == "array.sort" || name == "array.reverse") {
        const Type list = arguments[0]->type;
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.bits", ValueType::Integer, std::move(arguments[0])));
        if (name == "array.sort") passed.push_back(integer(itemKind(list), pos));
        return wrap("_kith.value", list,
            call(name == "array.sort" ? "_kith_list_sort" : "_kith_list_reverse",
                 ValueType::Integer, pos, std::move(passed)));
    }
    if (name == "array.find" || name == "array.has") {
        const Type list = arguments[0]->type;
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.bits", ValueType::Integer, std::move(arguments[0])));
        passed.push_back(mapValueBits(std::move(arguments[1]), list.elementType().kind));
        passed.push_back(integer(itemKind(list), pos));
        ExprPtr found = call("_kith_list_find", ValueType::Integer, pos, std::move(passed));
        if (name == "array.find") return found;
        auto test = std::make_unique<Expr>();
        test->kind = Expr::Kind::Binary;
        test->type = ValueType::Integer;
        test->pos = pos;
        test->text = ">=";
        test->left = std::move(found);
        test->right = integer(0, pos);
        return test;
    }
    if (name == "array.insert") {
        const Type list = arguments[0]->type;
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.bits", ValueType::Integer, std::move(arguments[0])));
        passed.push_back(std::move(arguments[1]));
        passed.push_back(mapValueBits(std::move(arguments[2]), list.elementType().kind));
        passed.push_back(text(placeName(pos), pos));
        return wrap("_kith.value", list,
                    call("_kith_list_insert", ValueType::Integer, pos, std::move(passed)));
    }
    if ((name == "string.parse_int" || name == "string.parse_float") && arguments.size() == 1) {
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.bits", ValueType::Integer, std::move(arguments[0])));
        const bool whole = name == "string.parse_int";
        return call(whole ? "_kith_text_int" : "_kith_text_float",
                    whole ? ValueType::Integer : ValueType::Float, pos, std::move(passed));
    }
    if (name == "sys.args" && arguments.size() == 2)
        return call("_kith_sys_args", ValueType::String, pos, std::move(arguments));
    if (name == "sys.int" && arguments.size() == 2)
        return call("_kith_sys_int", ValueType::Integer, pos, std::move(arguments));
    if (name == "arg" && arguments.size() == 2) {
        const bool text = arguments[1]->type.kind == ValueType::String ||
            arguments[1]->kind == Expr::Kind::String;
        return call(text ? "_kith_sys_args" : "_kith_sys_int",
                    text ? ValueType::String : ValueType::Integer, pos, std::move(arguments));
    }
    if (name == "net.open" && arguments.size() == 2)
        return call("_kith_net_open", ValueType::Integer, pos, std::move(arguments));
    if (name == "net.host" && !arguments.empty()) {
        auto list = std::make_unique<Expr>();
        list->kind = Expr::Kind::ArrayLiteral;
        list->type = expression.type.kind == ValueType::Unknown
            ? listType(ValueType::String) : expression.type;
        list->pos = pos;
        list->arguments = std::move(arguments);
        return list;
    }
    if (name == "net.ports" && arguments.size() == 2) {
        auto list = std::make_unique<Expr>();
        list->kind = Expr::Kind::ArrayLiteral;
        list->type = expression.type.kind == ValueType::Unknown
            ? listType(ValueType::Integer) : expression.type;
        list->pos = pos;
        list->arguments = std::move(arguments);
        return list;
    }
    if (name == "array.pop" && arguments.size() == 2) {
        const Type item = expression.type;
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.bits", ValueType::Integer, std::move(arguments[0])));
        passed.push_back(std::move(arguments[1]));
        passed.push_back(text(placeName(pos), pos));
        return wrap("_kith.value", item,
                    call("_kith_list_take", ValueType::Integer, pos, std::move(passed)));
    }
    return nullptr;
}

void lowerExpression(ExprPtr& expression) {
    if (!expression) return;
    lowerExpression(expression->left);
    lowerExpression(expression->right);
    for (auto& argument : expression->arguments) lowerExpression(argument);
    for (auto& part : expression->stringParts) lowerExpression(part.expression);
    if (expression->kind != Expr::Kind::Call) return;
    if (expression->text == "_kith.view") expression->text = "_kith.bits";
    if (expression->text == "_kith.fresh") expression->text = "_kith.value";
    if (ExprPtr lowered = lowerListCall(*expression)) expression = std::move(lowered);
}

void lowerStatements(std::vector<StmtPtr>& statements);

void lowerStatement(Stmt& statement) {
    lowerExpression(statement.target);
    lowerExpression(statement.expression);
    if (statement.initializer) lowerStatement(*statement.initializer);
    if (statement.step) lowerStatement(*statement.step);
    for (auto& branch : statement.branches) {
        lowerExpression(branch.condition);
        lowerStatements(branch.body);
    }
    lowerStatements(statement.elseBody);
    lowerStatements(statement.body);
}

void lowerStatements(std::vector<StmtPtr>& statements) {
    for (auto& statement : statements) lowerStatement(*statement);
}

void collectCalls(const Function& function, std::vector<std::string>& found) {
    visitAllExpressions(function.body, [&](const Expr& expression) {
        if (expression.kind == Expr::Kind::Call && isLibraryFunction(expression.text))
            found.push_back(expression.text);
    });
}

void dropUnused(Program& program) {
    std::unordered_map<std::string, const Function*> library;
    std::vector<std::string> pending;
    for (const auto& function : program.functions) {
        if (isLibraryFunction(function.name)) library[function.name] = &function;
        else collectCalls(function, pending);
    }
    if (library.empty()) return;
    std::unordered_set<std::string> used;
    while (!pending.empty()) {
        const std::string name = pending.back();
        pending.pop_back();
        if (!used.insert(name).second) continue;
        const auto found = library.find(name);
        if (found != library.end()) collectCalls(*found->second, pending);
    }
    auto& functions = program.functions;
    functions.erase(std::remove_if(functions.begin(), functions.end(), [&](const Function& function) {
        return isLibraryFunction(function.name) && !used.count(function.name);
    }), functions.end());
}

const Expr* appendedText(const Stmt& statement) {
    if (!isPlainAssign(statement) || !statement.expression) return nullptr;
    const Expr& value = *statement.expression;
    if (value.kind == Expr::Kind::Call && value.text == "string.concat" &&
        value.arguments.size() == 2 && value.arguments[0]->kind == Expr::Kind::Name &&
        value.arguments[0]->text == statement.name)
        return &value;
    if (value.kind == Expr::Kind::String && value.stringParts.size() >= 2 &&
        value.stringParts[0].expression && value.stringParts[0].text.empty() &&
        value.stringParts[0].expression->kind == Expr::Kind::Name &&
        value.stringParts[0].expression->text == statement.name)
        return &value;
    return nullptr;
}

int mentions(const Expr& expression, const std::string& name) {
    int count = 0;
    visitExpressions(expression, [&](const Expr& part) {
        if (part.kind == Expr::Kind::Name && part.text == name) ++count;
        if (part.kind == Expr::Kind::Call && part.text == "free") count += 1000;
    });
    return count;
}

class TextBuilder {
public:
    TextBuilder(Function& function, int& next) : function_(function), next_(next) {}

    void run() { statements(function_.body); }

private:
    bool isLoop(const Stmt& statement) const {
        return (statement.kind == Stmt::Kind::For || statement.kind == Stmt::Kind::While ||
                statement.kind == Stmt::Kind::Repeat) && !statement.together;
    }

    bool localText(const std::string& name) const {
        const auto found = function_.slots.find(name);
        if (found == function_.slots.end() || name.rfind("_kith_", 0) == 0) return false;
        const auto slot = static_cast<std::size_t>(found->second);
        return function_.slotTypes[slot] == ValueType::String &&
            !(slot < function_.slotGlobal.size() && function_.slotGlobal[slot]);
    }

    struct Count {
        int appends = 0;
        int uses = 0;
        bool other = false;
        bool leaves = false;
    };

    void count(const Stmt& loop, const std::string& name, Count& total) const {
        visitStatement(loop, [&](const Stmt& statement) {
            if (statement.kind == Stmt::Kind::Return) total.leaves = true;
            const Expr* appended = appendedText(statement);
            if (appended && statement.name == name) {
                ++total.appends;
                const int inside = mentions(*appended, name);
                total.uses += inside;
                if (inside != 1) total.other = true;
                return;
            }
            if (isPlainAssign(statement) && statement.name == name) total.other = true;
            visitOwnExpressions(statement, [&](const Expr& expression) {
                if (expression.kind == Expr::Kind::Name && expression.text == name) ++total.uses;
                if (expression.kind == Expr::Kind::Call && expression.text == "free") total.other = true;
            });
        });
    }

    std::vector<std::string> candidates(const Stmt& loop) const {
        std::vector<std::string> found;
        visitStatement(loop, [&](const Stmt& statement) {
            if (appendedText(statement) && localText(statement.name) &&
                std::find(found.begin(), found.end(), statement.name) == found.end())
                found.push_back(statement.name);
        });
        std::vector<std::string> result;
        for (const auto& name : found) {
            Count total;
            count(loop, name, total);
            if (total.appends > 0 && !total.other && !total.leaves && total.uses == total.appends)
                result.push_back(name);
        }
        return result;
    }

    ExprPtr piece(Expr& appended) {
        if (appended.kind == Expr::Kind::Call) return std::move(appended.arguments[1]);
        auto rest = std::make_unique<Expr>();
        rest->kind = Expr::Kind::String;
        rest->type = ValueType::String;
        rest->pos = appended.pos;
        for (std::size_t i = 1; i < appended.stringParts.size(); ++i)
            rest->stringParts.push_back(std::move(appended.stringParts[i]));
        return rest;
    }

    void replaceAppends(std::vector<StmtPtr>& list, const std::string& name,
                        const std::string& builder) {
        for (auto& statement : list) {
            if (statement->name == name && appendedText(*statement)) {
                const SourcePos pos = statement->pos;
                ExprPtr part = piece(*statement->expression);
                statement = build::evaluate(build::callWith("_kith_builder_add",
                    ValueType::Integer, pos, build::counter(builder, pos),
                    wrap("_kith.view", ValueType::Integer, std::move(part))));
                continue;
            }
            if (statement->initializer) {
                std::vector<StmtPtr> one;
                one.push_back(std::move(statement->initializer));
                replaceAppends(one, name, builder);
                statement->initializer = std::move(one.front());
            }
            if (statement->step) {
                std::vector<StmtPtr> one;
                one.push_back(std::move(statement->step));
                replaceAppends(one, name, builder);
                statement->step = std::move(one.front());
            }
            for (auto& branch : statement->branches) replaceAppends(branch.body, name, builder);
            replaceAppends(statement->elseBody, name, builder);
            replaceAppends(statement->body, name, builder);
        }
    }

    void statements(std::vector<StmtPtr>& list) {
        std::vector<StmtPtr> result;
        for (auto& statement : list) {
            if (!isLoop(*statement)) {
                for (auto& branch : statement->branches) statements(branch.body);
                statements(statement->elseBody);
                statements(statement->body);
                result.push_back(std::move(statement));
                continue;
            }
            const std::vector<std::string> names = candidates(*statement);
            if (names.empty()) {
                statements(statement->body);
                result.push_back(std::move(statement));
                continue;
            }
            const SourcePos pos = statement->pos;
            std::vector<StmtPtr> after;
            for (const auto& name : names) {
                const std::string builder = "_kith_builder_" + std::to_string(next_++);
                build::addVariable(function_, builder, ValueType::Integer);
                result.push_back(build::assign(builder, build::callWith("_kith_builder_start",
                    ValueType::Integer, pos, wrap("_kith.view", ValueType::Integer,
                        build::variable(name, ValueType::String, pos)))));
                replaceAppends(statement->body, name, builder);
                ExprPtr built = build::callWith("_kith_builder_text", ValueType::Integer, pos,
                                                build::counter(builder, pos));
                after.push_back(build::assign(name, build::callWith("string.concat",
                    ValueType::String, pos, wrap("_kith.value", ValueType::String, std::move(built)),
                    text("", pos))));
                after.push_back(build::evaluate(build::callWith("_kith_builder_drop",
                    ValueType::Integer, pos, build::counter(builder, pos))));
            }
            result.push_back(std::move(statement));
            for (auto& tail : after) result.push_back(std::move(tail));
        }
        list = std::move(result);
    }

    Function& function_;
    int& next_;
};

bool showsWhole(const Expr& value) {
    return value.type == ValueType::Array || value.type == ValueType::Map ||
        value.type == ValueType::Struct;
}

class Shapes {
public:
    explicit Shapes(const Program& program) : program_(program) {}

    bool used() const { return used_; }
    bool compares() const { return compares_; }

    void statements(std::vector<StmtPtr>& list) {
        for (auto& statement : list) {
            expression(statement->target);
            expression(statement->expression);
            if (statement->initializer) {
                std::vector<StmtPtr> one;
                one.push_back(std::move(statement->initializer));
                statements(one);
                statement->initializer = std::move(one.front());
            }
            if (statement->step) {
                std::vector<StmtPtr> one;
                one.push_back(std::move(statement->step));
                statements(one);
                statement->step = std::move(one.front());
            }
            for (auto& branch : statement->branches) {
                expression(branch.condition);
                statements(branch.body);
            }
            statements(statement->elseBody);
            statements(statement->body);
        }
    }

private:
    void expression(ExprPtr& value) {
        if (!value) return;
        expression(value->left);
        expression(value->right);
        for (auto& argument : value->arguments) expression(argument);
        for (auto& part : value->stringParts) {
            expression(part.expression);
            if (part.expression && showsWhole(*part.expression)) shown(part.expression);
        }
        const bool compares = value->kind == Expr::Kind::Binary &&
            (value->text == "==" || value->text == "!=") && showsWhole(*value->left);
        if (compares) compared(*value);
        const bool prints = value->kind == Expr::Kind::Call && value->arguments.size() == 1 &&
            (value->text == "output.line" || value->text == "output.write" ||
             value->text == "output.error");
        if (prints && showsWhole(*value->arguments[0])) shown(value->arguments[0]);
    }

    std::string shapeOf(const Type& type) {
        names_.clear();
        layouts_.clear();
        std::string shape = describe(type);
        for (const auto& layout : layouts_) shape += ";" + layout;
        return shape;
    }

    void compared(Expr& test) {
        used_ = true;
        compares_ = true;
        const SourcePos pos = test.pos;
        const std::string shape = shapeOf(test.left->type);
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.view", ValueType::Integer, std::move(test.left)));
        passed.push_back(wrap("_kith.view", ValueType::Integer, std::move(test.right)));
        passed.push_back(wrap("_kith.view", ValueType::Integer, text(shape, pos)));
        passed.push_back(integer(0, pos));
        test.left = call("_kith_show_equal", ValueType::Integer, pos, std::move(passed));
        test.right = integer(1, pos);
    }

    void shown(ExprPtr& value) {
        used_ = true;
        const SourcePos pos = value->pos;
        const std::string shape = shapeOf(value->type);
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.view", ValueType::Integer, std::move(value)));
        passed.push_back(wrap("_kith.view", ValueType::Integer, text(shape, pos)));
        value = wrap("_kith.fresh", ValueType::String,
                     call("_kith_show", ValueType::Integer, pos, std::move(passed)));
    }

    std::string describe(const Type& type) {
        switch (type.kind) {
            case ValueType::Array: return "L" + describe(type.elementType());
            case ValueType::Map:
                return std::string("M") + (type.keyType() == ValueType::String ? "s" : "i") +
                    describe(type.elementType());
            case ValueType::Struct: return "S" + std::to_string(layoutOf(type.structName)) + ".";
            case ValueType::Float: return "f";
            case ValueType::String: return "s";
            default: return "i";
        }
    }

    std::size_t layoutOf(const std::string& name) {
        for (std::size_t i = 0; i < names_.size(); ++i)
            if (names_[i] == name) return i;
        const std::size_t index = names_.size();
        names_.push_back(name);
        layouts_.emplace_back();
        std::string layout = name + ":";
        for (const auto& definition : program_.structs) {
            if (definition.name != name) continue;
            for (std::size_t field = 0; field < definition.fields.size(); ++field) {
                if (field > 0) layout += ",";
                layout += definition.fields[field] + "=" + describe(definition.fieldTypes[field]);
            }
        }
        layouts_[index] = layout;
        return index;
    }

    const Program& program_;
    std::vector<std::string> names_;
    std::vector<std::string> layouts_;
    bool used_ = false;
    bool compares_ = false;
};

bool returnsDecimal(const std::string& name) {
    return name == "_kith_text_float" || name == "_kith_scale_ten";
}

void declareOnly(Function& function) {
    function.body.clear();
    function.parameterTypes.assign(function.parameters.size(), ValueType::Integer);
    function.returnType = returnsDecimal(function.name) ? ValueType::Float : ValueType::Integer;
}

void appendAnalyzed(Program& program, std::initializer_list<const char*> sources,
                    LibraryCode code = LibraryCode::Bodies) {
    std::unordered_set<std::string> present;
    for (const auto& function : program.functions) present.insert(function.name);
    Diagnostics diagnostics;
    Program runtime;
    for (const char* source : sources) {
        Parser parser("<runtime>", source, diagnostics);
        Program part = parser.parse(false);
        for (auto& function : part.functions) runtime.functions.push_back(std::move(function));
    }
    if (code == LibraryCode::Declarations) {
        for (auto& function : runtime.functions) {
            if (present.count(function.name)) continue;
            present.insert(function.name);
            declareOnly(function);
            program.functions.push_back(std::move(function));
        }
        return;
    }
    Function entry;
    entry.name = "main";
    runtime.functions.push_back(std::move(entry));
    Analyzer(diagnostics).analyze(runtime);
    for (auto& function : runtime.functions)
        if (function.name != "main" && !present.count(function.name))
            program.functions.push_back(std::move(function));
}

void appendRuntime(Program& program, const char* file, const char* source,
                   Diagnostics& diagnostics, LibraryCode code) {
    Parser parser(file, source, diagnostics);
    Program runtime = parser.parse(false);
    for (auto& function : runtime.functions) {
        if (code == LibraryCode::Declarations) function.body.clear();
        program.functions.push_back(std::move(function));
    }
}
}

FormatKind formatKind(std::int64_t flags) {
    return static_cast<FormatKind>((flags >> 8) & 15);
}

bool isListHelper(const std::string& name) {
    return name == "array.sort" || name == "array.reverse" || name == "array.find" ||
        name == "array.has" || name == "array.insert";
}

bool isListMethod(const std::string& name) {
    return name == "push" || name == "pop" || name == "concat" || name == "slice" ||
        name == "sort" || name == "reverse" || name == "find" || name == "has" ||
        name == "insert";
}

bool returnsFirstList(const Expr& call) {
    return call.kind == Expr::Kind::Call && !call.arguments.empty() &&
        (call.text == "array.push" || call.text == "array.concat" ||
         call.text == "array.insert" || call.text == "array.sort" ||
         call.text == "array.reverse");
}

bool isFreshText(const std::string& name) {
    return name == "_kith.fresh";
}

ExprPtr buildFormatCall(Expr& format) {
    Expr& value = *format.arguments[0];
    std::int64_t flags = format.arguments[1]->integer;
    std::int64_t digits = format.arguments[2]->integer;
    const std::int64_t width = format.arguments[3]->integer;
    const SourcePos pos = format.pos;
    const FormatKind kind = formatKind(flags);
    const ValueType type = value.type.kind;
    const bool wholeKind = kind != FormatKind::None && kind != FormatKind::Fixed &&
        kind != FormatKind::Percent;
    ExprPtr number;
    if (type != ValueType::String && digits > 18) return nullptr;
    if (type == ValueType::Integer || type == ValueType::Pointer) {
        number = std::move(format.arguments[0]);
        if (type == ValueType::Pointer) number = wrap("int", ValueType::Integer, std::move(number));
        if (wholeKind || (kind == FormatKind::None && digits < 0)) {
            std::vector<ExprPtr> passed;
            passed.push_back(std::move(number));
            passed.push_back(integer(flags, pos));
            passed.push_back(integer(-1, pos));
            passed.push_back(integer(width, pos));
            return wrap("_kith.fresh", ValueType::String,
                        call("_kith_fmt_number", ValueType::Integer, pos, std::move(passed)));
        }
        number = wrap("float", ValueType::Float, std::move(number));
    } else if (type == ValueType::Float) {
        if (wholeKind) return nullptr;
        number = std::move(format.arguments[0]);
    } else if (type == ValueType::String) {
        if (kind != FormatKind::None) return nullptr;
        std::vector<ExprPtr> passed;
        passed.push_back(wrap("_kith.view", ValueType::Integer, std::move(format.arguments[0])));
        passed.push_back(integer(flags, pos));
        passed.push_back(integer(digits, pos));
        passed.push_back(integer(width, pos));
        return wrap("_kith.fresh", ValueType::String,
                    call("_kith_fmt_text", ValueType::Integer, pos, std::move(passed)));
    } else {
        return nullptr;
    }
    if (kind == FormatKind::None) {
        flags |= static_cast<std::int64_t>(FormatKind::Fixed) << 8;
        if (digits < 0) digits = 9;
    }
    if (digits < 0) digits = 6;
    std::vector<ExprPtr> passed;
    passed.push_back(wrap("_kith.view", ValueType::Integer, std::move(number)));
    passed.push_back(integer(flags, pos));
    passed.push_back(integer(digits, pos));
    passed.push_back(integer(width, pos));
    return wrap("_kith.fresh", ValueType::String,
                call("_kith_fmt_number", ValueType::Integer, pos, std::move(passed)));
}

void addLibraryRuntime(Program& program, Diagnostics& diagnostics, LibraryCode code) {
    bool formats = false;
    for (const auto& function : program.functions)
        visitAllExpressions(function.body, [&](const Expr& expression) {
            formats = formats || (expression.kind == Expr::Kind::Call &&
                                  expression.text == "_kith.format");
        });
    if (formats) appendRuntime(program, "<format>", kFormatRuntime, diagnostics, code);
}

void addWholeLibrary(Program& program) {
    appendAnalyzed(program, {kListRuntime, kArgsRuntime, kNumberRuntime, kFormatRuntime,
                             kBuilderRuntime, kShowRuntime, mapRuntimeSource(),
                             seenRuntimeSource()});
}

void showWholeValues(Program& program, LibraryCode code) {
    Shapes shapes(program);
    for (auto& function : program.functions) shapes.statements(function.body);
    if (shapes.compares())
        appendAnalyzed(program, {kFormatRuntime, kBuilderRuntime, kShowRuntime, mapRuntimeSource()},
                       code);
    else if (shapes.used())
        appendAnalyzed(program, {kFormatRuntime, kBuilderRuntime, kShowRuntime}, code);
}

void buildTextInLoops(Program& program, LibraryCode code) {
    int next = 0;
    for (auto& function : program.functions)
        if (!isSyntheticName(function.name) || function.name.rfind("_kith_task_", 0) == 0)
            TextBuilder(function, next).run();
    if (next > 0) appendAnalyzed(program, {kBuilderRuntime}, code);
}

void lowerLibraryCalls(Program& program, LibraryCode code) {
    bool lists = false;
    bool numbers = false;
    bool args = false;
    bool net = false;
    for (const auto& function : program.functions)
        visitAllExpressions(function.body, [&](const Expr& expression) {
            if (expression.kind != Expr::Kind::Call) return;
            numbers = numbers || expression.text == "string.parse_int" ||
                expression.text == "string.parse_float";
            args = args || expression.text == "sys.int" || expression.text == "arg" ||
                (expression.text == "sys.args" && expression.arguments.size() == 2);
            net = net || expression.text == "net.open";
            lists = lists || isListHelper(expression.text) ||
                (expression.text == "array.pop" && expression.arguments.size() == 2);
        });
    if (lists) appendAnalyzed(program, {kListRuntime}, code);
    // Always emit bodies for args/net helpers: the prebuilt native runtime only
    // keeps functions that something in the stub references, so new helpers
    // would otherwise be declarations with no implementation.
    if (args) {
        appendAnalyzed(program, {kArgsRuntime}, LibraryCode::Bodies);
        appendAnalyzed(program, {kNumberRuntime}, LibraryCode::Bodies);
    } else if (numbers) {
        appendAnalyzed(program, {kNumberRuntime}, code);
    }
    if (net) appendAnalyzed(program, {kNetRuntime}, LibraryCode::Bodies);
    for (auto& function : program.functions) lowerStatements(function.body);
    dropUnused(program);
}
}
