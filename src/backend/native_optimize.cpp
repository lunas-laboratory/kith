#include "native_ir.hpp"
#include "native_passes.hpp"
#include <algorithm>

namespace kith::native {
namespace {
bool pure(Op op) {
    switch (op) {
        case Op::Call:
        case Op::Store:
        case Op::Ret:
        case Op::Jump:
        case Op::Branch:
        case Op::CompareBranch:
        case Op::Unreachable:
        case Op::Opaque:
            return false;
        default:
            return true;
    }
}

std::int64_t fitWidth(std::int64_t value, Kind kind) {
    switch (kind) {
        case Kind::I1: return value & 1;
        case Kind::I8: return static_cast<std::int8_t>(value);
        case Kind::I16: return static_cast<std::int16_t>(value);
        case Kind::I32: return static_cast<std::int32_t>(value);
        default: return value;
    }
}

std::uint64_t unsignedWidth(std::int64_t value, Kind kind) {
    switch (kind) {
        case Kind::I1: return static_cast<std::uint64_t>(value) & 1;
        case Kind::I8: return static_cast<std::uint8_t>(value);
        case Kind::I16: return static_cast<std::uint16_t>(value);
        case Kind::I32: return static_cast<std::uint32_t>(value);
        default: return static_cast<std::uint64_t>(value);
    }
}

bool foldBinary(Op op, Kind kind, std::int64_t a, std::int64_t b, std::int64_t& result) {
    const auto ua = static_cast<std::uint64_t>(a);
    const auto ub = static_cast<std::uint64_t>(b);
    switch (op) {
        case Op::Add: result = static_cast<std::int64_t>(ua + ub); break;
        case Op::Sub: result = static_cast<std::int64_t>(ua - ub); break;
        case Op::Mul: result = static_cast<std::int64_t>(ua * ub); break;
        case Op::And: result = a & b; break;
        case Op::Or: result = a | b; break;
        case Op::Xor: result = a ^ b; break;
        case Op::Shl:
            if (b < 0 || b >= 64) return false;
            result = static_cast<std::int64_t>(ua << b);
            break;
        case Op::AShr:
            if (b < 0 || b >= 64) return false;
            result = fitWidth(a, kind) >> b;
            break;
        case Op::LShr:
            if (b < 0 || b >= 64) return false;
            result = static_cast<std::int64_t>(unsignedWidth(a, kind) >> b);
            break;
        case Op::SDiv:
            if (fitWidth(b, kind) == 0 || (fitWidth(b, kind) == -1)) return false;
            result = fitWidth(a, kind) / fitWidth(b, kind);
            break;
        case Op::SRem:
            if (fitWidth(b, kind) == 0 || (fitWidth(b, kind) == -1)) return false;
            result = fitWidth(a, kind) % fitWidth(b, kind);
            break;
        default:
            return false;
    }
    result = fitWidth(result, kind);
    return true;
}

bool foldCompare(Cond cond, Kind kind, std::int64_t a, std::int64_t b) {
    const std::int64_t sa = fitWidth(a, kind);
    const std::int64_t sb = fitWidth(b, kind);
    const std::uint64_t ua = unsignedWidth(a, kind);
    const std::uint64_t ub = unsignedWidth(b, kind);
    switch (cond) {
        case Cond::Eq: return ua == ub;
        case Cond::Ne: return ua != ub;
        case Cond::SLt: return sa < sb;
        case Cond::SLe: return sa <= sb;
        case Cond::SGt: return sa > sb;
        case Cond::SGe: return sa >= sb;
        case Cond::ULt: return ua < ub;
        case Cond::ULe: return ua <= ub;
        case Cond::UGt: return ua > ub;
        case Cond::UGe: return ua >= ub;
        default: return false;
    }
}

class Cleaner {
public:
    explicit Cleaner(Function& function) : f_(function) {}

    void run() {
        threadJumps();
        removeUnreachable();
        count();
        threadPhiBranches();
        threadJumps();
        removeUnreachable();
        mergeBlocks();
        for (int round = 0; round < 4; ++round) {
            count();
            propagateConstants();
            count();
            forwardCopies();
            count();
            simplify();
            count();
            foldAddresses();
            foldLocalAddresses();
            count();
            fuseBitcasts();
            count();
            const bool removed = removeDead();
            count();
            reuseValues();
            count();
            const bool folded = foldIntoDefinitions();
            if (!removed && !folded) break;
        }
        count();
        removeDead();
    }

private:
    void count() {
        const std::size_t regs = f_.regKinds.size();
        defs_.assign(regs, 0);
        uses_.assign(regs, 0);
        def_.assign(regs, nullptr);
        for (const int param : f_.params) ++defs_[static_cast<std::size_t>(param)];
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts) {
                if (inst.dst >= 0) {
                    ++defs_[static_cast<std::size_t>(inst.dst)];
                    def_[static_cast<std::size_t>(inst.dst)] = &inst;
                }
                forEachUse(inst, [&](Value& value) {
                    if (value.isReg()) ++uses_[static_cast<std::size_t>(value.reg)];
                });
            }
    }

    bool single(int reg) const {
        return reg >= 0 && defs_[static_cast<std::size_t>(reg)] == 1;
    }

    Inst* definition(int reg) const {
        return single(reg) ? def_[static_cast<std::size_t>(reg)] : nullptr;
    }

