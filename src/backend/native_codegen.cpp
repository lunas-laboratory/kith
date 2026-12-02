#include "native_codegen.hpp"
#include "native_passes.hpp"
#include <algorithm>
#include <bit>
#include <climits>
#include <cstring>
#include <limits>
#include <map>

namespace kith::native {
namespace {
struct Abi {
    bool windows = false;
    std::vector<int> intArgs;
    int floatArgs = 8;
    std::vector<int> callerSaved;
    std::vector<int> calleeSaved;
    std::vector<int> floatCallerSaved;
    std::vector<int> floatCalleeSaved;
    int floatScratch = 15;
    int floatScratch2 = 14;
    int shadow = 0;
};

Abi abiFor(Target target) {
    Abi abi;
    if (target == Target::Windows) {
        abi.windows = true;
        abi.intArgs = {RCX, RDX, R8, R9};
        abi.floatArgs = 4;
        abi.callerSaved = {R8, R9, R10};
        abi.calleeSaved = {RBX, RSI, RDI, R12, R13, R14, R15, RBP};
        abi.floatCallerSaved = {0, 1, 2, 3};
        abi.floatCalleeSaved = {6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        abi.floatScratch = 5;
        abi.floatScratch2 = 4;
        abi.shadow = 32;
        return abi;
    }
    abi.intArgs = {RDI, RSI, RDX, RCX, R8, R9};
    abi.callerSaved = {RSI, RDI, R8, R9, R10};
    abi.calleeSaved = {RBX, R12, R13, R14, R15, RBP};
    for (int x = 0; x < 14; ++x) abi.floatCallerSaved.push_back(x);
    return abi;
}

struct ArgumentPlace {
    int reg = -1;
    int stack = -1;
};

std::vector<ArgumentPlace> placeArguments(const Abi& abi, const std::vector<Kind>& kinds) {
    std::vector<ArgumentPlace> places(kinds.size());
    int ints = 0;
    int floats = 0;
    int stack = 0;
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const bool floating = isFloat(kinds[i]);
        if (abi.windows) {
            if (i < 4) places[i].reg = floating ? 16 + static_cast<int>(i) : abi.intArgs[i];
            else places[i].stack = stack++;
            continue;
        }
        if (floating && floats < abi.floatArgs) places[i].reg = 16 + floats++;
        else if (!floating && ints < static_cast<int>(abi.intArgs.size()))
            places[i].reg = abi.intArgs[static_cast<std::size_t>(ints++)];
        else places[i].stack = stack++;
    }
    return places;
}

struct Interval {
    int vreg = -1;
    int start = INT_MAX;
    int end = -1;
    bool floating = false;
    bool crossesCall = false;
    double weight = 0;
};

struct Location {
    int reg = -1;
    int slot = -1;
};

struct Source {
    enum class Kind { Phys, Memory, Value } kind = Kind::Value;
    int phys = -1;
    Mem memory;
    native::Value value;
};

struct Move {
    int dst = -1;
    Source src;
};

class PoolBuilder {
public:
    explicit PoolBuilder(std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    std::int32_t constant(std::uint64_t low, std::uint64_t high) {
        const auto key = std::make_pair(low, high);
        const auto found = known_.find(key);
        if (found != known_.end()) return found->second;
        while (bytes_.size() % 16 != 0) bytes_.push_back(0);
        const auto offset = static_cast<std::int32_t>(bytes_.size());
        for (int i = 0; i < 8; ++i) bytes_.push_back(static_cast<std::uint8_t>(low >> (8 * i)));
        for (int i = 0; i < 8; ++i) bytes_.push_back(static_cast<std::uint8_t>(high >> (8 * i)));
        known_.emplace(key, offset);
        return offset;
    }

private:
    std::vector<std::uint8_t>& bytes_;
    std::map<std::pair<std::uint64_t, std::uint64_t>, std::int32_t> known_;
};

Cc intCc(Cond cond) {
    switch (cond) {
        case Cond::Eq: return Cc::E;
        case Cond::Ne: return Cc::NE;
        case Cond::SLt: return Cc::L;
        case Cond::SLe: return Cc::LE;
        case Cond::SGt: return Cc::G;
        case Cond::SGe: return Cc::GE;
        case Cond::ULt: return Cc::B;
        case Cond::ULe: return Cc::BE;
        case Cond::UGt: return Cc::A;
        default: return Cc::AE;
    }
}

Cond swapped(Cond cond) {
    switch (cond) {
        case Cond::SLt: return Cond::SGt;
        case Cond::SLe: return Cond::SGe;
        case Cond::SGt: return Cond::SLt;
        case Cond::SGe: return Cond::SLe;
        case Cond::ULt: return Cond::UGt;
        case Cond::ULe: return Cond::UGe;
        case Cond::UGt: return Cond::ULt;
        case Cond::UGe: return Cond::ULe;
        default: return cond;
    }
}

int compareSize(Kind kind) {
    switch (kind) {
        case Kind::I1:
        case Kind::I8: return 1;
        case Kind::I16: return 2;
        case Kind::I32: return 4;
        default: return 8;
    }
}

int arithmeticSize(Kind kind) {
    return kind == Kind::I64 ? 8 : 4;
}

bool fitsImm(std::int64_t value) {
    return value >= INT32_MIN && value <= INT32_MAX;
}

int powerOfTwo(std::int64_t value) {
    if (value <= 1 || (value & (value - 1)) != 0) return -1;
    int shift = 0;
    while ((std::int64_t{1} << shift) != value) ++shift;
    return shift;
}

class FunctionCompiler {
public:
    FunctionCompiler(Module& module, Function& function, CodeOutput& output, PoolBuilder& pool,
                     const Abi& abi)
        : module_(module), f_(function), out_(output), as_(output.assembler), pool_(pool), abi_(abi) {}

    bool run(std::string& error) {
        eliminatePhis();
        layoutBlocks();
        countUses();
        markFusion();
        computeLiveness();
        buildIntervals();
        allocate();
        emit();
        if (!error_.empty()) error = error_;
        return error_.empty();
    }

private:
    bool floating(int vreg) const { return isFloat(f_.regKinds[static_cast<std::size_t>(vreg)]); }

    void eliminatePhis() {
        const std::size_t original = f_.blocks.size();
        std::vector<std::vector<int>> preds(original);
        for (std::size_t b = 0; b < original; ++b)
            for (const int next : successors(f_.blocks[b])) preds[static_cast<std::size_t>(next)].push_back(static_cast<int>(b));
        for (std::size_t b = 0; b < original; ++b) {
            std::vector<Inst> phis;
            std::vector<Inst> rest;
            for (auto& inst : f_.blocks[b].insts)
                (inst.op == Op::Phi ? phis : rest).push_back(std::move(inst));
            f_.blocks[b].insts = std::move(rest);
            if (phis.empty()) continue;
            std::vector<int> sources;
            for (const auto& phi : phis)
                for (const auto& entry : phi.incoming)
                    if (std::find(sources.begin(), sources.end(), entry.first) == sources.end())
                        sources.push_back(entry.first);
            for (const int pred : sources) {
                int edge = pred;
                if (successors(f_.blocks[static_cast<std::size_t>(pred)]).size() > 1) {
                    Block split;
                    split.name = f_.blocks[b].name + ".edge";
                    Inst jump;
                    jump.op = Op::Jump;
                    jump.target = static_cast<int>(b);
                    split.insts.push_back(jump);
                    f_.blocks.push_back(std::move(split));
                    edge = static_cast<int>(f_.blocks.size()) - 1;
                    Inst& last = f_.blocks[static_cast<std::size_t>(pred)].insts.back();
                    if (last.target == static_cast<int>(b)) last.target = edge;
                    if (last.other == static_cast<int>(b)) last.other = edge;
                }
                std::vector<Inst> copies;
                std::vector<int> temps;
                for (const auto& phi : phis) {
                    native::Value value = native::Value::ofConst(0);
                    for (const auto& entry : phi.incoming)
                        if (entry.first == pred) value = entry.second;
                    Inst copy;
                    copy.op = Op::Copy;
                    copy.kind = phi.kind;
                    copy.dst = f_.newReg(phi.kind);
                    copy.a = value;
                    temps.push_back(copy.dst);
                    copies.push_back(copy);
                }
                for (std::size_t i = 0; i < phis.size(); ++i) {
                    Inst copy;
                    copy.op = Op::Copy;
                    copy.kind = phis[i].kind;
                    copy.dst = phis[i].dst;
                    copy.a = native::Value::ofReg(temps[i]);
                    copies.push_back(copy);
                }
                auto& insts = f_.blocks[static_cast<std::size_t>(edge)].insts;
                insts.insert(insts.end() - 1, copies.begin(), copies.end());
            }
        }
    }

    static bool coldBlock(const Block& block) {
        return !block.insts.empty() && block.insts.back().op == Op::Unreachable;
    }

