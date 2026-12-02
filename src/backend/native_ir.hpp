#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kith::native {
enum class Kind : std::uint8_t { I1, I8, I16, I32, I64, F32, F64, Void };

inline bool isFloat(Kind kind) {
    return kind == Kind::F32 || kind == Kind::F64;
}

inline int byteSize(Kind kind) {
    switch (kind) {
        case Kind::I1:
        case Kind::I8: return 1;
        case Kind::I16: return 2;
        case Kind::I32:
        case Kind::F32: return 4;
        case Kind::Void: return 0;
        default: return 8;
    }
}

struct Value {
    enum class Tag : std::uint8_t { None, Reg, Const, Symbol };
    Tag tag = Tag::None;
    int reg = -1;
    std::int64_t number = 0;
    int symbol = -1;

    static Value none() { return {}; }
    static Value ofReg(int reg) {
        Value value;
        value.tag = Tag::Reg;
        value.reg = reg;
        return value;
    }
    static Value ofConst(std::int64_t number) {
        Value value;
        value.tag = Tag::Const;
        value.number = number;
        return value;
    }
    static Value ofSymbol(int symbol, std::int64_t offset) {
        Value value;
        value.tag = Tag::Symbol;
        value.symbol = symbol;
        value.number = offset;
        return value;
    }
    bool isReg() const { return tag == Tag::Reg; }
    bool isConst() const { return tag == Tag::Const; }
    bool isSymbol() const { return tag == Tag::Symbol; }
    bool isNone() const { return tag == Tag::None; }
    bool operator==(const Value& other) const {
        return tag == other.tag && reg == other.reg && number == other.number &&
            symbol == other.symbol;
    }
};

enum class Op : std::uint8_t {
    Copy, Add, Sub, Mul, SDiv, SRem, UDiv, URem, And, Or, Xor, Shl, LShr, AShr,
    FAdd, FSub, FMul, FDiv, FNeg, FSqrt,
    ICmp, FCmp, Select,
    ZExt, SExt, Trunc, SIToFP, FPToSI, FPToSISat, FPExt, FPTrunc, BitsToFloat, FloatToBits,
    Load, Store, Address,
    Call, Ret, Jump, Branch, CompareBranch, Unreachable, Phi, Frame, Opaque, Nop
};

enum class Cond : std::uint8_t {
    Eq, Ne, SLt, SLe, SGt, SGe, ULt, ULe, UGt, UGe,
    OEq, ONe, OLt, OLe, OGt, OGe, UEq, UNe, ULtF, ULeF, UGtF, UGeF, Ord, Uno
};

enum class Alias : std::uint8_t { Unknown, Header, Item, Field };

struct Memory {
    Value base;
    Value index;
    int scale = 1;
    std::int64_t disp = 0;
};

struct Inst {
    Op op = Op::Nop;
    Kind kind = Kind::I64;
    Kind from = Kind::I64;
    int dst = -1;
    Value a;
    Value b;
    Value c;
    Cond cond = Cond::Eq;
    Memory memory;
    Alias alias = Alias::Unknown;
    int target = -1;
    int other = -1;
    Value callee;
    std::vector<Value> args;
    std::vector<Kind> argKinds;
    std::vector<std::pair<int, Value>> incoming;
    bool fused = false;
    bool folded = false;
    bool pinned = false;
    bool variadic = false;
};

struct Block {
    std::string name;
    std::vector<Inst> insts;
};

struct Function {
    std::string name;
    std::vector<std::int64_t> frameSlots;
    std::vector<int> params;
    std::vector<Kind> paramKinds;
    Kind result = Kind::I64;
    std::vector<Block> blocks;
    std::vector<Kind> regKinds;

    int newReg(Kind kind) {
        regKinds.push_back(kind);
        return static_cast<int>(regKinds.size()) - 1;
    }
};

struct DataItem {
    int symbol = -1;
    std::vector<std::uint8_t> bytes;
    std::uint64_t size = 0;
    int align = 1;
    bool writable = false;
};

struct Module {
    std::vector<std::string> symbols;
    std::unordered_map<std::string, int> symbolIndex;
    std::vector<Function> functions;
    std::vector<DataItem> data;

    int symbol(const std::string& name) {
        const auto found = symbolIndex.find(name);
        if (found != symbolIndex.end()) return found->second;
        symbols.push_back(name);
        const int index = static_cast<int>(symbols.size()) - 1;
        symbolIndex.emplace(name, index);
        return index;
    }
};

bool parseModule(const std::string& text, Module& module, std::string& error);
void optimizeFunction(Function& function, int self);
void cleanFunction(Function& function);
}