    void fuseBitcasts() {
        bool changed = false;
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts) {
                if (inst.op == Op::Store && inst.kind == Kind::I64 && inst.c.isReg() &&
                    uses_[static_cast<std::size_t>(inst.c.reg)] == 1) {
                    Inst* source = definition(inst.c.reg);
                    if (source && source->op == Op::FloatToBits && source->from == Kind::F64) {
                        inst.kind = Kind::F64;
                        inst.c = source->a;
                        changed = true;
                    }
                }
                if (inst.op == Op::BitsToFloat && inst.kind == Kind::F64 && inst.a.isReg() &&
                    uses_[static_cast<std::size_t>(inst.a.reg)] == 1) {
                    Inst* source = definition(inst.a.reg);
                    bool quiet = source && &block.insts.front() <= source && source < &inst;
                    for (const Inst* between = source + 1; quiet && between < &inst; ++between)
                        if (between->op == Op::Store || between->op == Op::Call) quiet = false;
                    if (quiet && source->op == Op::Load && source->kind == Kind::I64) {
                        const int dst = inst.dst;
                        Inst load = *source;
                        load.kind = Kind::F64;
                        load.dst = dst;
                        source->op = Op::Nop;
                        source->dst = -1;
                        inst = load;
                        changed = true;
                    }
                }
            }
        if (!changed) return;
        for (auto& block : f_.blocks) {
            std::vector<Inst> kept;
            kept.reserve(block.insts.size());
            for (auto& inst : block.insts)
                if (inst.op != Op::Nop) kept.push_back(std::move(inst));
            block.insts = std::move(kept);
        }
    }

    std::vector<int> predecessorCounts() const {
        std::vector<int> counts(f_.blocks.size(), 0);
        for (const auto& block : f_.blocks)
            for (const int next : successors(block)) ++counts[static_cast<std::size_t>(next)];
        return counts;
    }

    void threadPhiBranches() {
        for (std::size_t m = 0; m < f_.blocks.size(); ++m) {
            Block& merge = f_.blocks[m];
            if (merge.insts.size() < 2 || merge.insts.size() > 3) continue;
            const Inst& phi = merge.insts.front();
            const Inst& branch = merge.insts.back();
            if (phi.op != Op::Phi || branch.op != Op::Branch || !branch.a.isReg()) continue;
            if (uses_[static_cast<std::size_t>(phi.dst)] != 1) continue;
            bool direct = branch.a.reg == phi.dst;
            if (merge.insts.size() == 3) {
                const Inst& test = merge.insts[1];
                direct = test.op == Op::ICmp && test.cond == Cond::Ne && test.a.isReg() &&
                    test.a.reg == phi.dst && test.b.isConst() && test.b.number == 0 &&
                    test.dst == branch.a.reg && uses_[static_cast<std::size_t>(test.dst)] == 1;
            }
            if (!direct) continue;
            bool clean = true;
            for (const int target : {branch.target, branch.other})
                for (const auto& inst : f_.blocks[static_cast<std::size_t>(target)].insts)
                    if (inst.op == Op::Phi) clean = false;
            if (!clean) continue;
            std::vector<std::pair<int, Value>> rewired;
            for (const auto& [from, value] : phi.incoming) {
                Block& source = f_.blocks[static_cast<std::size_t>(from)];
                if (source.insts.empty() || source.insts.back().op != Op::Jump ||
                    source.insts.back().target != static_cast<int>(m)) {
                    clean = false;
                    break;
                }
                Value flag = value;
                if (value.isReg()) {
                    Inst* widen = definition(value.reg);
                    if (widen && widen->op == Op::ZExt && widen->from == Kind::I1) flag = widen->a;
                    else if (f_.regKinds[static_cast<std::size_t>(value.reg)] != Kind::I1) {
                        clean = false;
                        break;
                    }
                }
                rewired.emplace_back(from, flag);
            }
            if (!clean) continue;
            for (const auto& [from, flag] : rewired) {
                Inst& last = f_.blocks[static_cast<std::size_t>(from)].insts.back();
                if (flag.isConst()) {
                    last.target = (flag.number & 1) ? branch.target : branch.other;
                    continue;
                }
                Inst replacement;
                replacement.op = Op::Branch;
                replacement.a = flag;
                replacement.target = branch.target;
                replacement.other = branch.other;
                last = replacement;
            }
            merge.insts.clear();
        }
    }

    void mergeBlocks() {
        const std::vector<int> counts = predecessorCounts();
        for (std::size_t b = 0; b < f_.blocks.size(); ++b) {
            for (int guard = 0; guard < 1024; ++guard) {
                Block& block = f_.blocks[b];
                if (block.insts.empty() || block.insts.back().op != Op::Jump) break;
                const int next = block.insts.back().target;
                if (next == static_cast<int>(b) || next == 0 || counts[static_cast<std::size_t>(next)] != 1) break;
                Block& following = f_.blocks[static_cast<std::size_t>(next)];
                if (following.insts.empty() || following.insts.front().op == Op::Phi) break;
                block.insts.pop_back();
                for (auto& inst : following.insts) block.insts.push_back(std::move(inst));
                following.insts.clear();
                for (const int after : successors(f_.blocks[b]))
                    for (auto& inst : f_.blocks[static_cast<std::size_t>(after)].insts)
                        if (inst.op == Op::Phi)
                            for (auto& entry : inst.incoming)
                                if (entry.first == next) entry.first = static_cast<int>(b);
            }
        }
    }

    static bool reusable(const Inst& inst) {
        switch (inst.op) {
            case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
            case Op::Shl: case Op::LShr: case Op::AShr: case Op::FAdd: case Op::FSub: case Op::FMul:
            case Op::FDiv: case Op::ICmp: case Op::FCmp: case Op::ZExt: case Op::SExt: case Op::Trunc:
            case Op::SIToFP: case Op::FPToSI: case Op::Address: case Op::FNeg:
            case Op::BitsToFloat: case Op::FloatToBits:
                return true;
            default:
                return false;
        }
    }