    void layoutBlocks() {
        const std::vector<int> order = reversePostorder(f_);
        std::vector<int> hot;
        std::vector<int> cold;
        for (const int b : order)
            (coldBlock(f_.blocks[static_cast<std::size_t>(b)]) && b != 0 ? cold : hot).push_back(b);
        layout_ = hot;
        layout_.insert(layout_.end(), cold.begin(), cold.end());
        position_.assign(f_.blocks.size(), -1);
        for (std::size_t i = 0; i < layout_.size(); ++i)
            position_[static_cast<std::size_t>(layout_[i])] = static_cast<int>(i);
        depth_.assign(f_.blocks.size(), 0);
        const std::vector<int> idom = dominators(f_, order);
        std::vector<std::vector<int>> preds(f_.blocks.size());
        for (const int b : order)
            for (const int next : successors(f_.blocks[static_cast<std::size_t>(b)]))
                preds[static_cast<std::size_t>(next)].push_back(b);
        for (const int b : order)
            for (const int header : successors(f_.blocks[static_cast<std::size_t>(b)])) {
                int walk = b;
                bool back = false;
                for (int guard = 0; guard < 100000; ++guard) {
                    if (walk == header) {
                        back = true;
                        break;
                    }
                    const int up = idom[static_cast<std::size_t>(walk)];
                    if (up < 0 || up == walk) break;
                    walk = up;
                }
                if (!back) continue;
                std::vector<bool> seen(f_.blocks.size(), false);
                std::vector<int> work = {b};
                seen[static_cast<std::size_t>(header)] = true;
                ++depth_[static_cast<std::size_t>(header)];
                while (!work.empty()) {
                    const int at = work.back();
                    work.pop_back();
                    if (seen[static_cast<std::size_t>(at)]) continue;
                    seen[static_cast<std::size_t>(at)] = true;
                    ++depth_[static_cast<std::size_t>(at)];
                    for (const int pred : preds[static_cast<std::size_t>(at)]) work.push_back(pred);
                }
            }
    }

    void countUses() {
        uses_.assign(f_.regKinds.size(), 0);
        for (const int b : layout_)
            for (const auto& inst : f_.blocks[static_cast<std::size_t>(b)].insts)
                forEachUse(inst, [&](const native::Value& value) {
                    if (value.isReg()) ++uses_[static_cast<std::size_t>(value.reg)];
                });
    }

    void markFusion() {
        for (const int b : layout_) {
            auto& insts = f_.blocks[static_cast<std::size_t>(b)].insts;
            for (std::size_t i = 0; i + 1 < insts.size(); ++i) {
                Inst& compare = insts[i];
                Inst& next = insts[i + 1];
                if ((compare.op != Op::ICmp && compare.op != Op::FCmp) || compare.dst < 0 ||
                    uses_[static_cast<std::size_t>(compare.dst)] != 1)
                    continue;
                const bool branch = next.op == Op::Branch && next.a.isReg() &&
                    next.a.reg == compare.dst;
                const bool select = next.op == Op::Select && next.a.isReg() &&
                    next.a.reg == compare.dst && compare.op == Op::ICmp && !isFloat(next.kind) &&
                    !(next.b.isReg() && next.b.reg == compare.dst) &&
                    !(next.c.isReg() && next.c.reg == compare.dst);
                if (!branch && !select) continue;
                compare.fused = true;
                if (i == 0 || compare.op != Op::ICmp || !compare.b.isConst() || compare.b.number != 0 ||
                    (compare.cond != Cond::Eq && compare.cond != Cond::Ne) || !compare.a.isReg())
                    continue;
                Inst& mask = insts[i - 1];
                if (mask.op == Op::And && mask.dst == compare.a.reg && mask.b.isConst() &&
                    fitsImm(mask.b.number) && mask.a.isReg() && uses_[static_cast<std::size_t>(mask.dst)] == 1 &&
                    mask.a.reg != mask.dst)
                    mask.folded = true;
            }
        }
    }

    void computeLiveness() {
        const std::size_t regs = f_.regKinds.size();
        const std::size_t words = (regs + 63) / 64;
        liveIn_.assign(f_.blocks.size(), std::vector<std::uint64_t>(words, 0));
        liveOut_.assign(f_.blocks.size(), std::vector<std::uint64_t>(words, 0));
        std::vector<std::vector<std::uint64_t>> used(f_.blocks.size(), std::vector<std::uint64_t>(words, 0));
        std::vector<std::vector<std::uint64_t>> defined(f_.blocks.size(), std::vector<std::uint64_t>(words, 0));
        const auto set = [](std::vector<std::uint64_t>& bits, int reg) {
            bits[static_cast<std::size_t>(reg) / 64] |= std::uint64_t{1} << (reg % 64);
        };
        const auto test = [](const std::vector<std::uint64_t>& bits, int reg) {
            return (bits[static_cast<std::size_t>(reg) / 64] >> (reg % 64)) & 1;
        };
        for (const int b : layout_) {
            auto& use = used[static_cast<std::size_t>(b)];
            auto& def = defined[static_cast<std::size_t>(b)];
            for (const auto& inst : f_.blocks[static_cast<std::size_t>(b)].insts) {
                forEachUse(inst, [&](const native::Value& value) {
                    if (value.isReg() && !test(def, value.reg)) set(use, value.reg);
                });
                if (inst.dst >= 0) set(def, inst.dst);
            }
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto it = layout_.rbegin(); it != layout_.rend(); ++it) {
                const auto b = static_cast<std::size_t>(*it);
                std::vector<std::uint64_t> out(words, 0);
                for (const int next : successors(f_.blocks[b]))
                    for (std::size_t w = 0; w < words; ++w) out[w] |= liveIn_[static_cast<std::size_t>(next)][w];
                std::vector<std::uint64_t> in(words, 0);
                for (std::size_t w = 0; w < words; ++w) in[w] = used[b][w] | (out[w] & ~defined[b][w]);
                if (in != liveIn_[b] || out != liveOut_[b]) {
                    liveIn_[b] = std::move(in);
                    liveOut_[b] = std::move(out);
                    changed = true;
                }
            }
        }
    }

    void buildIntervals() {
        const std::size_t regs = f_.regKinds.size();
        intervals_.assign(regs, {});
        for (std::size_t r = 0; r < regs; ++r) {
            intervals_[r].vreg = static_cast<int>(r);
            intervals_[r].floating = isFloat(f_.regKinds[r]);
        }
        const auto extend = [&](int reg, int at, double weight) {
            Interval& interval = intervals_[static_cast<std::size_t>(reg)];
            interval.start = std::min(interval.start, at);
            interval.end = std::max(interval.end, at);
            interval.weight += weight;
        };
        int index = 0;
        blockStart_.assign(f_.blocks.size(), 0);
        blockEnd_.assign(f_.blocks.size(), 0);
        for (const int b : layout_) {
            const auto& insts = f_.blocks[static_cast<std::size_t>(b)].insts;
            blockStart_[static_cast<std::size_t>(b)] = 2 * index;
            blockEnd_[static_cast<std::size_t>(b)] = 2 * (index + static_cast<int>(insts.size())) - 1;
            double weight = 1;
            for (int d = 0; d < std::min(depth_[static_cast<std::size_t>(b)], 6); ++d) weight *= 10;
            if (f_.blocks[static_cast<std::size_t>(b)].insts.empty() ||
                coldBlock(f_.blocks[static_cast<std::size_t>(b)]))
                weight = 0.1;
            for (const auto& inst : insts) {
                forEachUse(inst, [&](const native::Value& value) {
                    if (value.isReg()) extend(value.reg, 2 * index, weight);
                });
                if (inst.dst >= 0) extend(inst.dst, 2 * index + 1, weight);
                if (inst.op == Op::Call) calls_.push_back(2 * index);
                ++index;
            }
        }
        const auto each = [&](const std::vector<std::uint64_t>& bits, int at) {
            for (std::size_t w = 0; w < bits.size(); ++w) {
                std::uint64_t word = bits[w];
                while (word) {
                    const int bit = std::countr_zero(word);
                    word &= word - 1;
                    extend(static_cast<int>(w * 64 + static_cast<std::size_t>(bit)), at, 0);
                }
            }
        };
        for (const int b : layout_) {
            each(liveIn_[static_cast<std::size_t>(b)], blockStart_[static_cast<std::size_t>(b)]);
            each(liveOut_[static_cast<std::size_t>(b)], blockEnd_[static_cast<std::size_t>(b)]);
        }
        for (const int param : f_.params) extend(param, -1, 1);
        for (auto& interval : intervals_) {
            if (interval.end < 0) continue;
            const auto first = std::upper_bound(calls_.begin(), calls_.end(), interval.start);
            if (first != calls_.end() && *first + 1 < interval.end) interval.crossesCall = true;
        }
    }

