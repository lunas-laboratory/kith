#include "native_x64.hpp"

namespace kith::native {
void Assembler::dword(std::uint32_t value) {
    for (int i = 0; i < 4; ++i) byte(static_cast<std::uint8_t>(value >> (8 * i)));
}

void Assembler::qword(std::uint64_t value) {
    for (int i = 0; i < 8; ++i) byte(static_cast<std::uint8_t>(value >> (8 * i)));
}

int Assembler::newLabel() {
    labels_.push_back(0xFFFFFFFFu);
    return static_cast<int>(labels_.size()) - 1;
}

void Assembler::bind(int label) {
    labels_[static_cast<std::size_t>(label)] = here();
}

void Assembler::jmp(int label) {
    byte(0xE9);
    fixups_.push_back({here(), label});
    dword(0);
}

void Assembler::jcc(Cc cc, int label) {
    byte(0x0F);
    byte(static_cast<std::uint8_t>(0x80 + static_cast<int>(cc)));
    fixups_.push_back({here(), label});
    dword(0);
}

void Assembler::finish() {
    for (const auto& fixup : fixups_) {
        const std::uint32_t target = labels_[static_cast<std::size_t>(fixup.label)];
        const auto delta = static_cast<std::int32_t>(target - (fixup.at + 4));
        for (int i = 0; i < 4; ++i)
            code[fixup.at + static_cast<std::uint32_t>(i)] =
                static_cast<std::uint8_t>(static_cast<std::uint32_t>(delta) >> (8 * i));
    }
    fixups_.clear();
}

void Assembler::rex(bool wide, int reg, int index, int base, bool force) {
    const std::uint8_t value = static_cast<std::uint8_t>(
        0x40 | (wide ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((index & 8) ? 2 : 0) | ((base & 8) ? 1 : 0));
    if (value != 0x40 || force) byte(value);
}

void Assembler::prefix16(int size) {
    if (size == 2) byte(0x66);
}

void Assembler::rexForRR(int size, int reg, int rm, bool byteReg) {
    const bool force = byteReg && ((reg >= 4 && reg < 8) || (rm >= 4 && rm < 8));
    rex(size == 8, reg, 0, rm, force);
}

void Assembler::rexFor(int size, int reg, const Mem& mem, bool byteReg) {
    const bool force = byteReg && reg >= 4 && reg < 8;
    rex(size == 8, reg, mem.index < 0 ? 0 : mem.index, mem.base < 0 ? 0 : mem.base, force);
}

void Assembler::modrmRR(int reg, int rm) {
    byte(static_cast<std::uint8_t>(0xC0 | ((reg & 7) << 3) | (rm & 7)));
}

void Assembler::modrmM(int reg, const Mem& mem, int trailing) {
    const int r = (reg & 7) << 3;
    if (mem.symbol >= 0 || mem.base < 0) {
        byte(static_cast<std::uint8_t>(0x05 | r));
        relocations.push_back({here(), mem.symbol, static_cast<std::int64_t>(mem.disp) - 4 - trailing,
                               false});
        dword(0);
        return;
    }
    const int base = mem.base & 7;
    int mod = 2;
    if (mem.disp == 0 && base != 5) mod = 0;
    else if (mem.disp >= -128 && mem.disp <= 127) mod = 1;
    if (mem.index >= 0 || base == 4) {
        byte(static_cast<std::uint8_t>((mod << 6) | r | 4));
        const int index = mem.index >= 0 ? (mem.index & 7) : 4;
        const int scale = mem.scale == 8 ? 3 : mem.scale == 4 ? 2 : mem.scale == 2 ? 1 : 0;
        byte(static_cast<std::uint8_t>((scale << 6) | (index << 3) | base));
    } else {
        byte(static_cast<std::uint8_t>((mod << 6) | r | base));
    }
    if (mod == 1) byte(static_cast<std::uint8_t>(mem.disp));
    else if (mod == 2) dword(static_cast<std::uint32_t>(mem.disp));
}

void Assembler::movRR(int size, int dst, int src) {
    if (size == 4 || size == 8) {
        rexForRR(size, src, dst, false);
        byte(0x89);
        modrmRR(src, dst);
        return;
    }
    movzx(size, dst, src);
}

void Assembler::movRI(int dst, std::int64_t value) {
    if (value == 0) {
        aluRR(Alu::Xor, 4, dst, dst);
        return;
    }
    movRIKeep(dst, value);
}

void Assembler::movRIKeep(int dst, std::int64_t value) {
    if (value >= 0 && value <= 0xFFFFFFFFLL) {
        rex(false, 0, 0, dst, false);
        byte(static_cast<std::uint8_t>(0xB8 + (dst & 7)));
        dword(static_cast<std::uint32_t>(value));
        return;
    }
    if (value > 0 && value <= 0xFFFFFFFFLL) {
        rex(false, 0, 0, dst, false);
        byte(static_cast<std::uint8_t>(0xB8 + (dst & 7)));
        dword(static_cast<std::uint32_t>(value));
        return;
    }
    if (value >= INT32_MIN && value <= INT32_MAX) {
        rex(true, 0, 0, dst, false);
        byte(0xC7);
        modrmRR(0, dst);
        dword(static_cast<std::uint32_t>(value));
        return;
    }
    rex(true, 0, 0, dst, false);
    byte(static_cast<std::uint8_t>(0xB8 + (dst & 7)));
    qword(static_cast<std::uint64_t>(value));
}

void Assembler::movRM(int size, int dst, const Mem& mem) {
    if (size == 1 || size == 2) {
        movzxM(size, dst, mem);
        return;
    }
    rexFor(size, dst, mem, false);
    byte(0x8B);
    modrmM(dst, mem, 0);
}

void Assembler::movMR(int size, const Mem& mem, int src) {
    prefix16(size);
    rexFor(size, src, mem, size == 1);
    byte(size == 1 ? 0x88 : 0x89);
    modrmM(src, mem, 0);
}

void Assembler::movMI(int size, const Mem& mem, std::int32_t value) {
    prefix16(size);
    rexFor(size, 0, mem, false);
    byte(size == 1 ? 0xC6 : 0xC7);
    const int trailing = size == 1 ? 1 : size == 2 ? 2 : 4;
    modrmM(0, mem, trailing);
    if (size == 1) byte(static_cast<std::uint8_t>(value));
    else if (size == 2) {
        byte(static_cast<std::uint8_t>(value));
        byte(static_cast<std::uint8_t>(value >> 8));
    } else dword(static_cast<std::uint32_t>(value));
}

void Assembler::movzx(int fromSize, int dst, int src) {
    if (fromSize >= 4) {
        movRR(4, dst, src);
        return;
    }
    rexForRR(4, dst, src, fromSize == 1);
    byte(0x0F);
    byte(fromSize == 1 ? 0xB6 : 0xB7);
    modrmRR(dst, src);
}

void Assembler::movzxM(int fromSize, int dst, const Mem& mem) {
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(fromSize == 1 ? 0xB6 : 0xB7);
    modrmM(dst, mem, 0);
}

void Assembler::movsx(int fromSize, int dst, int src) {
    if (fromSize == 4) {
        rexForRR(8, dst, src, false);
        byte(0x63);
        modrmRR(dst, src);
        return;
    }
    rexForRR(8, dst, src, fromSize == 1);
    byte(0x0F);
    byte(fromSize == 1 ? 0xBE : 0xBF);
    modrmRR(dst, src);
}

void Assembler::movsxM(int fromSize, int dst, const Mem& mem) {
    rexFor(8, dst, mem, false);
    if (fromSize == 4) {
        byte(0x63);
    } else {
        byte(0x0F);
        byte(fromSize == 1 ? 0xBE : 0xBF);
    }
    modrmM(dst, mem, 0);
}

void Assembler::lea(int dst, const Mem& mem) {
    rexFor(8, dst, mem, false);
    byte(0x8D);
    modrmM(dst, mem, 0);
}

void Assembler::aluRR(Alu op, int size, int dst, int src) {
    prefix16(size);
    rexForRR(size, src, dst, size == 1);
    byte(static_cast<std::uint8_t>((static_cast<int>(op) << 3) | (size == 1 ? 0 : 1)));
    modrmRR(src, dst);
}

void Assembler::aluRI(Alu op, int size, int dst, std::int32_t value) {
    prefix16(size);
    rexForRR(size, 0, dst, size == 1);
    if (size == 1) {
        byte(0x80);
        modrmRR(static_cast<int>(op), dst);
        byte(static_cast<std::uint8_t>(value));
        return;
    }
    if (value >= -128 && value <= 127) {
        byte(0x83);
        modrmRR(static_cast<int>(op), dst);
        byte(static_cast<std::uint8_t>(value));
        return;
    }
    byte(0x81);
    modrmRR(static_cast<int>(op), dst);
    if (size == 2) {
        byte(static_cast<std::uint8_t>(value));
        byte(static_cast<std::uint8_t>(value >> 8));
    } else dword(static_cast<std::uint32_t>(value));
}

void Assembler::aluRM(Alu op, int size, int dst, const Mem& mem) {
    prefix16(size);
    rexFor(size, dst, mem, size == 1);
    byte(static_cast<std::uint8_t>((static_cast<int>(op) << 3) | (size == 1 ? 2 : 3)));
    modrmM(dst, mem, 0);
}

void Assembler::aluMR(Alu op, int size, const Mem& mem, int src) {
    prefix16(size);
    rexFor(size, src, mem, size == 1);
    byte(static_cast<std::uint8_t>((static_cast<int>(op) << 3) | (size == 1 ? 0 : 1)));
    modrmM(src, mem, 0);
}

void Assembler::aluMI(Alu op, int size, const Mem& mem, std::int32_t value) {
    prefix16(size);
    rexFor(size, 0, mem, false);
    const bool small = size == 1 || (value >= -128 && value <= 127);
    byte(size == 1 ? 0x80 : small ? 0x83 : 0x81);
    const int trailing = small ? 1 : size == 2 ? 2 : 4;
    modrmM(static_cast<int>(op), mem, trailing);
    if (small) byte(static_cast<std::uint8_t>(value));
    else if (size == 2) {
        byte(static_cast<std::uint8_t>(value));
        byte(static_cast<std::uint8_t>(value >> 8));
    } else dword(static_cast<std::uint32_t>(value));
}

void Assembler::testRR(int size, int a, int b) {
    prefix16(size);
    rexForRR(size, b, a, size == 1);
    byte(size == 1 ? 0x84 : 0x85);
    modrmRR(b, a);
}

void Assembler::testRI(int size, int a, std::int32_t value) {
    prefix16(size);
    rexForRR(size, 0, a, size == 1);
    byte(size == 1 ? 0xF6 : 0xF7);
    modrmRR(0, a);
    if (size == 1) byte(static_cast<std::uint8_t>(value));
    else if (size == 2) {
        byte(static_cast<std::uint8_t>(value));
        byte(static_cast<std::uint8_t>(value >> 8));
    } else dword(static_cast<std::uint32_t>(value));
}

void Assembler::imulRR(int size, int dst, int src) {
    rexForRR(size, dst, src, false);
    byte(0x0F);
    byte(0xAF);
    modrmRR(dst, src);
}

void Assembler::imulRM(int size, int dst, const Mem& mem) {
    rexFor(size, dst, mem, false);
    byte(0x0F);
    byte(0xAF);
    modrmM(dst, mem, 0);
}

void Assembler::imulRRI(int size, int dst, int src, std::int32_t value) {
    rexForRR(size, dst, src, false);
    if (value >= -128 && value <= 127) {
        byte(0x6B);
        modrmRR(dst, src);
        byte(static_cast<std::uint8_t>(value));
        return;
    }
    byte(0x69);
    modrmRR(dst, src);
    dword(static_cast<std::uint32_t>(value));
}

void Assembler::neg(int size, int reg) {
    rexForRR(size, 0, reg, size == 1);
    byte(size == 1 ? 0xF6 : 0xF7);
    modrmRR(3, reg);
}

void Assembler::notR(int size, int reg) {
    rexForRR(size, 0, reg, size == 1);
    byte(size == 1 ? 0xF6 : 0xF7);
    modrmRR(2, reg);
}

void Assembler::shiftCl(Shift op, int size, int reg) {
    rexForRR(size, 0, reg, size == 1);
    byte(size == 1 ? 0xD2 : 0xD3);
    modrmRR(static_cast<int>(op), reg);
}

void Assembler::shiftI(Shift op, int size, int reg, std::uint8_t amount) {
    rexForRR(size, 0, reg, size == 1);
    if (amount == 1) {
        byte(size == 1 ? 0xD0 : 0xD1);
        modrmRR(static_cast<int>(op), reg);
        return;
    }
    byte(size == 1 ? 0xC0 : 0xC1);
    modrmRR(static_cast<int>(op), reg);
    byte(amount);
}

void Assembler::cqo() {
    byte(0x48);
    byte(0x99);
}

void Assembler::cdq() {
    byte(0x99);
}

void Assembler::idiv(int size, int reg) {
    rexForRR(size, 0, reg, false);
    byte(0xF7);
    modrmRR(7, reg);
}

void Assembler::imulWide(int size, int reg) {
    rexForRR(size, 0, reg, false);
    byte(0xF7);
    modrmRR(5, reg);
}

void Assembler::div(int size, int reg) {
    rexForRR(size, 0, reg, false);
    byte(0xF7);
    modrmRR(6, reg);
}

void Assembler::setcc(Cc cc, int reg) {
    rexForRR(1, 0, reg, true);
    byte(0x0F);
    byte(static_cast<std::uint8_t>(0x90 + static_cast<int>(cc)));
    modrmRR(0, reg);
}

void Assembler::cmov(Cc cc, int dst, int src) {
    rexForRR(8, dst, src, false);
    byte(0x0F);
    byte(static_cast<std::uint8_t>(0x40 + static_cast<int>(cc)));
    modrmRR(dst, src);
}

void Assembler::callSymbol(int symbol) {
    byte(0xE8);
    relocations.push_back({here(), symbol, -4, false});
    dword(0);
}

void Assembler::callReg(int reg) {
    rex(false, 0, 0, reg, false);
    byte(0xFF);
    modrmRR(2, reg);
}

void Assembler::push(int reg) {
    rex(false, 0, 0, reg, false);
    byte(static_cast<std::uint8_t>(0x50 + (reg & 7)));
}

void Assembler::pop(int reg) {
    rex(false, 0, 0, reg, false);
    byte(static_cast<std::uint8_t>(0x58 + (reg & 7)));
}

void Assembler::ret() {
    byte(0xC3);
}

void Assembler::alignTo(int boundary) {
    static const std::uint8_t nops[9][9] = {
        {0x90},
        {0x66, 0x90},
        {0x0F, 0x1F, 0x00},
        {0x0F, 0x1F, 0x40, 0x00},
        {0x0F, 0x1F, 0x44, 0x00, 0x00},
        {0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00},
        {0x0F, 0x1F, 0x80, 0x00, 0x00, 0x00, 0x00},
        {0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x66, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}};
    int missing = static_cast<int>((boundary - here() % static_cast<std::uint32_t>(boundary)) %
                                   static_cast<std::uint32_t>(boundary));
    while (missing > 0) {
        const int size = missing > 9 ? 9 : missing;
        for (int i = 0; i < size; ++i) byte(nops[size - 1][i]);
        missing -= size;
    }
}

void Assembler::ud2() {
    byte(0x0F);
    byte(0x0B);
}

void Assembler::movsdXX(int dst, int src) {
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(0x28);
    modrmRR(dst, src);
}

void Assembler::movsdXM(bool single, int dst, const Mem& mem) {
    byte(single ? 0xF3 : 0xF2);
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(0x10);
    modrmM(dst, mem, 0);
}

void Assembler::movsdMX(bool single, const Mem& mem, int src) {
    byte(single ? 0xF3 : 0xF2);
    rexFor(4, src, mem, false);
    byte(0x0F);
    byte(0x11);
    modrmM(src, mem, 0);
}

void Assembler::movupsXM(int dst, const Mem& mem) {
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(0x10);
    modrmM(dst, mem, 0);
}

void Assembler::movupsMX(const Mem& mem, int src) {
    rexFor(4, src, mem, false);
    byte(0x0F);
    byte(0x11);
    modrmM(src, mem, 0);
}

void Assembler::sseXX(Sse op, bool single, int dst, int src) {
    byte(single ? 0xF3 : 0xF2);
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(static_cast<std::uint8_t>(op));
    modrmRR(dst, src);
}

void Assembler::sseXM(Sse op, bool single, int dst, const Mem& mem) {
    byte(single ? 0xF3 : 0xF2);
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(static_cast<std::uint8_t>(op));
    modrmM(dst, mem, 0);
}

void Assembler::ucomi(bool single, int a, int b) {
    if (!single) byte(0x66);
    rex(false, a, 0, b, false);
    byte(0x0F);
    byte(0x2E);
    modrmRR(a, b);
}

void Assembler::ucomiM(bool single, int a, const Mem& mem) {
    if (!single) byte(0x66);
    rexFor(4, a, mem, false);
    byte(0x0F);
    byte(0x2E);
    modrmM(a, mem, 0);
}

void Assembler::cvtsi2sd(bool single, int size, int dst, int src) {
    byte(single ? 0xF3 : 0xF2);
    rex(size == 8, dst, 0, src, false);
    byte(0x0F);
    byte(0x2A);
    modrmRR(dst, src);
}

void Assembler::cvttsd2si(bool single, int dst, int src) {
    byte(single ? 0xF3 : 0xF2);
    rex(true, dst, 0, src, false);
    byte(0x0F);
    byte(0x2C);
    modrmRR(dst, src);
}

void Assembler::cvtsd2ss(int dst, int src) {
    byte(0xF2);
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(0x5A);
    modrmRR(dst, src);
}

void Assembler::cvtss2sd(int dst, int src) {
    byte(0xF3);
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(0x5A);
    modrmRR(dst, src);
}

void Assembler::movqXR(int dst, int src) {
    byte(0x66);
    rex(true, dst, 0, src, false);
    byte(0x0F);
    byte(0x6E);
    modrmRR(dst, src);
}

void Assembler::movqRX(int dst, int src) {
    byte(0x66);
    rex(true, src, 0, dst, false);
    byte(0x0F);
    byte(0x7E);
    modrmRR(src, dst);
}

void Assembler::xorpd(int dst, int src) {
    byte(0x66);
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(0x57);
    modrmRR(dst, src);
}

void Assembler::andpdM(int dst, const Mem& mem) {
    byte(0x66);
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(0x54);
    modrmM(dst, mem, 0);
}

void Assembler::xorpdM(int dst, const Mem& mem) {
    byte(0x66);
    rexFor(4, dst, mem, false);
    byte(0x0F);
    byte(0x57);
    modrmM(dst, mem, 0);
}

void Assembler::roundsd(int dst, int src, std::uint8_t mode) {
    byte(0x66);
    rex(false, dst, 0, src, false);
    byte(0x0F);
    byte(0x3A);
    byte(0x0B);
    modrmRR(dst, src);
    byte(mode);
}
}