    static bool sameMemory(const Memory& a, const Memory& b) {
        return a.base == b.base && a.index == b.index && a.scale == b.scale && a.disp == b.disp;
    }

    static bool sameComputation(const Inst& a, const Inst& b) {
        if (a.op != b.op || a.kind != b.kind || a.from != b.from || a.cond != b.cond) return false;
        if (a.op == Op::Address) return sameMemory(a.memory, b.memory);
        const bool commutes = a.op == Op::Add || a.op == Op::Mul || a.op == Op::And || a.op == Op::Or ||
            a.op == Op::Xor || a.op == Op::FAdd || a.op == Op::FMul;
        if (a.a == b.a && a.b == b.b) return true;
        return commutes && a.a == b.b && a.b == b.a;
    }

    void reuseValues() {
        const std::vector<int> order = reversePostorder(f_);
        const std::vector<int> counts = predecessorCounts();
        std::vector<int> parents(f_.blocks.size(), -1);
        for (std::size_t p = 0; p < f_.blocks.size(); ++p)
            for (const int next : successors(f_.blocks[p])) parents[static_cast<std::size_t>(next)] = static_cast<int>(p);
        std::vector<std::vector<const Inst*>> available(f_.blocks.size());
        std::vector<bool> done(f_.blocks.size(), false);
        for (const int b : order) {
            std::vector<const Inst*> known;
            int parent = -1;
            if (counts[static_cast<std::size_t>(b)] == 1) parent = parents[static_cast<std::size_t>(b)];
            if (parent >= 0 && done[static_cast<std::size_t>(parent)]) known = available[static_cast<std::size_t>(parent)];
            for (auto& inst : f_.blocks[static_cast<std::size_t>(b)].insts) {
                if (reusable(inst) && inst.dst >= 0 && single(inst.dst)) {
                    const Inst* match = nullptr;
                    for (const Inst* earlier : known)
                        if (sameComputation(*earlier, inst)) match = earlier;
                    if (match) {
                        const int dst = inst.dst;
                        const Kind kind = f_.regKinds[static_cast<std::size_t>(dst)];
                        const int from = match->dst;
                        inst = Inst{};
                        inst.op = Op::Copy;
                        inst.kind = kind;
                        inst.dst = dst;
                        inst.a = Value::ofReg(from);
                        continue;
                    }
                }
                if (inst.dst >= 0) {
                    const int written = inst.dst;
                    std::vector<const Inst*> kept;
                    for (const Inst* earlier : known) {
                        bool stale = earlier->dst == written;
                        forEachUse(*earlier, [&](const Value& value) {
                            stale = stale || (value.isReg() && value.reg == written);
                        });
                        if (!stale) kept.push_back(earlier);
                    }
                    known = std::move(kept);
                }
                if (reusable(inst) && inst.dst >= 0 && single(inst.dst)) {
                    if (known.size() >= 48) known.erase(known.begin());
                    known.push_back(&inst);
                }
            }
            available[static_cast<std::size_t>(b)] = std::move(known);
            done[static_cast<std::size_t>(b)] = true;
        }
    }

    void threadJumps() {
        const auto forward = [&](int target) {
            for (int guard = 0; guard < 16; ++guard) {
                const Block& block = f_.blocks[static_cast<std::size_t>(target)];
                if (block.insts.size() != 1 || block.insts.front().op != Op::Jump) return target;
                const int next = block.insts.front().target;
                if (next == target) return target;
                for (const auto& inst : f_.blocks[static_cast<std::size_t>(next)].insts)
                    if (inst.op == Op::Phi) return target;
                target = next;
            }
            return target;
        };
        for (auto& block : f_.blocks) {
            if (block.insts.empty()) continue;
            Inst& last = block.insts.back();
            if (last.op == Op::Jump || last.op == Op::Branch) {
                last.target = forward(last.target);
                if (last.op == Op::Branch) last.other = forward(last.other);
            }
        }
    }

    bool foldIntoDefinitions() {
        bool changed = false;
        for (auto& block : f_.blocks) {
            auto& insts = block.insts;
            for (std::size_t i = 0; i < insts.size(); ++i) {
                Inst& copy = insts[i];
                if (copy.op != Op::Copy || !copy.a.isReg() || copy.dst == copy.a.reg) continue;
                const int temp = copy.a.reg;
                const int variable = copy.dst;
                if (uses_[static_cast<std::size_t>(temp)] != 1 || defs_[static_cast<std::size_t>(temp)] != 1)
                    continue;
                if (isFloat(f_.regKinds[static_cast<std::size_t>(temp)]) !=
                    isFloat(f_.regKinds[static_cast<std::size_t>(variable)]))
                    continue;
                std::size_t at = i;
                bool found = false;
                bool clash = false;
                const std::size_t limit = i > 48 ? i - 48 : 0;
                while (at > limit) {
                    --at;
                    Inst& before = insts[at];
                    if (before.dst == temp) {
                        found = true;
                        break;
                    }
                    if (before.dst == variable) clash = true;
                    forEachUse(before, [&](Value& value) {
                        if (value.isReg() && value.reg == variable) clash = true;
                    });
                    if (clash) break;
                }
                if (!found || clash || insts[at].op == Op::Phi) continue;
                insts[at].dst = variable;
                copy = Inst{};
                changed = true;
            }
            if (!changed) continue;
            std::vector<Inst> kept;
            kept.reserve(insts.size());
            for (auto& inst : insts)
                if (inst.op != Op::Nop) kept.push_back(std::move(inst));
            insts = std::move(kept);
        }
        return changed;
    }

