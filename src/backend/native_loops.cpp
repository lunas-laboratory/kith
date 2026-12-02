#include "native_passes.hpp"
#include <algorithm>

namespace kith::native {
std::vector<int> reversePostorder(const Function& function) {
    const std::size_t count = function.blocks.size();
    std::vector<int> order;
    if (count == 0) return order;
    std::vector<int> state(count, 0);
    std::vector<std::pair<int, std::size_t>> stack = {{0, 0}};
    state[0] = 1;
    while (!stack.empty()) {
        auto& [block, next] = stack.back();
        const std::vector<int> targets = successors(function.blocks[static_cast<std::size_t>(block)]);
        if (next < targets.size()) {
            const int target = targets[targets.size() - 1 - next++];
            if (state[static_cast<std::size_t>(target)] == 0) {
                state[static_cast<std::size_t>(target)] = 1;
                stack.emplace_back(target, 0);
            }
            continue;
        }
        order.push_back(block);
        stack.pop_back();
    }
    std::reverse(order.begin(), order.end());
    return order;
}

std::vector<int> dominators(const Function& function, const std::vector<int>& order) {
    const std::size_t count = function.blocks.size();
    std::vector<int> position(count, -1);
    for (std::size_t i = 0; i < order.size(); ++i) position[static_cast<std::size_t>(order[i])] = static_cast<int>(i);
    std::vector<std::vector<int>> predecessors(count);
    for (const int block : order)
        for (const int next : successors(function.blocks[static_cast<std::size_t>(block)]))
            predecessors[static_cast<std::size_t>(next)].push_back(block);
    std::vector<int> idom(count, -1);
    if (order.empty()) return idom;
    idom[static_cast<std::size_t>(order.front())] = order.front();
    const auto intersect = [&](int a, int b) {
        while (a != b) {
            while (position[static_cast<std::size_t>(a)] > position[static_cast<std::size_t>(b)])
                a = idom[static_cast<std::size_t>(a)];
            while (position[static_cast<std::size_t>(b)] > position[static_cast<std::size_t>(a)])
                b = idom[static_cast<std::size_t>(b)];
        }
        return a;
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t i = 1; i < order.size(); ++i) {
            const int block = order[i];
            int chosen = -1;
            for (const int pred : predecessors[static_cast<std::size_t>(block)]) {
                if (idom[static_cast<std::size_t>(pred)] < 0) continue;
                chosen = chosen < 0 ? pred : intersect(pred, chosen);
            }
            if (chosen >= 0 && idom[static_cast<std::size_t>(block)] != chosen) {
                idom[static_cast<std::size_t>(block)] = chosen;
                changed = true;
            }
        }
    }
    return idom;
}

namespace {
bool dominates(const std::vector<int>& idom, int a, int b) {
    int guard = 0;
    while (guard++ < 100000) {
        if (b == a) return true;
        const int up = idom[static_cast<std::size_t>(b)];
        if (up < 0 || up == b) return false;
        b = up;
    }
    return false;
}

struct Loop {
    int header = -1;
    std::vector<bool> body;
    std::size_t size = 0;
};

bool mayTrap(Op op) {
    return op == Op::SDiv || op == Op::SRem || op == Op::UDiv || op == Op::URem;
}

class Hoister {
public:
    explicit Hoister(Function& function) : f_(function) {}

    void run() {
        order_ = reversePostorder(f_);
        idom_ = dominators(f_, order_);
        predecessors_.assign(f_.blocks.size(), {});
        for (const int block : order_)
            for (const int next : successors(f_.blocks[static_cast<std::size_t>(block)]))
                predecessors_[static_cast<std::size_t>(next)].push_back(block);
        findLoops();
        countDefinitions();
        std::sort(loops_.begin(), loops_.end(),
                  [](const Loop& a, const Loop& b) { return a.size < b.size; });
        for (const auto& loop : loops_) hoist(loop);
    }

private:
    void findLoops() {
        for (const int block : order_)
            for (const int header : successors(f_.blocks[static_cast<std::size_t>(block)])) {
                if (!dominates(idom_, header, block)) continue;
                Loop* loop = nullptr;
                for (auto& known : loops_)
                    if (known.header == header) loop = &known;
                if (!loop) {
                    loops_.push_back({header, std::vector<bool>(f_.blocks.size(), false), 0});
                    loop = &loops_.back();
                    loop->body[static_cast<std::size_t>(header)] = true;
                    loop->size = 1;
                }
                std::vector<int> work = {block};
                while (!work.empty()) {
                    const int at = work.back();
                    work.pop_back();
                    if (loop->body[static_cast<std::size_t>(at)]) continue;
                    loop->body[static_cast<std::size_t>(at)] = true;
                    ++loop->size;
                    for (const int pred : predecessors_[static_cast<std::size_t>(at)]) work.push_back(pred);
                }
            }
    }