    void collectHints() {
        hints_.assign(f_.regKinds.size(), -1);
        copyHints_.assign(f_.regKinds.size(), -1);
        int position = 0;
        for (const int b : layout_) {
            for (const auto& inst : f_.blocks[static_cast<std::size_t>(b)].insts) {
                const int at = 2 * position++;
                if (inst.op == Op::Call) {
                    const std::vector<ArgumentPlace> places = placeArguments(abi_, argumentKinds(inst));
                    for (std::size_t i = 0; i < inst.args.size(); ++i) {
                        const native::Value& arg = inst.args[i];
                        if (!arg.isReg() || intervals_[static_cast<std::size_t>(arg.reg)].end != at) continue;
                        if (places[i].reg >= 0) hints_[static_cast<std::size_t>(arg.reg)] = places[i].reg;
                    }
                }
                if (inst.op == Op::Copy && inst.a.isReg() && inst.dst >= 0)
                    copyHints_[static_cast<std::size_t>(inst.dst)] = inst.a.reg;
            }
        }
        const std::vector<ArgumentPlace> incoming = placeArguments(abi_, f_.paramKinds);
        for (std::size_t i = 0; i < f_.params.size(); ++i) {
            const int vreg = f_.params[i];
            if (hints_[static_cast<std::size_t>(vreg)] < 0 && incoming[i].reg >= 0)
                hints_[static_cast<std::size_t>(vreg)] = incoming[i].reg;
        }
    }

    void allocate() {
        collectHints();
        locations_.assign(f_.regKinds.size(), {});
        std::vector<int> order;
        for (const auto& interval : intervals_)
            if (interval.end >= 0) order.push_back(interval.vreg);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            const auto& x = intervals_[static_cast<std::size_t>(a)];
            const auto& y = intervals_[static_cast<std::size_t>(b)];
            return x.start != y.start ? x.start < y.start : a < b;
        });
        struct Active {
            int end;
            int vreg;
            int phys;
        };
        std::vector<Active> active;
        std::vector<int> owner(32, -1);
        const auto free = [&](int phys) { return owner[static_cast<std::size_t>(phys)] < 0; };
        for (const int vreg : order) {
            const Interval& current = intervals_[static_cast<std::size_t>(vreg)];
            std::vector<Active> kept;
            for (const auto& entry : active) {
                if (entry.end < current.start) owner[static_cast<std::size_t>(entry.phys)] = -1;
                else kept.push_back(entry);
            }
            active = std::move(kept);
            std::vector<int> choices;
            if (current.floating) {
                if (!current.crossesCall)
                    for (const int x : abi_.floatCallerSaved) choices.push_back(16 + x);
                for (const int x : abi_.floatCalleeSaved) choices.push_back(16 + x);
            } else {
                if (!current.crossesCall)
                    for (const int reg : abi_.callerSaved) choices.push_back(reg);
                for (const int reg : abi_.calleeSaved) choices.push_back(reg);
            }
            int chosen = -1;
            const auto usable = [&](int phys) {
                return phys >= 0 && free(phys) && std::find(choices.begin(), choices.end(), phys) != choices.end();
            };
            const int source = copyHints_[static_cast<std::size_t>(vreg)];
            if (source >= 0 && locations_[static_cast<std::size_t>(source)].reg >= 0) {
                const int phys = locations_[static_cast<std::size_t>(source)].reg + (current.floating ? 16 : 0);
                if (usable(phys)) chosen = phys;
            }
            if (chosen < 0 && usable(hints_[static_cast<std::size_t>(vreg)])) chosen = hints_[static_cast<std::size_t>(vreg)];
            for (const int phys : choices)
                if (chosen < 0 && free(phys)) chosen = phys;
            if (chosen < 0 && !choices.empty()) {
                int victim = -1;
                double victimCost = 0;
                for (std::size_t i = 0; i < active.size(); ++i) {
                    if (std::find(choices.begin(), choices.end(), active[i].phys) == choices.end()) continue;
                    const Interval& other = intervals_[static_cast<std::size_t>(active[i].vreg)];
                    const double cost = other.weight / static_cast<double>(other.end - other.start + 2);
                    if (victim < 0 || cost < victimCost) {
                        victim = static_cast<int>(i);
                        victimCost = cost;
                    }
                }
                const double ownCost = current.weight / static_cast<double>(current.end - current.start + 2);
                if (victim >= 0 && victimCost < ownCost) {
                    chosen = active[static_cast<std::size_t>(victim)].phys;
                    spill(active[static_cast<std::size_t>(victim)].vreg);
                    active.erase(active.begin() + victim);
                }
            }
            if (chosen < 0) {
                spill(vreg);
                continue;
            }
            owner[static_cast<std::size_t>(chosen)] = vreg;
            locations_[static_cast<std::size_t>(vreg)].reg = chosen < 16 ? chosen : chosen - 16;
            active.push_back({current.end, vreg, chosen});
            if (chosen < 16 && std::find(abi_.calleeSaved.begin(), abi_.calleeSaved.end(), chosen) !=
                                   abi_.calleeSaved.end() &&
                std::find(saved_.begin(), saved_.end(), chosen) == saved_.end())
                saved_.push_back(chosen);
            if (chosen >= 16 &&
                std::find(abi_.floatCalleeSaved.begin(), abi_.floatCalleeSaved.end(), chosen - 16) !=
                    abi_.floatCalleeSaved.end() &&
                std::find(savedFloat_.begin(), savedFloat_.end(), chosen - 16) == savedFloat_.end())
                savedFloat_.push_back(chosen - 16);
        }
    }

    void spill(int vreg) {
        locations_[static_cast<std::size_t>(vreg)].reg = -1;
        locations_[static_cast<std::size_t>(vreg)].slot = spills_++;
    }

    const Location& location(int vreg) const { return locations_[static_cast<std::size_t>(vreg)]; }

    int physical(const native::Value& value) const {
        return value.isReg() ? location(value.reg).reg : -1;
    }

    Mem slotMem(int slot) const { return Mem::at(RSP, spillBase_ + 8 * slot); }

    void loadIntInto(int dst, const native::Value& value, bool keepFlags = false) {
        switch (value.tag) {
            case native::Value::Tag::Reg: {
                const Location& where = location(value.reg);
                if (where.reg >= 0) {
                    if (where.reg != dst) as_.movRR(8, dst, where.reg);
                } else if (where.slot >= 0) {
                    as_.movRM(8, dst, slotMem(where.slot));
                } else {
                    as_.movRIKeep(dst, 0);
                }
                return;
            }
            case native::Value::Tag::Const:
                if (keepFlags) as_.movRIKeep(dst, value.number);
                else as_.movRI(dst, value.number);
                return;
            case native::Value::Tag::Symbol:
                as_.lea(dst, Mem::rip(value.symbol, static_cast<std::int32_t>(value.number)));
                return;
            default: as_.movRIKeep(dst, 0); return;
        }
    }

    int intReg(const native::Value& value, int scratch, bool keepFlags = false) {
        const int phys = physical(value);
        if (phys >= 0) return phys;
        loadIntInto(scratch, value, keepFlags);
        return scratch;
    }

    std::int32_t floatConstant(std::int64_t bits, Kind kind) {
        if (kind == Kind::F32) bits &= 0xFFFFFFFFLL;
        return pool_.constant(static_cast<std::uint64_t>(bits), 0);
    }

    void loadFloatInto(int dst, const native::Value& value, Kind kind) {
        const bool single = kind == Kind::F32;
        switch (value.tag) {
            case native::Value::Tag::Reg: {
                const Location& where = location(value.reg);
                if (where.reg >= 0) {
                    if (where.reg != dst) as_.movsdXX(dst, where.reg);
                } else if (where.slot >= 0) {
                    as_.movsdXM(single, dst, slotMem(where.slot));
                } else {
                    as_.xorpd(dst, dst);
                }
                return;
            }
            case native::Value::Tag::Const:
                if (value.number == 0) {
                    as_.xorpd(dst, dst);
                    return;
                }
                as_.movsdXM(single, dst, Mem::rip(out_.poolSymbol, floatConstant(value.number, kind)));
                return;
            default:
                as_.xorpd(dst, dst);
                return;
        }
    }

    int floatReg(const native::Value& value, Kind kind, int scratch) {
        const int phys = physical(value);
        if (phys >= 0) return phys;
        loadFloatInto(scratch, value, kind);
        return scratch;
    }

    int intDef(int vreg, int scratch) {
        const int phys = location(vreg).reg;
        return phys >= 0 ? phys : scratch;
    }

    void commitInt(int vreg, int reg) {
        const Location& where = location(vreg);
        if (where.reg < 0 && where.slot >= 0) as_.movMR(8, slotMem(where.slot), reg);
    }

    void commitFloat(int vreg, int reg) {
        const Location& where = location(vreg);
        if (where.reg < 0 && where.slot >= 0)
            as_.movsdMX(f_.regKinds[static_cast<std::size_t>(vreg)] == Kind::F32, slotMem(where.slot), reg);
    }