    void foldLocalAddresses() {
        for (auto& block : f_.blocks) {
            std::vector<std::pair<int, Memory>> known;
            for (auto& inst : block.insts) {
                const bool access = inst.op == Op::Load || inst.op == Op::Store || inst.op == Op::Address;
                if (access && inst.memory.base.isReg()) {
                    for (const auto& [reg, memory] : known) {
                        if (reg != inst.memory.base.reg) continue;
                        if (!memory.index.isNone() && !inst.memory.index.isNone()) break;
                        if (memory.base.isSymbol() && (!memory.index.isNone() || !inst.memory.index.isNone()))
                            break;
                        const std::int64_t disp = memory.disp + inst.memory.disp;
                        if (disp < INT32_MIN / 2 || disp > INT32_MAX / 2) break;
                        Memory merged = inst.memory;
                        merged.base = memory.base;
                        merged.disp = disp;
                        if (!memory.index.isNone()) {
                            merged.index = memory.index;
                            merged.scale = memory.scale;
                        }
                        inst.memory = merged;
                        break;
                    }
                }
                if (inst.dst < 0) continue;
                std::vector<std::pair<int, Memory>> kept;
                for (const auto& entry : known) {
                    const bool stale = entry.first == inst.dst ||
                        (entry.second.base.isReg() && entry.second.base.reg == inst.dst) ||
                        (entry.second.index.isReg() && entry.second.index.reg == inst.dst);
                    if (!stale) kept.push_back(entry);
                }
                known = std::move(kept);
                if (inst.op == Op::Address && single(inst.dst) && inst.memory.base.isReg() &&
                    inst.memory.base.reg != inst.dst &&
                    !(inst.memory.index.isReg() && inst.memory.index.reg == inst.dst)) {
                    if (known.size() >= 32) known.erase(known.begin());
                    known.emplace_back(inst.dst, inst.memory);
                }
            }
        }
    }