    void countDefinitions() {
        defs_.assign(f_.regKinds.size(), 0);
        for (const int param : f_.params) ++defs_[static_cast<std::size_t>(param)];
        for (const auto& block : f_.blocks)
            for (const auto& inst : block.insts)
                if (inst.dst >= 0) ++defs_[static_cast<std::size_t>(inst.dst)];
    }

    void hoist(const Loop& loop) {
        int preheader = -1;
        for (const int pred : predecessors_[static_cast<std::size_t>(loop.header)]) {
            if (loop.body[static_cast<std::size_t>(pred)]) continue;
            if (preheader >= 0) return;
            preheader = pred;
        }
        if (preheader < 0) return;
        Block& before = f_.blocks[static_cast<std::size_t>(preheader)];
        if (before.insts.empty() || before.insts.back().op != Op::Jump) return;

        std::vector<bool> inside(f_.regKinds.size(), false);
        bool calls = false;
        bool storesHeader = false;
        bool storesItem = false;
        bool storesField = false;
        for (std::size_t b = 0; b < f_.blocks.size(); ++b) {
            if (!loop.body[b]) continue;
            for (const auto& inst : f_.blocks[b].insts) {
                if (inst.dst >= 0) inside[static_cast<std::size_t>(inst.dst)] = true;
                if (inst.op == Op::Call) calls = true;
                if (inst.op == Op::Store) {
                    storesHeader = storesHeader || inst.alias == Alias::Header ||
                        inst.alias == Alias::Unknown;
                    storesItem = storesItem || inst.alias == Alias::Item || inst.alias == Alias::Unknown;
                    storesField = storesField || inst.alias == Alias::Field ||
                        inst.alias == Alias::Unknown;
                }
            }
        }
        const auto invariant = [&](const Value& value) {
            return !value.isReg() || static_cast<std::size_t>(value.reg) >= inside.size() ||
                !inside[static_cast<std::size_t>(value.reg)];
        };
        const auto movable = [&](const Inst& inst) {
            if (inst.dst < 0 || defs_[static_cast<std::size_t>(inst.dst)] != 1) return false;
            if (inst.op == Op::Phi || inst.op == Op::Call || inst.op == Op::Frame || inst.op == Op::Opaque ||
                inst.op == Op::Address ||
                inst.op == Op::Store || mayTrap(inst.op))
                return false;
            if (inst.op == Op::Load) {
                if (calls) return false;
                if (inst.alias == Alias::Header && storesHeader) return false;
                if (inst.alias == Alias::Item && storesItem) return false;
                if (inst.alias == Alias::Field && storesField) return false;
                if (inst.alias == Alias::Unknown) return false;
            }
            bool all = true;
            forEachUse(inst, [&](const Value& value) { all = all && invariant(value); });
            return all;
        };
        std::vector<Inst> moved;
        std::vector<std::pair<std::int64_t, int>> constants;
        for (std::size_t b = 0; b < f_.blocks.size(); ++b) {
            if (!loop.body[b]) continue;
            for (auto& inst : f_.blocks[b].insts) {
                const bool floating = inst.op == Op::FAdd || inst.op == Op::FSub || inst.op == Op::FMul ||
                    inst.op == Op::FDiv || inst.op == Op::FCmp;
                if (!floating) continue;
                const Kind kind = inst.op == Op::FCmp ? inst.from : inst.kind;
                if (kind != Kind::F64) continue;
                for (Value* operand : {&inst.a, &inst.b}) {
                    if (!operand->isConst() || operand->number == 0) continue;
                    int reg = -1;
                    for (const auto& [bits, known] : constants)
                        if (bits == operand->number) reg = known;
                    if (reg < 0) {
                        reg = f_.newReg(Kind::F64);
                        constants.emplace_back(operand->number, reg);
                        Inst copy;
                        copy.op = Op::Copy;
                        copy.kind = Kind::F64;
                        copy.dst = reg;
                        copy.a = *operand;
                        copy.pinned = true;
                        moved.push_back(copy);
                        defs_.push_back(1);
                    }
                    *operand = Value::ofReg(reg);
                }
            }
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (const int b : order_) {
                if (!loop.body[static_cast<std::size_t>(b)]) continue;
                auto& insts = f_.blocks[static_cast<std::size_t>(b)].insts;
                std::vector<Inst> kept;
                kept.reserve(insts.size());
                for (auto& inst : insts) {
                    if (movable(inst)) {
                        inside[static_cast<std::size_t>(inst.dst)] = false;
                        moved.push_back(std::move(inst));
                        changed = true;
                    } else {
                        kept.push_back(std::move(inst));
                    }
                }
                insts = std::move(kept);
            }
        }
        if (moved.empty()) return;
        Inst jump = std::move(before.insts.back());
        before.insts.pop_back();
        for (auto& inst : moved) before.insts.push_back(std::move(inst));
        before.insts.push_back(std::move(jump));
    }

