#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kith::native {
enum Gpr : std::uint8_t {
    RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15
};

enum class Cc : std::uint8_t {
    O = 0, NO = 1, B = 2, AE = 3, E = 4, NE = 5, BE = 6, A = 7,
    S = 8, NS = 9, P = 10, NP = 11, L = 12, GE = 13, LE = 14, G = 15
};

inline Cc invert(Cc cc) {
    return static_cast<Cc>(static_cast<std::uint8_t>(cc) ^ 1);
}

struct Mem {
    int base = -1;
    int index = -1;
    int scale = 1;
    std::int32_t disp = 0;
    int symbol = -1;

    static Mem at(int base, std::int32_t disp) {
        Mem mem;
        mem.base = base;
        mem.disp = disp;
        return mem;
    }
    static Mem rip(int symbol, std::int32_t disp) {
        Mem mem;
        mem.symbol = symbol;
        mem.disp = disp;
        return mem;
    }
};

struct Relocation {
    std::uint32_t offset = 0;
    int symbol = -1;
    std::int64_t addend = 0;
    bool absolute = false;
};

enum class Alu : std::uint8_t { Add = 0, Or = 1, And = 4, Sub = 5, Xor = 6, Cmp = 7 };
enum class Shift : std::uint8_t { Shl = 4, Shr = 5, Sar = 7 };
enum class Sse : std::uint8_t { Add = 0x58, Mul = 0x59, Sub = 0x5C, Div = 0x5E, Sqrt = 0x51 };

class Assembler {
public:
    std::vector<std::uint8_t> code;
    std::vector<Relocation> relocations;

    std::uint32_t here() const { return static_cast<std::uint32_t>(code.size()); }

    int newLabel();
    void bind(int label);
    void jmp(int label);
    void jcc(Cc cc, int label);
    void finish();
    std::uint32_t labelOffset(int label) const { return labels_[static_cast<std::size_t>(label)]; }

    void movRR(int size, int dst, int src);
    void movRI(int dst, std::int64_t value);
    void movRIKeep(int dst, std::int64_t value);
    void movRM(int size, int dst, const Mem& mem);
    void movMR(int size, const Mem& mem, int src);
    void movMI(int size, const Mem& mem, std::int32_t value);
    void movzx(int fromSize, int dst, int src);
    void movzxM(int fromSize, int dst, const Mem& mem);
    void movsx(int fromSize, int dst, int src);
    void movsxM(int fromSize, int dst, const Mem& mem);
    void lea(int dst, const Mem& mem);
    void aluRR(Alu op, int size, int dst, int src);
    void aluRI(Alu op, int size, int dst, std::int32_t value);
    void aluRM(Alu op, int size, int dst, const Mem& mem);
    void aluMI(Alu op, int size, const Mem& mem, std::int32_t value);
    void aluMR(Alu op, int size, const Mem& mem, int src);
    void testRR(int size, int a, int b);
    void testRI(int size, int a, std::int32_t value);
    void imulRR(int size, int dst, int src);
    void imulRM(int size, int dst, const Mem& mem);
    void imulRRI(int size, int dst, int src, std::int32_t value);
    void neg(int size, int reg);
    void notR(int size, int reg);
    void shiftCl(Shift op, int size, int reg);
    void shiftI(Shift op, int size, int reg, std::uint8_t amount);
    void cqo();
    void cdq();
    void idiv(int size, int reg);
    void imulWide(int size, int reg);
    void div(int size, int reg);
    void setcc(Cc cc, int reg);
    void cmov(Cc cc, int dst, int src);
    void callSymbol(int symbol);
    void callReg(int reg);
    void push(int reg);
    void pop(int reg);
    void ret();
    void ud2();
    void alignTo(int boundary);

    void movsdXX(int dst, int src);
    void movsdXM(bool single, int dst, const Mem& mem);
    void movsdMX(bool single, const Mem& mem, int src);
    void movupsXM(int dst, const Mem& mem);
    void movupsMX(const Mem& mem, int src);
    void sseXX(Sse op, bool single, int dst, int src);
    void sseXM(Sse op, bool single, int dst, const Mem& mem);
    void ucomi(bool single, int a, int b);
    void ucomiM(bool single, int a, const Mem& mem);
    void cvtsi2sd(bool single, int size, int dst, int src);
    void cvttsd2si(bool single, int dst, int src);
    void cvtsd2ss(int dst, int src);
    void cvtss2sd(int dst, int src);
    void movqXR(int dst, int src);
    void movqRX(int dst, int src);
    void xorpd(int dst, int src);
    void andpdM(int dst, const Mem& mem);
    void xorpdM(int dst, const Mem& mem);
    void roundsd(int dst, int src, std::uint8_t mode);

private:
    void byte(std::uint8_t value) { code.push_back(value); }
    void dword(std::uint32_t value);
    void qword(std::uint64_t value);
    void rex(bool wide, int reg, int index, int base, bool force);
    void rexFor(int size, int reg, const Mem& mem, bool byteReg);
    void rexForRR(int size, int reg, int rm, bool byteReg);
    void modrmRR(int reg, int rm);
    void modrmM(int reg, const Mem& mem, int trailing);
    void prefix16(int size);

    std::vector<std::uint32_t> labels_;
    struct Fixup {
        std::uint32_t at;
        int label;
    };
    std::vector<Fixup> fixups_;
};
}