    void removeUnreachable() {
        std::vector<bool> reached(f_.blocks.size(), false);
        std::vector<int> work = {0};
        reached[0] = true;
        while (!work.empty()) {
            const int at = work.back();
            work.pop_back();
            for (const int next : successors(f_.blocks[static_cast<std::size_t>(at)]))
                if (!reached[static_cast<std::size_t>(next)]) {
                    reached[static_cast<std::size_t>(next)] = true;
                    work.push_back(next);
                }
        }
        for (std::size_t i = 0; i < f_.blocks.size(); ++i)
            if (!reached[i]) f_.blocks[i].insts.clear();
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts)
                if (inst.op == Op::Phi) {
                    std::vector<std::pair<int, Value>> kept;
                    for (const auto& entry : inst.incoming)
                        if (reached[static_cast<std::size_t>(entry.first)]) kept.push_back(entry);
                    inst.incoming = std::move(kept);
                }
    }

    void propagateConstants() {
        std::vector<Value> replace(f_.regKinds.size());
        bool any = false;
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts) {
                if (inst.op != Op::Copy || inst.pinned || !single(inst.dst)) continue;
                if (inst.a.isConst() || inst.a.isSymbol() || (inst.a.isReg() && single(inst.a.reg))) {
                    replace[static_cast<std::size_t>(inst.dst)] = inst.a;
                    any = true;
                }
            }
        if (!any) return;
        const auto resolve = [&](Value value) {
            int guard = 0;
            while (value.isReg() && !replace[static_cast<std::size_t>(value.reg)].isNone() &&
                   guard++ < 64)
                value = replace[static_cast<std::size_t>(value.reg)];
            return value;
        };
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts)
                forEachUse(inst, [&](Value& value) {
                    if (value.isReg()) value = resolve(value);
                });
    }

    void forwardCopies() {
        std::unordered_map<int, int> source;
        std::unordered_map<int, std::vector<int>> readers;
        for (auto& block : f_.blocks) {
            source.clear();
            readers.clear();
            for (auto& inst : block.insts) {
                forEachUse(inst, [&](Value& value) {
                    if (!value.isReg()) return;
                    const auto found = source.find(value.reg);
                    if (found != source.end()) value.reg = found->second;
                });
                if (inst.dst < 0) continue;
                source.erase(inst.dst);
                const auto stale = readers.find(inst.dst);
                if (stale != readers.end()) {
                    for (const int temp : stale->second) {
                        const auto entry = source.find(temp);
                        if (entry != source.end() && entry->second == inst.dst) source.erase(entry);
                    }
                    readers.erase(stale);
                }
                if (inst.op == Op::Copy && single(inst.dst) && inst.a.isReg() &&
                    inst.a.reg != inst.dst &&
                    isFloat(f_.regKinds[static_cast<std::size_t>(inst.dst)]) ==
                        isFloat(f_.regKinds[static_cast<std::size_t>(inst.a.reg)])) {
                    source[inst.dst] = inst.a.reg;
                    readers[inst.a.reg].push_back(inst.dst);
                }
            }
        }
    }

    void simplify() {
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts) simplifyInst(inst);
    }

    void toCopy(Inst& inst, Value value) {
        const int dst = inst.dst;
        const Kind kind = inst.kind;
        inst = Inst{};
        inst.op = Op::Copy;
        inst.kind = kind;
        inst.dst = dst;
        inst.a = value;
    }

    void simplifyInst(Inst& inst) {
        switch (inst.op) {
            case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or:
            case Op::Xor: case Op::Shl: case Op::AShr: case Op::LShr: case Op::SDiv:
            case Op::SRem: {
                std::int64_t result = 0;
                if (inst.a.isConst() && inst.b.isConst() &&
                    foldBinary(inst.op, inst.kind, inst.a.number, inst.b.number, result))
                    return toCopy(inst, Value::ofConst(result));
                const bool commutes = inst.op == Op::Add || inst.op == Op::Mul ||
                    inst.op == Op::And || inst.op == Op::Or || inst.op == Op::Xor;
                if (commutes && inst.a.isConst() && !inst.b.isConst()) std::swap(inst.a, inst.b);
                if (!inst.b.isConst()) return;
                const std::int64_t b = inst.b.number;
                if ((b == 0 && (inst.op == Op::Add || inst.op == Op::Sub || inst.op == Op::Or ||
                                inst.op == Op::Xor || inst.op == Op::Shl ||
                                inst.op == Op::AShr || inst.op == Op::LShr)) ||
                    (b == 1 && (inst.op == Op::Mul || inst.op == Op::SDiv)))
                    return toCopy(inst, inst.a);
                if (b == 0 && (inst.op == Op::Mul || inst.op == Op::And))
                    return toCopy(inst, Value::ofConst(0));
                if (inst.op == Op::Add && inst.a.isSymbol())
                    return toCopy(inst, Value::ofSymbol(inst.a.symbol, inst.a.number + b));
                return;
            }
            case Op::ICmp: {
                if (inst.a.isConst() && inst.b.isConst())
                    return toCopy(inst, Value::ofConst(foldCompare(inst.cond, inst.from,
                                                                   inst.a.number, inst.b.number)));
                if (!inst.a.isReg() || !inst.b.isConst() || inst.b.number != 0 ||
                    (inst.cond != Cond::Ne && inst.cond != Cond::Eq))
                    return;
                Inst* source = definition(inst.a.reg);
                if (source && (source->op == Op::SRem || source->op == Op::URem) && source->b.isConst() &&
                    source->b.number > 1 && (source->b.number & (source->b.number - 1)) == 0 &&
                    uses_[static_cast<std::size_t>(inst.a.reg)] == 1) {
                    source->op = Op::And;
                    source->b = Value::ofConst(source->b.number - 1);
                    return;
                }
                if (!source || source->op != Op::ZExt || source->from != Kind::I1) return;
                const Value flag = source->a;
                if (inst.cond == Cond::Ne) {
                    toCopy(inst, flag);
                    inst.kind = Kind::I1;
                    return;
                }
                const int dst = inst.dst;
                inst = Inst{};
                inst.op = Op::Xor;
                inst.kind = Kind::I1;
                inst.dst = dst;
                inst.a = flag;
                inst.b = Value::ofConst(1);
                return;
            }
            case Op::FMul:
                if (inst.kind == Kind::F64 && inst.a.isConst() && !inst.b.isConst()) std::swap(inst.a, inst.b);
                if (inst.kind == Kind::F64 && inst.b.isConst() && inst.b.number == 0x4000000000000000LL) {
                    inst.op = Op::FAdd;
                    inst.b = inst.a;
                }
                return;
            case Op::FloatToBits:
            case Op::BitsToFloat:
                if (inst.a.isConst()) {
                    std::int64_t bits = inst.a.number;
                    if (inst.op == Op::FloatToBits && inst.from == Kind::F32) bits &= 0xFFFFFFFFLL;
                    const Kind kind = inst.kind;
                    toCopy(inst, Value::ofConst(bits));
                    inst.kind = kind;
                }
                return;
            case Op::ZExt: case Op::SExt: case Op::Trunc:
                if (inst.a.isConst()) {
                    std::int64_t value = inst.op == Op::SExt ? fitWidth(inst.a.number, inst.from)
                        : static_cast<std::int64_t>(unsignedWidth(inst.a.number, inst.from));
                    if (inst.op == Op::Trunc) value = fitWidth(inst.a.number, inst.kind);
                    if (inst.kind == Kind::I1) value &= 1;
                    return toCopy(inst, Value::ofConst(value));
                }
                return;
            case Op::Select:
                if (inst.a.isConst()) return toCopy(inst, (inst.a.number & 1) ? inst.b : inst.c);
                if (inst.b == inst.c) return toCopy(inst, inst.b);
                return;
            case Op::Branch:
                if (inst.a.isConst()) {
                    const int target = (inst.a.number & 1) ? inst.target : inst.other;
                    inst = Inst{};
                    inst.op = Op::Jump;
                    inst.target = target;
                }
                return;
            default:
                return;
        }
    }

    bool steady(const Value& value) const {
        return !value.isReg() || single(value.reg);
    }

    void foldAddresses() {
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts) {
                const bool access = inst.op == Op::Load || inst.op == Op::Store ||
                    inst.op == Op::Address;
                if (!access) continue;
                for (int depth = 0; depth < 4; ++depth) {
                    if (!inst.memory.base.isReg()) break;
                    Inst* source = definition(inst.memory.base.reg);
                    if (!source || source->op != Op::Address || source == &inst) break;
                    const Memory& inner = source->memory;
                    if (!steady(inner.base) || !steady(inner.index)) break;
                    if (!inner.index.isNone() && !inst.memory.index.isNone()) break;
                    const std::int64_t disp = inner.disp + inst.memory.disp;
                    if (disp < INT32_MIN / 2 || disp > INT32_MAX / 2) break;
                    if (inner.base.isSymbol() && (!inner.index.isNone() || !inst.memory.index.isNone()))
                        break;
                    Memory merged = inst.memory;
                    merged.base = inner.base;
                    merged.disp = disp;
                    if (!inner.index.isNone()) {
                        merged.index = inner.index;
                        merged.scale = inner.scale;
                    }
                    inst.memory = merged;
                }
                if (inst.memory.base.isSymbol()) {
                    inst.memory.disp += inst.memory.base.number;
                    inst.memory.base.number = 0;
                }
                if (inst.memory.base.isConst() && inst.memory.index.isNone() &&
                    inst.op == Op::Address)
                    toCopy(inst, Value::ofConst(inst.memory.base.number + inst.memory.disp));
            }
    }

    bool removeDead() {
        bool changed = false;
        bool again = true;
        count();
        while (again) {
            again = false;
            for (auto block = f_.blocks.rbegin(); block != f_.blocks.rend(); ++block) {
                auto& insts = block->insts;
                for (auto inst = insts.rbegin(); inst != insts.rend(); ++inst) {
                    if (inst->op == Op::Nop) continue;
                    const bool dead = inst->dst >= 0 && pure(inst->op) &&
                        uses_[static_cast<std::size_t>(inst->dst)] == 0;
                    const bool selfCopy = inst->op == Op::Copy && inst->a.isReg() && inst->a.reg == inst->dst;
                    if (!dead && !selfCopy) continue;
                    forEachUse(*inst, [&](const Value& value) {
                        if (value.isReg() && uses_[static_cast<std::size_t>(value.reg)] > 0)
                            --uses_[static_cast<std::size_t>(value.reg)];
                    });
                    *inst = Inst{};
                    again = true;
                    changed = true;
                }
            }
        }
        if (!changed) return false;
        for (auto& block : f_.blocks) {
            std::vector<Inst> kept;
            kept.reserve(block.insts.size());
            for (auto& inst : block.insts)
                if (inst.op != Op::Nop) kept.push_back(std::move(inst));
            block.insts = std::move(kept);
        }
        return true;
    }

    Function& f_;
    std::vector<int> defs_;
    std::vector<int> uses_;
    std::vector<Inst*> def_;
};
}