    Function& f_;
    std::vector<int> order_;
    std::vector<int> idom_;
    std::vector<std::vector<int>> predecessors_;
    std::vector<Loop> loops_;
    std::vector<int> defs_;
};
}

void hoistLoopInvariants(Function& function) {
    Hoister(function).run();
}

namespace {
struct LoopInfo {
    std::vector<int> order;
    std::vector<int> idom;
    std::vector<std::vector<int>> predecessors;
    std::vector<Loop> loops;
};

LoopInfo analyzeLoops(const Function& f) {
    LoopInfo info;
    info.order = reversePostorder(f);
    info.idom = dominators(f, info.order);
    info.predecessors.assign(f.blocks.size(), {});
    for (const int block : info.order)
        for (const int next : successors(f.blocks[static_cast<std::size_t>(block)]))
            info.predecessors[static_cast<std::size_t>(next)].push_back(block);
    for (const int block : info.order)
        for (const int header : successors(f.blocks[static_cast<std::size_t>(block)])) {
            if (!dominates(info.idom, header, block)) continue;
            Loop* loop = nullptr;
            for (auto& known : info.loops)
                if (known.header == header) loop = &known;
            if (!loop) {
                info.loops.push_back({header, std::vector<bool>(f.blocks.size(), false), 1});
                loop = &info.loops.back();
                loop->body[static_cast<std::size_t>(header)] = true;
            }
            std::vector<int> work = {block};
            while (!work.empty()) {
                const int at = work.back();
                work.pop_back();
                if (loop->body[static_cast<std::size_t>(at)]) continue;
                loop->body[static_cast<std::size_t>(at)] = true;
                ++loop->size;
                for (const int pred : info.predecessors[static_cast<std::size_t>(at)]) work.push_back(pred);
            }
        }
    std::sort(info.loops.begin(), info.loops.end(),
              [](const Loop& a, const Loop& b) { return a.size < b.size; });
    return info;
}

struct Location {
    Value base;
    std::int64_t disp = 0;
    Kind kind = Kind::I64;
    bool stored = false;
};

bool promoteOne(Function& f, const LoopInfo& info, const Loop& loop) {
    int preheader = -1;
    for (const int pred : info.predecessors[static_cast<std::size_t>(loop.header)]) {
        if (loop.body[static_cast<std::size_t>(pred)]) continue;
        if (preheader >= 0) return false;
        preheader = pred;
    }
    if (preheader < 0) return false;
    if (f.blocks[static_cast<std::size_t>(preheader)].insts.empty() ||
        f.blocks[static_cast<std::size_t>(preheader)].insts.back().op != Op::Jump)
        return false;
    std::vector<bool> inside(f.regKinds.size(), false);
    for (std::size_t b = 0; b < f.blocks.size(); ++b)
        if (loop.body[b])
            for (const auto& inst : f.blocks[b].insts)
                if (inst.dst >= 0) inside[static_cast<std::size_t>(inst.dst)] = true;
    std::vector<Location> locations;
    bool fieldBaseKnown = false;
    Value fieldBase;
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        if (!loop.body[b]) continue;
        for (const auto& inst : f.blocks[b].insts) {
            if (inst.op == Op::Call) return false;
            if (inst.op != Op::Load && inst.op != Op::Store) continue;
            if (inst.alias == Alias::Unknown) return false;
            if (inst.alias != Alias::Field) continue;
            const Memory& memory = inst.memory;
            const bool steady = !memory.base.isReg() || !inside[static_cast<std::size_t>(memory.base.reg)];
            if (!steady || !memory.index.isNone() || byteSize(inst.kind) != 8 || memory.disp % 8 != 0)
                return false;
            if (!fieldBaseKnown) {
                fieldBase = memory.base;
                fieldBaseKnown = true;
            } else if (!(fieldBase == memory.base)) {
                return false;
            }
            Location* found = nullptr;
            for (auto& location : locations)
                if (location.disp == memory.disp) found = &location;
            if (!found) {
                locations.push_back({memory.base, memory.disp, inst.kind, false});
                found = &locations.back();
            } else if (isFloat(found->kind) != isFloat(inst.kind)) {
                return false;
            }
            if (inst.op == Op::Store) found->stored = true;
        }
    }
    bool anyStored = false;
    for (const auto& location : locations) anyStored = anyStored || location.stored;
    if (locations.empty() || !anyStored) return false;