    Mem memoryOf(const Memory& memory, int baseScratch, int indexScratch) {
        Mem mem;
        std::int64_t disp = memory.disp;
        if (memory.index.isConst()) disp += memory.index.number * memory.scale;
        const bool indexed = memory.index.isReg();
        if (memory.base.isSymbol() && !indexed && fitsImm(disp + memory.base.number)) {
            return Mem::rip(memory.base.symbol, static_cast<std::int32_t>(disp + memory.base.number));
        }
        if (memory.base.isReg()) {
            mem.base = intReg(memory.base, baseScratch);
        } else {
            loadIntInto(baseScratch, memory.base);
            mem.base = baseScratch;
        }
        if (indexed) {
            mem.index = intReg(memory.index, indexScratch);
            mem.scale = memory.scale;
        }
        if (!fitsImm(disp)) {
            error_ = "native backend: address offset too large in " + f_.name;
            disp = 0;
        }
        mem.disp = static_cast<std::int32_t>(disp);
        return mem;
    }

    struct RightOperand {
        enum class Kind { Reg, Imm, Memory } kind = Kind::Reg;
        int reg = -1;
        std::int32_t imm = 0;
        Mem memory;
    };

    RightOperand rightOperand(const native::Value& value, int scratch) {
        RightOperand result;
        if (value.isConst() && fitsImm(value.number)) {
            result.kind = RightOperand::Kind::Imm;
            result.imm = static_cast<std::int32_t>(value.number);
            return result;
        }
        if (value.isReg() && location(value.reg).reg < 0 && location(value.reg).slot >= 0) {
            result.kind = RightOperand::Kind::Memory;
            result.memory = slotMem(location(value.reg).slot);
            return result;
        }
        result.reg = intReg(value, scratch);
        return result;
    }

    void aluWith(Alu op, int size, int dst, const RightOperand& right) {
        switch (right.kind) {
            case RightOperand::Kind::Imm: as_.aluRI(op, size, dst, right.imm); return;
            case RightOperand::Kind::Memory: as_.aluRM(op, size, dst, right.memory); return;
            default: as_.aluRR(op, size, dst, right.reg); return;
        }
    }

    void emitAlu(const Inst& inst, Alu op, bool commutes) {
        const int size = arithmeticSize(inst.kind);
        const int dst = intDef(inst.dst, RAX);
        native::Value a = inst.a;
        native::Value b = inst.b;
        if (commutes && physical(b) == dst && physical(a) != dst) std::swap(a, b);
        if (op == Alu::Add && b.isConst() && fitsImm(b.number) && physical(a) >= 0 &&
            physical(a) != dst) {
            as_.lea(dst, Mem::at(physical(a), static_cast<std::int32_t>(b.number)));
            commitInt(inst.dst, dst);
            return;
        }
        if (physical(b) == dst && physical(a) != dst) {
            as_.movRR(8, R11, dst);
            loadIntInto(dst, a);
            as_.aluRR(op, size, dst, R11);
            commitInt(inst.dst, dst);
            return;
        }
        loadIntInto(dst, a);
        aluWith(op, size, dst, rightOperand(b, R11));
        commitInt(inst.dst, dst);
    }

    void emitMul(const Inst& inst) {
        const int size = arithmeticSize(inst.kind);
        const int dst = intDef(inst.dst, RAX);
        native::Value a = inst.a;
        native::Value b = inst.b;
        if (a.isConst()) std::swap(a, b);
        if (b.isConst() && fitsImm(b.number)) {
            const int shift = powerOfTwo(b.number);
            const int source = intReg(a, RAX);
            if (shift > 0) {
                if (source != dst) as_.movRR(8, dst, source);
                as_.shiftI(Shift::Shl, 8, dst, static_cast<std::uint8_t>(shift));
            } else if ((b.number == 3 || b.number == 5 || b.number == 9) && size == 8) {
                Mem mem = Mem::at(source, 0);
                mem.index = source;
                mem.scale = static_cast<int>(b.number - 1);
                as_.lea(dst, mem);
            } else {
                as_.imulRRI(size, dst, source, static_cast<std::int32_t>(b.number));
            }
            commitInt(inst.dst, dst);
            return;
        }
        if (physical(b) == dst && physical(a) != dst) std::swap(a, b);
        loadIntInto(dst, a);
        const RightOperand right = rightOperand(b, R11);
        if (right.kind == RightOperand::Kind::Memory) as_.imulRM(size, dst, right.memory);
        else if (right.kind == RightOperand::Kind::Imm) {
            as_.movRI(R11, right.imm);
            as_.imulRR(size, dst, R11);
        } else as_.imulRR(size, dst, right.reg);
        commitInt(inst.dst, dst);
    }

    void extendForDivision(Kind kind, int reg, bool sign) {
        if (kind == Kind::I8 || kind == Kind::I16 || kind == Kind::I1) {
            if (sign) as_.movsx(kind == Kind::I16 ? 2 : 1, reg, reg);
            else as_.movzx(kind == Kind::I16 ? 2 : 1, reg, reg);
        }
    }

    struct Magic {
        std::int64_t multiplier = 0;
        int shift = 0;
    };

    static Magic signedMagic(std::uint64_t divisor) {
        const std::uint64_t top = std::uint64_t{1} << 63;
        const std::uint64_t limit = top - 1 - top % divisor;
        int power = 63;
        std::uint64_t q1 = top / limit;
        std::uint64_t r1 = top - q1 * limit;
        std::uint64_t q2 = top / divisor;
        std::uint64_t r2 = top - q2 * divisor;
        std::uint64_t delta = 0;
        do {
            ++power;
            q1 *= 2;
            r1 *= 2;
            if (r1 >= limit) {
                ++q1;
                r1 -= limit;
            }
            q2 *= 2;
            r2 *= 2;
            if (r2 >= divisor) {
                ++q2;
                r2 -= divisor;
            }
            delta = divisor - r2;
        } while (q1 < delta || (q1 == delta && r1 == 0));
        return {static_cast<std::int64_t>(q2 + 1), power - 64};
    }

    static bool multipliesInstead(const Inst& inst) {
        if (inst.kind != Kind::I64 || !inst.b.isConst() ||
            (inst.op != Op::SDiv && inst.op != Op::SRem))
            return false;
        const std::int64_t divisor = inst.b.number;
        if (divisor == std::numeric_limits<std::int64_t>::min()) return false;
        const std::uint64_t size = static_cast<std::uint64_t>(divisor < 0 ? -divisor : divisor);
        return size >= 3 && (size & (size - 1)) != 0;
    }

    void emitMagicDivision(const Inst& inst, int dst, bool remainder) {
        const std::int64_t divisor = inst.b.number;
        const std::int64_t size = divisor < 0 ? -divisor : divisor;
        const Magic magic = signedMagic(static_cast<std::uint64_t>(size));
        const int number = intReg(inst.a, R11);
        as_.movRI(RAX, magic.multiplier);
        as_.imulWide(8, number);
        if (magic.multiplier < 0) as_.aluRR(Alu::Add, 8, RDX, number);
        if (magic.shift > 0) as_.shiftI(Shift::Sar, 8, RDX, static_cast<std::uint8_t>(magic.shift));
        as_.movRR(8, RAX, RDX);
        as_.shiftI(Shift::Shr, 8, RAX, 63);
        as_.aluRR(Alu::Add, 8, RDX, RAX);
        if (!remainder) {
            if (divisor < 0) as_.neg(8, RDX);
            if (dst != RDX) as_.movRR(8, dst, RDX);
            commitInt(inst.dst, dst);
            return;
        }
        if (fitsImm(size)) {
            as_.imulRRI(8, RDX, RDX, static_cast<std::int32_t>(size));
        } else {
            as_.movRI(RAX, size);
            as_.imulRR(8, RDX, RAX);
        }
        as_.movRR(8, RAX, number);
        as_.aluRR(Alu::Sub, 8, RAX, RDX);
        if (dst != RAX) as_.movRR(8, dst, RAX);
        commitInt(inst.dst, dst);
    }