namespace {
bool cheap(const Inst& inst) {
    switch (inst.op) {
        case Op::Copy: case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or:
        case Op::Xor: case Op::Shl: case Op::LShr: case Op::AShr: case Op::Address:
        case Op::ZExt: case Op::SExt: case Op::Trunc: case Op::ICmp: case Op::Select:
            return !isFloat(inst.kind);
        case Op::SDiv: case Op::SRem: case Op::UDiv: case Op::URem:
            return !isFloat(inst.kind) && inst.b.isConst() && inst.b.number > 1 &&
                (inst.b.number & (inst.b.number - 1)) == 0;
        default:
            return false;
    }
}

class BranchFlattener {
public:
    explicit BranchFlattener(Function& function) : f_(function) {}

    void findUses() {
        useBlock_.assign(f_.regKinds.size(), -1);
        for (std::size_t b = 0; b < f_.blocks.size(); ++b)
            for (const auto& inst : f_.blocks[b].insts)
                forEachUse(inst, [&](const Value& value) {
                    if (!value.isReg()) return;
                    int& seen = useBlock_[static_cast<std::size_t>(value.reg)];
                    if (seen == -1) seen = static_cast<int>(b);
                    else if (seen != static_cast<int>(b)) seen = -2;
                });
    }

    void run() {
        findUses();
        defs_.assign(f_.regKinds.size(), 0);
        for (const int param : f_.params) ++defs_[static_cast<std::size_t>(param)];
        for (const auto& block : f_.blocks)
            for (const auto& inst : block.insts)
                if (inst.dst >= 0) ++defs_[static_cast<std::size_t>(inst.dst)];
        predecessors_.assign(f_.blocks.size(), 0);
        for (const auto& block : f_.blocks)
            for (const int next : successors(block)) ++predecessors_[static_cast<std::size_t>(next)];
        for (std::size_t b = 0; b < f_.blocks.size(); ++b) flatten(static_cast<int>(b));
    }

private:
    bool simpleSide(int side, int merge, int from) const {
        if (side == merge) return true;
        const Block& block = f_.blocks[static_cast<std::size_t>(side)];
        if (predecessors_[static_cast<std::size_t>(side)] != 1 || block.insts.empty()) return false;
        if (block.insts.back().op != Op::Jump || block.insts.back().target != merge) return false;
        if (block.insts.size() > 5) return false;
        for (std::size_t i = 0; i + 1 < block.insts.size(); ++i)
            if (!cheap(block.insts[i]) || block.insts[i].dst < 0) return false;
        return side != from;
    }

    bool usedElsewhere(int reg, int side) const {
        if (static_cast<std::size_t>(reg) >= defs_.size() || defs_[static_cast<std::size_t>(reg)] != 1) return true;
        if (static_cast<std::size_t>(reg) >= useBlock_.size()) return true;
        const int where = useBlock_[static_cast<std::size_t>(reg)];
        return where != -1 && where != side;
    }