    std::vector<int> variables;
    std::vector<Inst> loads;
    for (const auto& location : locations) {
        const int variable = f.newReg(location.kind);
        variables.push_back(variable);
        Inst load;
        load.op = Op::Load;
        load.kind = location.kind;
        load.dst = variable;
        load.memory.base = location.base;
        load.memory.disp = location.disp;
        load.alias = Alias::Field;
        loads.push_back(load);
    }
    auto& before = f.blocks[static_cast<std::size_t>(preheader)].insts;
    before.insert(before.end() - 1, loads.begin(), loads.end());
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        if (!loop.body[b]) continue;
        for (auto& inst : f.blocks[b].insts) {
            if ((inst.op != Op::Load && inst.op != Op::Store) || inst.alias != Alias::Field) continue;
            std::size_t which = 0;
            while (locations[which].disp != inst.memory.disp) ++which;
            const int variable = variables[which];
            Inst copy;
            copy.op = Op::Copy;
            copy.kind = locations[which].kind;
            if (inst.op == Op::Load) {
                copy.dst = inst.dst;
                copy.a = Value::ofReg(variable);
            } else {
                copy.dst = variable;
                copy.a = inst.c;
            }
            inst = copy;
        }
    }
    const std::size_t original = f.blocks.size();
    for (std::size_t b = 0; b < original; ++b) {
        if (!loop.body[b]) continue;
        if (f.blocks[b].insts.empty()) continue;
        for (int side = 0; side < 2; ++side) {
            Inst& last = f.blocks[b].insts.back();
            int& target = side == 0 ? last.target : last.other;
            if (target < 0 || loop.body[static_cast<std::size_t>(target)]) continue;
            if (last.op != Op::Jump && last.op != Op::Branch) continue;
            if (side == 1 && last.op != Op::Branch) continue;
            const int exit = target;
            Block split;
            split.name = f.blocks[static_cast<std::size_t>(exit)].name + ".spill";
            for (std::size_t i = 0; i < locations.size(); ++i) {
                if (!locations[i].stored) continue;
                Inst store;
                store.op = Op::Store;
                store.kind = locations[i].kind;
                store.c = Value::ofReg(variables[i]);
                store.memory.base = locations[i].base;
                store.memory.disp = locations[i].disp;
                store.alias = Alias::Field;
                split.insts.push_back(store);
            }
            Inst jump;
            jump.op = Op::Jump;
            jump.target = exit;
            split.insts.push_back(jump);
            f.blocks.push_back(std::move(split));
            const int created = static_cast<int>(f.blocks.size()) - 1;
            Inst& again = f.blocks[b].insts.back();
            (side == 0 ? again.target : again.other) = created;
            for (auto& inst : f.blocks[static_cast<std::size_t>(exit)].insts)
                if (inst.op == Op::Phi)
                    for (auto& entry : inst.incoming)
                        if (entry.first == static_cast<int>(b)) entry.first = created;
        }
    }
    return true;
}
}