    void emitDivision(const Inst& inst) {
        const bool sign = inst.op == Op::SDiv || inst.op == Op::SRem;
        const bool remainder = inst.op == Op::SRem || inst.op == Op::URem;
        const int size = inst.kind == Kind::I64 ? 8 : 4;
        const int dst = intDef(inst.dst, RAX);
        if (inst.b.isConst()) {
            const int shift = powerOfTwo(inst.b.number);
            if (shift > 0 && shift < (size * 8 - 1) && inst.kind != Kind::I8 &&
                inst.kind != Kind::I16 && inst.kind != Kind::I1) {
                emitPowerDivision(inst, dst, shift, size, sign, remainder);
                return;
            }
            if (multipliesInstead(inst)) {
                emitMagicDivision(inst, dst, remainder);
                return;
            }
        }
        loadIntInto(RAX, inst.a);
        extendForDivision(inst.kind, RAX, sign);
        const int divisor = intReg(inst.b, R11);
        if (divisor != R11 && (inst.kind == Kind::I8 || inst.kind == Kind::I16)) as_.movRR(8, R11, divisor);
        const int by = (inst.kind == Kind::I8 || inst.kind == Kind::I16) ? R11 : divisor;
        extendForDivision(inst.kind, by, sign);
        if (size == 8) {
            const int slow = as_.newLabel();
            const int done = as_.newLabel();
            as_.movRR(8, RDX, RAX);
            as_.aluRR(Alu::Or, 8, RDX, by);
            as_.shiftI(Shift::Shr, 8, RDX, 32);
            as_.jcc(Cc::NE, slow);
            as_.aluRR(Alu::Xor, 4, RDX, RDX);
            as_.div(4, by);
            as_.jmp(done);
            as_.bind(slow);
            if (sign) {
                as_.cqo();
                as_.idiv(8, by);
            } else {
                as_.aluRR(Alu::Xor, 4, RDX, RDX);
                as_.div(8, by);
            }
            as_.bind(done);
        } else if (sign) {
            if (size == 8) as_.cqo();
            else as_.cdq();
            as_.idiv(size, by);
        } else {
            as_.aluRR(Alu::Xor, 4, RDX, RDX);
            as_.div(size, by);
        }
        const int result = remainder ? RDX : RAX;
        if (dst != result) as_.movRR(8, dst, result);
        commitInt(inst.dst, dst);
    }

    void emitPowerDivision(const Inst& inst, int dst, int shift, int size, bool sign, bool remainder) {
        const int source = intReg(inst.a, RAX);
        const int bits = size * 8;
        if (!sign) {
            if (source != dst) as_.movRR(8, dst, source);
            if (remainder) {
                if (shift >= 31) {
                    as_.movRI(R11, (std::int64_t{1} << shift) - 1);
                    as_.aluRR(Alu::And, size, dst, R11);
                } else as_.aluRI(Alu::And, size, dst, (1 << shift) - 1);
            } else as_.shiftI(Shift::Shr, size, dst, static_cast<std::uint8_t>(shift));
            commitInt(inst.dst, dst);
            return;
        }
        as_.movRR(8, R11, source);
        as_.shiftI(Shift::Sar, size, R11, static_cast<std::uint8_t>(bits - 1));
        as_.shiftI(Shift::Shr, size, R11, static_cast<std::uint8_t>(bits - shift));
        if (!remainder) {
            if (source != dst) as_.movRR(8, dst, source);
            as_.aluRR(Alu::Add, size, dst, R11);
            as_.shiftI(Shift::Sar, size, dst, static_cast<std::uint8_t>(shift));
        } else {
            as_.movRR(8, RCX, source);
            as_.aluRR(Alu::Add, size, RCX, R11);
            if (shift >= 31) {
                as_.movRI(RDX, (std::int64_t{1} << shift) - 1);
                as_.aluRR(Alu::And, size, RCX, RDX);
            } else as_.aluRI(Alu::And, size, RCX, (1 << shift) - 1);
            as_.aluRR(Alu::Sub, size, RCX, R11);
            if (dst != RCX) as_.movRR(8, dst, RCX);
        }
        commitInt(inst.dst, dst);
    }

    void emitShift(const Inst& inst) {
        const Shift op = inst.op == Op::Shl ? Shift::Shl : inst.op == Op::LShr ? Shift::Shr : Shift::Sar;
        int size = inst.kind == Kind::I64 ? 8 : 4;
        const int dst = intDef(inst.dst, RAX);
        if (inst.b.isConst()) {
            loadIntInto(dst, inst.a);
            if (inst.op != Op::Shl && (inst.kind == Kind::I8 || inst.kind == Kind::I16 || inst.kind == Kind::I1))
                extendForDivision(inst.kind, dst, inst.op == Op::AShr);
            as_.shiftI(op, size, dst, static_cast<std::uint8_t>(inst.b.number & (size * 8 - 1)));
            commitInt(inst.dst, dst);
            return;
        }
        loadIntInto(RCX, inst.b);
        loadIntInto(dst, inst.a);
        if (inst.op != Op::Shl && (inst.kind == Kind::I8 || inst.kind == Kind::I16 || inst.kind == Kind::I1))
            extendForDivision(inst.kind, dst, inst.op == Op::AShr);
        as_.shiftCl(op, size, dst);
        commitInt(inst.dst, dst);
    }

    Cc emitIntCompare(const Inst& inst) {
        native::Value a = inst.a;
        native::Value b = inst.b;
        Cond cond = inst.cond;
        if (!a.isReg() && b.isReg()) {
            std::swap(a, b);
            cond = swapped(cond);
        }
        const int size = compareSize(inst.from);
        if (testMask_ && b.isConst() && b.number == 0) {
            const Inst& mask = *testMask_;
            testMask_ = nullptr;
            const int source = intReg(mask.a, RAX);
            const auto bits = static_cast<std::int32_t>(mask.b.number);
            if (bits >= 0 && bits <= 255 && source < 16) as_.testRI(1, source, bits);
            else as_.testRI(arithmeticSize(mask.kind), source, bits);
            return intCc(cond);
        }
        const int left = intReg(a, RAX);
        if (b.isConst() && b.number == 0 && (cond == Cond::Eq || cond == Cond::Ne)) {
            as_.testRR(size, left, left);
        } else {
            RightOperand right = rightOperand(b, R11);
            if (size < 4 && right.kind == RightOperand::Kind::Memory) {
                right.kind = RightOperand::Kind::Reg;
                right.reg = intReg(b, R11);
            }
            aluWith(Alu::Cmp, size, left, right);
        }
        return intCc(cond);
    }

    struct FloatFlags {
        Cc cc = Cc::E;
        int extra = 0;
    };

    FloatFlags emitFloatCompare(const Inst& inst) {
        const bool single = inst.from == Kind::F32;
        native::Value a = inst.a;
        native::Value b = inst.b;
        FloatFlags flags;
        bool swap = false;
        switch (inst.cond) {
            case Cond::OGt: flags.cc = Cc::A; break;
            case Cond::OGe: flags.cc = Cc::AE; break;
            case Cond::OLt: flags.cc = Cc::A; swap = true; break;
            case Cond::OLe: flags.cc = Cc::AE; swap = true; break;
            case Cond::ULtF: flags.cc = Cc::B; break;
            case Cond::ULeF: flags.cc = Cc::BE; break;
            case Cond::UGtF: flags.cc = Cc::B; swap = true; break;
            case Cond::UGeF: flags.cc = Cc::BE; swap = true; break;
            case Cond::UEq: flags.cc = Cc::E; break;
            case Cond::ONe: flags.cc = Cc::NE; break;
            case Cond::Ord: flags.cc = Cc::NP; break;
            case Cond::Uno: flags.cc = Cc::P; break;
            case Cond::OEq: flags.cc = Cc::E; flags.extra = 1; break;
            default: flags.cc = Cc::NE; flags.extra = 2; break;
        }
        if (swap) std::swap(a, b);
        const int left = floatReg(a, inst.from, abi_.floatScratch);
        if (b.isReg() && location(b.reg).reg < 0 && location(b.reg).slot >= 0)
            as_.ucomiM(single, left, slotMem(location(b.reg).slot));
        else
            as_.ucomi(single, left, floatReg(b, inst.from, abi_.floatScratch2));
        return flags;
    }

    void emitCompareValue(const Inst& inst) {
        const int dst = intDef(inst.dst, RAX);
        if (inst.op == Op::ICmp) {
            const Cc cc = emitIntCompare(inst);
            as_.setcc(cc, dst);
        } else {
            const FloatFlags flags = emitFloatCompare(inst);
            as_.setcc(flags.cc, dst);
            if (flags.extra == 1) {
                as_.setcc(Cc::NP, RCX);
                as_.aluRR(Alu::And, 1, dst, RCX);
            } else if (flags.extra == 2) {
                as_.setcc(Cc::P, RCX);
                as_.aluRR(Alu::Or, 1, dst, RCX);
            }
        }
        as_.movzx(1, dst, dst);
        commitInt(inst.dst, dst);
    }

    void jumpTo(int block, int next) {
        if (block != next) as_.jmp(labels_[static_cast<std::size_t>(block)]);
    }

    void branchOn(Cc cc, int target, int other, int next) {
        const int targetLabel = labels_[static_cast<std::size_t>(target)];
        const int otherLabel = labels_[static_cast<std::size_t>(other)];
        if (target == next) {
            as_.jcc(invert(cc), otherLabel);
        } else {
            as_.jcc(cc, targetLabel);
            jumpTo(other, next);
        }
    }