    void useKnownLowBits(Block& head, const Inst& branch) {
        const Inst* compare = nullptr;
        const Inst* mask = nullptr;
        for (const auto& inst : head.insts)
            if (inst.dst == branch.a.reg) compare = &inst;
        if (!compare || compare->op != Op::ICmp || !compare->b.isConst() || compare->b.number != 0 ||
            !compare->a.isReg() || (compare->cond != Cond::Eq && compare->cond != Cond::Ne))
            return;
        for (const auto& inst : head.insts)
            if (inst.dst == compare->a.reg) mask = &inst;
        if (!mask || mask->op != Op::And || !mask->b.isConst() || !mask->a.isReg()) return;
        int low = 0;
        while (low < 62 && ((mask->b.number >> low) & 1)) ++low;
        const int zeroSide = compare->cond == Cond::Eq ? branch.target : branch.other;
        const Value number = mask->a;
        for (auto& inst : f_.blocks[static_cast<std::size_t>(zeroSide)].insts) {
            if (inst.op != Op::SDiv || !(inst.a == number) || !inst.b.isConst() || inst.b.number <= 1) continue;
            int shift = 0;
            while ((std::int64_t{1} << shift) < inst.b.number) ++shift;
            if ((std::int64_t{1} << shift) != inst.b.number || shift > low) continue;
            inst.op = Op::AShr;
            inst.b = Value::ofConst(shift);
        }
    }

    int mergeOf(int side) const {
        const Block& block = f_.blocks[static_cast<std::size_t>(side)];
        if (block.insts.empty() || block.insts.back().op != Op::Jump) return -1;
        return block.insts.back().target;
    }

    void flatten(int at) {
        Block& head = f_.blocks[static_cast<std::size_t>(at)];
        if (head.insts.empty() || head.insts.back().op != Op::Branch) return;
        const Inst branch = head.insts.back();
        if (!branch.a.isReg() || branch.target == branch.other) return;
        int merge = -1;
        const int thenMerge = mergeOf(branch.target);
        const int elseMerge = mergeOf(branch.other);
        if (thenMerge >= 0 && thenMerge == elseMerge) merge = thenMerge;
        else if (thenMerge == branch.other) merge = branch.other;
        else if (elseMerge == branch.target) merge = branch.target;
        if (merge < 0 || merge == at) return;
        if (!simpleSide(branch.target, merge, at) || !simpleSide(branch.other, merge, at)) return;
        for (const auto& inst : f_.blocks[static_cast<std::size_t>(merge)].insts)
            if (inst.op == Op::Phi) return;
        useKnownLowBits(head, branch);
        std::vector<Inst> moved;
        std::vector<std::pair<int, int>> thenFinal;
        std::vector<std::pair<int, int>> elseFinal;
        for (int side = 0; side < 2; ++side) {
            const int block = side == 0 ? branch.target : branch.other;
            if (block == merge) continue;
            auto& finals = side == 0 ? thenFinal : elseFinal;
            std::vector<std::pair<int, int>> renamed;
            const auto& insts = f_.blocks[static_cast<std::size_t>(block)].insts;
            for (std::size_t i = 0; i + 1 < insts.size(); ++i) {
                Inst inst = insts[i];
                forEachUse(inst, [&](Value& value) {
                    if (!value.isReg()) return;
                    for (const auto& [from, to] : renamed)
                        if (from == value.reg) value.reg = to;
                });
                const int original = inst.dst;
                const int fresh = f_.newReg(f_.regKinds[static_cast<std::size_t>(original)]);
                inst.dst = fresh;
                bool replaced = false;
                for (auto& entry : renamed)
                    if (entry.first == original) {
                        entry.second = fresh;
                        replaced = true;
                    }
                if (!replaced) renamed.emplace_back(original, fresh);
                moved.push_back(inst);
            }
            for (const auto& entry : renamed)
                if (usedElsewhere(entry.first, block)) finals.push_back(entry);
        }
        std::vector<int> variables;
        for (const auto& entry : thenFinal) variables.push_back(entry.first);
        for (const auto& entry : elseFinal)
            if (std::find(variables.begin(), variables.end(), entry.first) == variables.end())
                variables.push_back(entry.first);
        if (variables.size() > 3) return;
        for (const int variable : variables) {
            Inst select;
            select.op = Op::Select;
            select.kind = f_.regKinds[static_cast<std::size_t>(variable)];
            if (isFloat(select.kind)) return;
            select.dst = variable;
            select.a = branch.a;
            select.b = Value::ofReg(variable);
            select.c = Value::ofReg(variable);
            for (const auto& [from, to] : thenFinal)
                if (from == variable) select.b = Value::ofReg(to);
            for (const auto& [from, to] : elseFinal)
                if (from == variable) select.c = Value::ofReg(to);
            moved.push_back(select);
        }
        head.insts.pop_back();
        std::size_t insertAt = head.insts.size();
        if (!head.insts.empty() && head.insts.back().dst == branch.a.reg &&
            (head.insts.back().op == Op::ICmp || head.insts.back().op == Op::FCmp))
            insertAt = head.insts.size() - 1;
        if (insertAt > 0 && insertAt == head.insts.size() - 1 && head.insts[insertAt - 1].op == Op::And &&
            head.insts.back().a.isReg() && head.insts.back().a.reg == head.insts[insertAt - 1].dst)
            --insertAt;
        const std::size_t firstSelect = moved.size() - variables.size();
        std::vector<Inst> computed(moved.begin(), moved.begin() + static_cast<long>(firstSelect));
        std::vector<Inst> selects(moved.begin() + static_cast<long>(firstSelect), moved.end());
        head.insts.insert(head.insts.begin() + static_cast<long>(insertAt), computed.begin(), computed.end());
        for (auto& inst : selects) head.insts.push_back(inst);
        Inst jump;
        jump.op = Op::Jump;
        jump.target = merge;
        head.insts.push_back(jump);
        for (const int side : {branch.target, branch.other})
            if (side != merge) {
                f_.blocks[static_cast<std::size_t>(side)].insts.clear();
                predecessors_[static_cast<std::size_t>(side)] = 0;
            }
        findUses();
    }

    Function& f_;
    std::vector<int> predecessors_;
    std::vector<int> defs_;
    std::vector<int> useBlock_;
};
}