namespace {
bool rotateOne(Function& f, const LoopInfo& info, const Loop& loop) {
    const int header = loop.header;
    Block& head = f.blocks[static_cast<std::size_t>(header)];
    if (head.insts.empty() || head.insts.size() > 8 || head.insts.back().op != Op::Branch) return false;
    const Inst branch = head.insts.back();
    const bool targetInside = loop.body[static_cast<std::size_t>(branch.target)];
    const bool otherInside = loop.body[static_cast<std::size_t>(branch.other)];
    if (targetInside == otherInside) return false;
    const int body = targetInside ? branch.target : branch.other;
    const int exit = targetInside ? branch.other : branch.target;
    if (body == header) return false;
    int latch = -1;
    for (const int pred : info.predecessors[static_cast<std::size_t>(header)]) {
        if (!loop.body[static_cast<std::size_t>(pred)]) continue;
        if (latch >= 0) return false;
        latch = pred;
    }
    if (latch < 0 || latch == header) return false;
    Block& tail = f.blocks[static_cast<std::size_t>(latch)];
    if (tail.insts.empty() || tail.insts.back().op != Op::Jump) return false;
    for (const int block : {header, body, exit})
        for (const auto& inst : f.blocks[static_cast<std::size_t>(block)].insts)
            if (inst.op == Op::Phi) return false;
    for (std::size_t i = 0; i + 1 < head.insts.size(); ++i) {
        const Op op = head.insts[i].op;
        if (op == Op::Call || op == Op::Store || op == Op::Frame || op == Op::Opaque) return false;
    }
    std::vector<int> definedHere;
    for (std::size_t i = 0; i + 1 < head.insts.size(); ++i)
        if (head.insts[i].dst >= 0) definedHere.push_back(head.insts[i].dst);
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        if (static_cast<int>(b) == header) continue;
        for (const auto& inst : f.blocks[b].insts) {
            bool outside = false;
            forEachUse(inst, [&](const Value& value) {
                if (value.isReg() && std::find(definedHere.begin(), definedHere.end(), value.reg) != definedHere.end())
                    outside = true;
            });
            if (outside || (inst.dst >= 0 &&
                            std::find(definedHere.begin(), definedHere.end(), inst.dst) != definedHere.end()))
                return false;
        }
    }
    std::vector<std::pair<int, int>> renamed;
    std::vector<Inst> copies;
    for (std::size_t i = 0; i < head.insts.size(); ++i) {
        Inst inst = head.insts[i];
        forEachUse(inst, [&](Value& value) {
            if (!value.isReg()) return;
            for (const auto& [from, to] : renamed)
                if (from == value.reg) value.reg = to;
        });
        if (inst.dst >= 0) {
            const int fresh = f.newReg(f.regKinds[static_cast<std::size_t>(inst.dst)]);
            renamed.emplace_back(inst.dst, fresh);
            inst.dst = fresh;
        }
        copies.push_back(inst);
    }
    Inst& last = copies.back();
    last.target = branch.target == body ? body : exit;
    last.other = branch.other == body ? body : exit;
    tail.insts.pop_back();
    for (auto& inst : copies) tail.insts.push_back(inst);
    return true;
}
}

void rotateLoops(Function& function) {
    const LoopInfo info = analyzeLoops(function);
    std::vector<bool> touched(function.blocks.size(), false);
    for (const auto& loop : info.loops) {
        bool clean = true;
        for (std::size_t b = 0; b < loop.body.size(); ++b)
            if (loop.body[b] && touched[b]) clean = false;
        if (!clean) continue;
        if (rotateOne(function, info, loop))
            for (std::size_t b = 0; b < loop.body.size(); ++b)
                if (loop.body[b]) touched[b] = true;
    }
}

void promoteLoopMemory(Function& function) {
    for (int round = 0; round < 8; ++round) {
        const LoopInfo info = analyzeLoops(function);
        bool changed = false;
        for (const auto& loop : info.loops)
            if (promoteOne(function, info, loop)) {
                changed = true;
                break;
            }
        if (!changed) return;
    }
}
}