    void emitBranch(const Inst& inst, const Inst* fused, int next) {
        if (fused && fused->op == Op::ICmp) {
            branchOn(emitIntCompare(*fused), inst.target, inst.other, next);
            return;
        }
        if (fused && fused->op == Op::FCmp) {
            const FloatFlags flags = emitFloatCompare(*fused);
            const int targetLabel = labels_[static_cast<std::size_t>(inst.target)];
            const int otherLabel = labels_[static_cast<std::size_t>(inst.other)];
            if (flags.extra == 1) {
                as_.jcc(Cc::P, otherLabel);
                branchOn(Cc::E, inst.target, inst.other, next);
            } else if (flags.extra == 2) {
                as_.jcc(Cc::P, targetLabel);
                branchOn(Cc::NE, inst.target, inst.other, next);
            } else {
                branchOn(flags.cc, inst.target, inst.other, next);
            }
            return;
        }
        const int condition = intReg(inst.a, RAX);
        as_.testRR(4, condition, condition);
        branchOn(Cc::NE, inst.target, inst.other, next);
    }

    void emitSelect(const Inst& inst, const Inst* fused) {
        if (isFloat(inst.kind)) {
            const int dst = physical(native::Value::ofReg(inst.dst)) >= 0 ? location(inst.dst).reg : abi_.floatScratch;
            const int condition = intReg(inst.a, RAX);
            const int skip = as_.newLabel();
            as_.testRR(4, condition, condition);
            if (physical(inst.b) == dst) {
                as_.jcc(Cc::NE, skip);
                loadFloatInto(dst, inst.c, inst.kind);
            } else {
                loadFloatInto(dst, inst.c, inst.kind);
                as_.jcc(Cc::E, skip);
                loadFloatInto(dst, inst.b, inst.kind);
            }
            as_.bind(skip);
            commitFloat(inst.dst, dst);
            return;
        }
        const int dst = intDef(inst.dst, RAX);
        if (fused) {
            const Cc cc = emitIntCompare(*fused);
            if (physical(inst.b) == dst) {
                const int other = intReg(inst.c, RCX, true);
                as_.cmov(invert(cc), dst, other);
            } else {
                const int then = intReg(inst.b, RDX, true);
                loadIntInto(dst, inst.c, true);
                as_.cmov(cc, dst, then);
            }
            commitInt(inst.dst, dst);
            return;
        }
        int condition = intReg(inst.a, RCX);
        if (physical(inst.b) == dst) {
            const int other = intReg(inst.c, RDX);
            as_.testRR(4, condition, condition);
            as_.cmov(Cc::E, dst, other);
        } else {
            const int then = intReg(inst.b, RDX);
            if (condition == dst) {
                as_.movRR(8, RCX, condition);
                condition = RCX;
            }
            loadIntInto(dst, inst.c);
            as_.testRR(4, condition, condition);
            as_.cmov(Cc::NE, dst, then);
        }
        commitInt(inst.dst, dst);
    }

    void emitLoad(const Inst& inst) {
        const Mem mem = memoryOf(inst.memory, R11, RDX);
        if (isFloat(inst.kind)) {
            const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
            as_.movsdXM(inst.kind == Kind::F32, dst, mem);
            commitFloat(inst.dst, dst);
            return;
        }
        const int dst = intDef(inst.dst, RAX);
        const int size = byteSize(inst.kind);
        if (size == 8) as_.movRM(8, dst, mem);
        else if (size == 4) as_.movRM(4, dst, mem);
        else as_.movzxM(size, dst, mem);
        if (inst.kind == Kind::I1) as_.aluRI(Alu::And, 4, dst, 1);
        commitInt(inst.dst, dst);
    }

    void emitStore(const Inst& inst) {
        if (isFloat(inst.kind)) {
            const int value = floatReg(inst.c, inst.kind, abi_.floatScratch);
            const Mem mem = memoryOf(inst.memory, R11, RDX);
            as_.movsdMX(inst.kind == Kind::F32, mem, value);
            return;
        }
        const int size = byteSize(inst.kind);
        if (inst.c.isConst() && fitsImm(inst.c.number)) {
            const Mem mem = memoryOf(inst.memory, R11, RDX);
            as_.movMI(size, mem, static_cast<std::int32_t>(inst.c.number));
            return;
        }
        const int value = intReg(inst.c, RAX);
        const Mem mem = memoryOf(inst.memory, R11, RDX);
        as_.movMR(size, mem, value);
    }

    void emitAddress(const Inst& inst) {
        const int dst = intDef(inst.dst, RAX);
        const Mem mem = memoryOf(inst.memory, R11, RDX);
        as_.lea(dst, mem);
        commitInt(inst.dst, dst);
    }

    void emitCopy(const Inst& inst) {
        if (floating(inst.dst)) {
            const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
            loadFloatInto(dst, inst.a, f_.regKinds[static_cast<std::size_t>(inst.dst)]);
            commitFloat(inst.dst, dst);
            return;
        }
        const Location& where = location(inst.dst);
        if (where.reg < 0 && inst.a.isConst() && fitsImm(inst.a.number)) {
            if (where.slot >= 0) as_.movMI(8, slotMem(where.slot), static_cast<std::int32_t>(inst.a.number));
            return;
        }
        const int dst = intDef(inst.dst, RAX);
        loadIntInto(dst, inst.a);
        commitInt(inst.dst, dst);
    }

    void emitCast(const Inst& inst) {
        switch (inst.op) {
            case Op::ZExt:
            case Op::SExt:
            case Op::Trunc: {
                const int dst = intDef(inst.dst, RAX);
                const int source = intReg(inst.a, RAX);
                const int from = byteSize(inst.from);
                if (inst.op == Op::Trunc) {
                    if (source != dst) as_.movRR(8, dst, source);
                    if (inst.kind == Kind::I1) as_.aluRI(Alu::And, 4, dst, 1);
                } else if (inst.from == Kind::I1) {
                    if (source != dst) as_.movRR(8, dst, source);
                    if (inst.op == Op::SExt) as_.neg(8, dst);
                } else if (inst.op == Op::ZExt) {
                    as_.movzx(from, dst, source);
                } else {
                    as_.movsx(from, dst, source);
                }
                commitInt(inst.dst, dst);
                return;
            }
            case Op::SIToFP: {
                const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
                int source = intReg(inst.a, RAX);
                int size = 8;
                if (inst.from == Kind::I32) size = 4;
                else if (inst.from != Kind::I64) {
                    as_.movsx(inst.from == Kind::I16 ? 2 : 1, RAX, source);
                    if (inst.from == Kind::I1) {
                        as_.movRR(8, RAX, source);
                        as_.aluRI(Alu::And, 4, RAX, 1);
                        as_.neg(8, RAX);
                    }
                    source = RAX;
                }
                as_.xorpd(dst, dst);
                as_.cvtsi2sd(inst.kind == Kind::F32, size, dst, source);
                commitFloat(inst.dst, dst);
                return;
            }
            case Op::FPToSI: {
                const int dst = intDef(inst.dst, RAX);
                const int source = floatReg(inst.a, inst.from, abi_.floatScratch);
                as_.cvttsd2si(inst.from == Kind::F32, dst, source);
                commitInt(inst.dst, dst);
                return;
            }
            case Op::FPToSISat: {
                const int dst = intDef(inst.dst, RAX);
                const int source = floatReg(inst.a, Kind::F64, abi_.floatScratch);
                const int done = as_.newLabel();
                const int nan = as_.newLabel();
                as_.cvttsd2si(false, dst, source);
                as_.ucomiM(false, source, Mem::rip(out_.poolSymbol, pool_.constant(0x43E0000000000000ULL, 0)));
                as_.jcc(Cc::P, nan);
                as_.jcc(Cc::B, done);
                as_.movRI(dst, INT64_MAX);
                as_.jmp(done);
                as_.bind(nan);
                as_.movRI(dst, 0);
                as_.bind(done);
                commitInt(inst.dst, dst);
                return;
            }
            case Op::FPExt:
            case Op::FPTrunc: {
                const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
                const int source = floatReg(inst.a, inst.from, abi_.floatScratch2);
                if (inst.op == Op::FPExt) as_.cvtss2sd(dst, source);
                else as_.cvtsd2ss(dst, source);
                commitFloat(inst.dst, dst);
                return;
            }
            case Op::BitsToFloat: {
                const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
                as_.movqXR(dst, intReg(inst.a, RAX));
                commitFloat(inst.dst, dst);
                return;
            }
            case Op::FloatToBits: {
                const int dst = intDef(inst.dst, RAX);
                as_.movqRX(dst, floatReg(inst.a, inst.from, abi_.floatScratch));
                if (inst.from == Kind::F32) as_.movRR(4, dst, dst);
                commitInt(inst.dst, dst);
                return;
            }
            default:
                return;
        }
    }