namespace {
class Accumulator {
public:
    Accumulator(Function& function, int self) : f_(function), self_(self) {}

    void run() {
        if (self_ < 0 || f_.result != Kind::I64 || f_.blocks.empty()) return;
        std::vector<int> tails;
        for (std::size_t b = 0; b < f_.blocks.size(); ++b) {
            const auto& insts = f_.blocks[b].insts;
            bool recursive = false;
            for (const auto& inst : insts)
                if (calls(inst)) recursive = true;
            if (!recursive) continue;
            if (!tailSum(insts)) return;
            tails.push_back(static_cast<int>(b));
        }
        if (tails.empty()) return;
        for (const auto& inst : f_.blocks.front().insts)
            if (inst.op == Op::Phi) return;
        transform(tails);
    }

private:
    bool calls(const Inst& inst) const {
        return inst.op == Op::Call && inst.callee.isSymbol() && inst.callee.symbol == self_;
    }

    bool tailSum(const std::vector<Inst>& insts) const {
        if (insts.size() < 3) return false;
        const Inst& ret = insts.back();
        const Inst& sum = insts[insts.size() - 2];
        const Inst& call = insts[insts.size() - 3];
        if (ret.op != Op::Ret || sum.op != Op::Add || sum.kind != Kind::I64 || !ret.a.isReg() ||
            ret.a.reg != sum.dst || !calls(call) || call.dst < 0 || call.args.size() != f_.params.size())
            return false;
        const bool left = sum.a.isReg() && sum.a.reg == call.dst;
        const bool right = sum.b.isReg() && sum.b.reg == call.dst;
        if (left == right) return false;
        int recursive = 0;
        for (const auto& inst : insts)
            if (calls(inst)) ++recursive;
        const Value other = left ? sum.b : sum.a;
        return recursive >= 1 && !(other.isReg() && other.reg == call.dst);
    }

    void transform(const std::vector<int>& tails) {
        const int loopStart = static_cast<int>(f_.blocks.size());
        f_.blocks.push_back(std::move(f_.blocks.front()));
        f_.blocks.front() = Block{};
        f_.blocks.front().name = "accumulate.start";
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts)
                for (auto& entry : inst.incoming)
                    if (entry.first == 0) entry.first = loopStart;
        const int accumulator = f_.newReg(Kind::I64);
        std::vector<int> variables;
        for (std::size_t i = 0; i < f_.params.size(); ++i) variables.push_back(f_.newReg(f_.paramKinds[i]));
        for (auto& block : f_.blocks)
            for (auto& inst : block.insts)
                forEachUse(inst, [&](Value& value) {
                    if (!value.isReg()) return;
                    for (std::size_t i = 0; i < f_.params.size(); ++i)
                        if (value.reg == f_.params[i]) value.reg = variables[i];
                });
        for (int tail : tails) {
            const int b = tail == 0 ? loopStart : tail;
            auto& insts = f_.blocks[static_cast<std::size_t>(b)].insts;
            const Inst call = insts[insts.size() - 3];
            const Inst sum = insts[insts.size() - 2];
            insts.resize(insts.size() - 3);
            insts.push_back(binary(Op::Add, accumulator, Value::ofReg(accumulator),
                                   (sum.a.isReg() && sum.a.reg == call.dst) ? sum.b : sum.a));
            std::vector<int> temps;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                temps.push_back(f_.newReg(f_.paramKinds[i]));
                insts.push_back(copy(temps.back(), call.args[i], f_.paramKinds[i]));
            }
            for (std::size_t i = 0; i < call.args.size(); ++i)
                insts.push_back(copy(variables[i], Value::ofReg(temps[i]), f_.paramKinds[i]));
            insts.push_back(jump(loopStart));
        }
        for (auto& block : f_.blocks) {
            if (block.insts.empty() || block.insts.back().op != Op::Ret) continue;
            const int total = f_.newReg(Kind::I64);
            const Value value = block.insts.back().a.isNone() ? Value::ofConst(0) : block.insts.back().a;
            block.insts.back().a = Value::ofReg(total);
            block.insts.insert(block.insts.end() - 1, binary(Op::Add, total, Value::ofReg(accumulator), value));
        }
        auto& start = f_.blocks.front().insts;
        start.push_back(copy(accumulator, Value::ofConst(0), Kind::I64));
        for (std::size_t i = 0; i < f_.params.size(); ++i)
            start.push_back(copy(variables[i], Value::ofReg(f_.params[i]), f_.paramKinds[i]));
        start.push_back(jump(loopStart));
    }

    static Inst binary(Op op, int dst, Value a, Value b) {
        Inst inst;
        inst.op = op;
        inst.dst = dst;
        inst.a = a;
        inst.b = b;
        return inst;
    }

    static Inst copy(int dst, Value value, Kind kind) {
        Inst inst;
        inst.op = Op::Copy;
        inst.kind = kind;
        inst.dst = dst;
        inst.a = value;
        return inst;
    }

    static Inst jump(int target) {
        Inst inst;
        inst.op = Op::Jump;
        inst.target = target;
        return inst;
    }

    Function& f_;
    int self_;
};
}

void cleanFunction(Function& function) {
    Cleaner(function).run();
}

void optimizeFunction(Function& function, int self) {
    Cleaner(function).run();
    Accumulator(function, self).run();
    Cleaner(function).run();
    BranchFlattener(function).run();
    Cleaner(function).run();
    promoteLoopMemory(function);
    Cleaner(function).run();
    hoistLoopInvariants(function);
    Cleaner(function).run();
    rotateLoops(function);
    Cleaner(function).run();
}
}