    void emitFloatBinary(const Inst& inst) {
        const bool single = inst.kind == Kind::F32;
        const Sse op = inst.op == Op::FAdd ? Sse::Add : inst.op == Op::FSub ? Sse::Sub
            : inst.op == Op::FMul ? Sse::Mul : Sse::Div;
        const bool commutes = inst.op == Op::FAdd || inst.op == Op::FMul;
        const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
        native::Value a = inst.a;
        native::Value b = inst.b;
        if (commutes && physical(b) == dst && physical(a) != dst) std::swap(a, b);
        if (physical(b) == dst && physical(a) != dst) {
            as_.movsdXX(abi_.floatScratch2, dst);
            loadFloatInto(dst, a, inst.kind);
            as_.sseXX(op, single, dst, abi_.floatScratch2);
            commitFloat(inst.dst, dst);
            return;
        }
        loadFloatInto(dst, a, inst.kind);
        if (b.isReg() && location(b.reg).reg < 0 && location(b.reg).slot >= 0)
            as_.sseXM(op, single, dst, slotMem(location(b.reg).slot));
        else if (b.isConst())
            as_.sseXM(op, single, dst, Mem::rip(out_.poolSymbol, floatConstant(b.number, inst.kind)));
        else
            as_.sseXX(op, single, dst, floatReg(b, inst.kind, abi_.floatScratch2));
        commitFloat(inst.dst, dst);
    }

    void emitFloatUnary(const Inst& inst) {
        const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : abi_.floatScratch;
        loadFloatInto(dst, inst.a, inst.kind);
        if (inst.op == Op::FNeg) {
            const std::uint64_t mask = inst.kind == Kind::F32 ? 0x80000000ULL : 0x8000000000000000ULL;
            as_.xorpdM(dst, Mem::rip(out_.poolSymbol, pool_.constant(mask, 0)));
        } else {
            as_.sseXX(Sse::Sqrt, inst.kind == Kind::F32, dst, dst);
        }
        commitFloat(inst.dst, dst);
    }

    Source sourceOf(const native::Value& value) {
        Source source;
        if (value.isReg() && location(value.reg).reg >= 0) {
            source.kind = Source::Kind::Phys;
            source.phys = location(value.reg).reg;
        } else {
            source.kind = Source::Kind::Value;
            source.value = value;
        }
        return source;
    }

    void resolveMoves(std::vector<Move> moves, bool floatClass, const std::vector<Kind>& kinds) {
        const int scratch = floatClass ? abi_.floatScratch : R11;
        std::vector<Kind> kindOf = kinds;
        std::vector<Move> pending;
        std::vector<Kind> pendingKinds;
        for (std::size_t i = 0; i < moves.size(); ++i) {
            if (moves[i].src.kind == Source::Kind::Phys && moves[i].src.phys == moves[i].dst) continue;
            pending.push_back(moves[i]);
            pendingKinds.push_back(kindOf[i]);
        }
        const auto perform = [&](const Move& move, Kind kind) {
            if (move.src.kind == Source::Kind::Phys) {
                if (floatClass) as_.movsdXX(move.dst, move.src.phys);
                else as_.movRR(8, move.dst, move.src.phys);
            } else if (move.src.kind == Source::Kind::Memory) {
                if (floatClass) as_.movsdXM(kind == Kind::F32, move.dst, move.src.memory);
                else as_.movRM(8, move.dst, move.src.memory);
            } else {
                if (floatClass) loadFloatInto(move.dst, move.src.value, kind);
                else loadIntInto(move.dst, move.src.value);
            }
        };
        while (!pending.empty()) {
            bool progress = false;
            for (std::size_t i = 0; i < pending.size(); ++i) {
                bool blocked = false;
                for (std::size_t j = 0; j < pending.size(); ++j)
                    if (j != i && pending[j].src.kind == Source::Kind::Phys &&
                        pending[j].src.phys == pending[i].dst)
                        blocked = true;
                if (blocked) continue;
                perform(pending[i], pendingKinds[i]);
                pending.erase(pending.begin() + static_cast<long>(i));
                pendingKinds.erase(pendingKinds.begin() + static_cast<long>(i));
                progress = true;
                break;
            }
            if (progress) continue;
            const int busy = pending.front().dst;
            if (floatClass) as_.movsdXX(scratch, busy);
            else as_.movRR(8, scratch, busy);
            for (auto& move : pending)
                if (move.src.kind == Source::Kind::Phys && move.src.phys == busy) move.src.phys = scratch;
        }
    }

    static std::vector<Kind> argumentKinds(const Inst& inst) {
        std::vector<Kind> kinds;
        for (std::size_t i = 0; i < inst.args.size(); ++i)
            kinds.push_back(i < inst.argKinds.size() ? inst.argKinds[i] : Kind::I64);
        return kinds;
    }

    void emitCall(const Inst& inst) {
        std::vector<Move> intMoves;
        std::vector<Kind> intKinds;
        std::vector<Move> floatMoves;
        std::vector<Kind> floatKinds;
        const std::vector<Kind> kinds = argumentKinds(inst);
        const std::vector<ArgumentPlace> places = placeArguments(abi_, kinds);
        int floatsInRegisters = 0;
        for (std::size_t i = 0; i < inst.args.size(); ++i) {
            const Kind kind = kinds[i];
            const native::Value& arg = inst.args[i];
            if (places[i].reg >= 16) {
                floatMoves.push_back({places[i].reg - 16, sourceOf(arg)});
                floatKinds.push_back(kind);
                ++floatsInRegisters;
                continue;
            }
            if (places[i].reg >= 0) {
                intMoves.push_back({places[i].reg, sourceOf(arg)});
                intKinds.push_back(kind);
                continue;
            }
            const Mem slot = Mem::at(RSP, abi_.shadow + 8 * places[i].stack);
            if (isFloat(kind)) {
                as_.movsdMX(kind == Kind::F32, slot, floatReg(arg, kind, abi_.floatScratch));
            } else if (arg.isConst() && fitsImm(arg.number)) {
                as_.movMI(8, slot, static_cast<std::int32_t>(arg.number));
            } else {
                as_.movMR(8, slot, intReg(arg, RAX));
            }
        }
        const bool direct = inst.callee.isSymbol();
        if (!direct) loadIntInto(RAX, inst.callee);
        resolveMoves(intMoves, false, intKinds);
        resolveMoves(floatMoves, true, floatKinds);
        const bool variadic = inst.variadic && !abi_.windows;
        if (!direct && variadic) as_.movRR(8, R11, RAX);
        if (variadic) as_.movRIKeep(RAX, floatsInRegisters);
        if (direct) as_.callSymbol(inst.callee.symbol);
        else as_.callReg(variadic ? R11 : RAX);
        if (inst.dst < 0) return;
        if (isFloat(inst.kind)) {
            const int dst = location(inst.dst).reg >= 0 ? location(inst.dst).reg : 0;
            if (dst != 0) as_.movsdXX(dst, 0);
            commitFloat(inst.dst, dst);
            return;
        }
        if (inst.kind == Kind::I1) as_.movzx(1, RAX, RAX);
        const int dst = intDef(inst.dst, RAX);
        if (dst != RAX) as_.movRR(8, dst, RAX);
        commitInt(inst.dst, dst);
    }

    void emitEpilogue() {
        for (std::size_t i = 0; i < savedFloat_.size(); ++i)
            as_.movupsXM(savedFloat_[i], Mem::at(RSP, floatSaveBase_ + 16 * static_cast<std::int32_t>(i)));
        if (frame_ > 0) as_.aluRI(Alu::Add, 8, RSP, frame_);
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) as_.pop(*it);
        as_.ret();
    }

    void emitReturn(const Inst& inst) {
        if (!inst.a.isNone()) {
            if (isFloat(inst.kind)) loadFloatInto(0, inst.a, inst.kind);
            else loadIntInto(RAX, inst.a);
        }
        emitEpilogue();
    }

    void emitParameters() {
        std::vector<Move> intMoves;
        std::vector<Kind> intKinds;
        std::vector<Move> floatMoves;
        std::vector<Kind> floatKinds;
        std::vector<std::pair<int, Mem>> fromStack;
        const std::vector<ArgumentPlace> places = placeArguments(abi_, f_.paramKinds);
        const int incoming = frame_ + 8 * static_cast<int>(saved_.size()) + 8 + abi_.shadow;
        for (std::size_t i = 0; i < f_.params.size(); ++i) {
            const int vreg = f_.params[i];
            const Kind kind = f_.paramKinds[i];
            Source source;
            if (places[i].reg >= 0) {
                source.kind = Source::Kind::Phys;
                source.phys = places[i].reg >= 16 ? places[i].reg - 16 : places[i].reg;
            } else {
                source.kind = Source::Kind::Memory;
                source.memory = Mem::at(RSP, incoming + 8 * places[i].stack);
            }
            const Location& where = location(vreg);
            if (where.reg < 0) {
                if (where.slot < 0) continue;
                if (source.kind == Source::Kind::Phys) {
                    if (isFloat(kind)) as_.movsdMX(kind == Kind::F32, slotMem(where.slot), source.phys);
                    else as_.movMR(8, slotMem(where.slot), source.phys);
                } else {
                    fromStack.emplace_back(vreg, source.memory);
                }
                continue;
            }
            if (source.kind == Source::Kind::Memory) {
                fromStack.emplace_back(vreg, source.memory);
                continue;
            }
            if (isFloat(kind)) {
                floatMoves.push_back({where.reg, source});
                floatKinds.push_back(kind);
            } else {
                intMoves.push_back({where.reg, source});
                intKinds.push_back(kind);
            }
        }
        resolveMoves(intMoves, false, intKinds);
        resolveMoves(floatMoves, true, floatKinds);
        for (const auto& [vreg, memory] : fromStack) {
            const Kind kind = f_.regKinds[static_cast<std::size_t>(vreg)];
            if (isFloat(kind)) {
                const int dst = location(vreg).reg >= 0 ? location(vreg).reg : abi_.floatScratch;
                as_.movsdXM(kind == Kind::F32, dst, memory);
                commitFloat(vreg, dst);
            } else {
                const int dst = intDef(vreg, RAX);
                as_.movRM(8, dst, memory);
                commitInt(vreg, dst);
            }
        }
    }

    void emitInst(const Inst& inst, const Inst* previous, int next) {
        const Inst* fused = previous && previous->fused && (previous->op == Op::ICmp || previous->op == Op::FCmp)
            ? previous : nullptr;
        switch (inst.op) {
            case Op::Copy:
            case Op::Opaque: emitCopy(inst); return;
            case Op::Add: emitAlu(inst, Alu::Add, true); return;
            case Op::Sub: emitAlu(inst, Alu::Sub, false); return;
            case Op::And: emitAlu(inst, Alu::And, true); return;
            case Op::Or: emitAlu(inst, Alu::Or, true); return;
            case Op::Xor: emitAlu(inst, Alu::Xor, true); return;
            case Op::Mul: emitMul(inst); return;
            case Op::SDiv: case Op::SRem: case Op::UDiv: case Op::URem: emitDivision(inst); return;
            case Op::Shl: case Op::LShr: case Op::AShr: emitShift(inst); return;
            case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: emitFloatBinary(inst); return;
            case Op::FNeg: case Op::FSqrt: emitFloatUnary(inst); return;
            case Op::ICmp: case Op::FCmp:
                if (!inst.fused) emitCompareValue(inst);
                return;
            case Op::Select: emitSelect(inst, fused); return;
            case Op::ZExt: case Op::SExt: case Op::Trunc: case Op::SIToFP: case Op::FPToSI:
            case Op::FPToSISat: case Op::FPExt: case Op::FPTrunc: case Op::BitsToFloat:
            case Op::FloatToBits:
                emitCast(inst);
                return;
            case Op::Load: emitLoad(inst); return;
            case Op::Store: emitStore(inst); return;
            case Op::Address: emitAddress(inst); return;
            case Op::Frame: {
                const int dst = intDef(inst.dst, RAX);
                as_.lea(dst, Mem::at(RSP, frameBase_ + frameOffsets_[static_cast<std::size_t>(inst.memory.disp)]));
                commitInt(inst.dst, dst);
                return;
            }
            case Op::Call: emitCall(inst); return;
            case Op::Ret: emitReturn(inst); return;
            case Op::Jump: jumpTo(inst.target, next); return;
            case Op::Branch: emitBranch(inst, fused, next); return;
            case Op::Unreachable: as_.ud2(); return;
            default:
                error_ = "native backend: cannot emit instruction in " + f_.name;
                return;
        }
    }

    void emitBody() {
        std::vector<bool> loopStart(f_.blocks.size(), false);
        for (std::size_t i = 0; i < layout_.size(); ++i)
            for (const int next : successors(f_.blocks[static_cast<std::size_t>(layout_[i])]))
                if (position_[static_cast<std::size_t>(next)] >= 0 &&
                    position_[static_cast<std::size_t>(next)] <= static_cast<int>(i))
                    loopStart[static_cast<std::size_t>(next)] = true;
        for (std::size_t i = 0; i < layout_.size(); ++i) {
            const int b = layout_[i];
            if (loopStart[static_cast<std::size_t>(b)] && i > 0) as_.alignTo(16);
            as_.bind(labels_[static_cast<std::size_t>(b)]);
            const int next = i + 1 < layout_.size() ? layout_[i + 1] : -1;
            const auto& insts = f_.blocks[static_cast<std::size_t>(b)].insts;
            for (std::size_t k = 0; k < insts.size(); ++k) {
                if (insts[k].folded) continue;
                if ((insts[k].op == Op::Branch || insts[k].op == Op::Select) && k >= 2 && insts[k - 2].folded)
                    testMask_ = &insts[k - 2];
                emitInst(insts[k], k > 0 ? &insts[k - 1] : nullptr, next);
                testMask_ = nullptr;
            }
        }
    }

    void emit() {
        std::int64_t frameBytes = 0;
        frameOffsets_.assign(f_.frameSlots.size(), 0);
        std::vector<bool> usedSlots(f_.frameSlots.size(), false);
        for (const auto& block : f_.blocks)
            for (const auto& inst : block.insts)
                if (inst.op == Op::Frame) usedSlots[static_cast<std::size_t>(inst.memory.disp)] = true;
        for (std::size_t slot = 0; slot < f_.frameSlots.size(); ++slot) {
            if (!usedSlots[slot]) continue;
            frameOffsets_[slot] = static_cast<std::int32_t>(frameBytes);
            frameBytes += f_.frameSlots[slot];
        }
        labels_.assign(f_.blocks.size(), -1);
        for (const int b : layout_) labels_[static_cast<std::size_t>(b)] = as_.newLabel();

        const std::uint32_t start = as_.here();
        std::int64_t outgoingBytes = 0;
        for (const auto& block : f_.blocks)
            for (const auto& inst : block.insts)
                if (inst.op == Op::Call) {
                    int stack = 0;
                    for (const auto& place : placeArguments(abi_, argumentKinds(inst)))
                        if (place.stack >= 0) ++stack;
                    outgoingBytes = std::max<std::int64_t>(outgoingBytes, abi_.shadow + 8 * stack);
                }
        spillBase_ = static_cast<std::int32_t>(outgoingBytes);
        frameBase_ = spillBase_ + 8 * spills_;
        floatSaveBase_ = static_cast<std::int32_t>(frameBase_ + frameBytes);
        std::int64_t frame = floatSaveBase_ + 16 * static_cast<std::int64_t>(savedFloat_.size());
        const std::int64_t pushed = 8 * static_cast<std::int64_t>(saved_.size());
        if ((frame + pushed + 8) % 16 != 0) frame += 8;
        frame_ = static_cast<std::int32_t>(frame);
        out_.functions.emplace_back(module_.symbol(f_.name), start);
        for (const int reg : saved_) as_.push(reg);
        if (abi_.windows)
            for (std::int32_t page = 4096; page <= frame_; page += 4096)
                as_.aluMI(Alu::Or, 8, Mem::at(RSP, -page), 0);
        if (frame_ > 0) as_.aluRI(Alu::Sub, 8, RSP, frame_);
        for (std::size_t i = 0; i < savedFloat_.size(); ++i)
            as_.movupsMX(Mem::at(RSP, floatSaveBase_ + 16 * static_cast<std::int32_t>(i)), savedFloat_[i]);
        emitParameters();
        emitBody();
    }

    Module& module_;
    Function& f_;
    CodeOutput& out_;
    Assembler& as_;
    PoolBuilder& pool_;
    std::vector<int> layout_;
    std::vector<int> position_;
    std::vector<int> depth_;
    std::vector<int> uses_;
    std::vector<std::vector<std::uint64_t>> liveIn_;
    std::vector<std::vector<std::uint64_t>> liveOut_;
    std::vector<int> blockStart_;
    std::vector<int> blockEnd_;
    std::vector<Interval> intervals_;
    std::vector<int> calls_;
    std::vector<Location> locations_;
    const Inst* testMask_ = nullptr;
    std::vector<int> hints_;
    std::vector<int> copyHints_;
    std::vector<int> saved_;
    std::vector<int> savedFloat_;
    std::int32_t floatSaveBase_ = 0;
    const Abi& abi_;
    std::vector<int> labels_;
    std::vector<std::int32_t> frameOffsets_;
    int spills_ = 0;
    std::int32_t spillBase_ = 0;
    std::int32_t frameBase_ = 0;
    std::int32_t frame_ = 0;
    std::string error_;
};
}

bool generateCode(Module& module, CodeOutput& output, std::string& error, Target target) {
    const Abi abi = abiFor(target);
    output.poolSymbol = module.symbol("kith.native.pool");
    PoolBuilder pool(output.pool);
    pool.constant(0, 0);
    inlineCalls(module);
    for (auto& function : module.functions) {
        optimizeFunction(function, module.symbol(function.name));
        while (output.assembler.here() % 16 != 0) output.assembler.code.push_back(0xCC);
        if (!FunctionCompiler(module, function, output, pool, abi).run(error)) return false;
    }
    output.assembler.finish();
    return true;
}
}
