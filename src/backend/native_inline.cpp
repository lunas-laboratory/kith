#include "native_passes.hpp"
#include <algorithm>
#include <unordered_map>

namespace kith::native {
namespace {
constexpr std::size_t kSmallCallee = 20;
constexpr std::size_t kLargestCaller = 6000;

std::size_t size(const Function& function) {
    std::size_t total = 0;
    for (const auto& block : function.blocks) total += block.insts.size();
    return total;
}

bool usesFrame(const Function& function) {
    for (const auto& block : function.blocks)
        for (const auto& inst : block.insts)
            if (inst.op == Op::Frame) return true;
    return false;
}

bool returns(const Function& function) {
    for (const auto& block : function.blocks)
        for (const auto& inst : block.insts)
            if (inst.op == Op::Ret) return true;
    return false;
}

class Inliner {
public:
    explicit Inliner(Module& module) : module_(module) {
        for (std::size_t i = 0; i < module_.functions.size(); ++i)
            bySymbol_[module_.symbol(module_.functions[i].name)] = static_cast<int>(i);
    }

    void run() {
        std::vector<bool> called(module_.functions.size(), false);
        for (const auto& function : module_.functions)
            for (const auto& block : function.blocks)
                for (const auto& inst : block.insts) {
                    const int target = callee(inst);
                    if (target >= 0) called[static_cast<std::size_t>(target)] = true;
                }
        for (std::size_t i = 0; i < module_.functions.size(); ++i)
            if (called[i]) cleanFunction(module_.functions[i]);
        findCycles();
        state_.assign(module_.functions.size(), 0);
        for (std::size_t i = 0; i < module_.functions.size(); ++i) visit(static_cast<int>(i));
    }

private:
    int callee(const Inst& inst) const {
        if (inst.op != Op::Call || !inst.callee.isSymbol() || inst.callee.number != 0 || inst.variadic)
            return -1;
        const auto found = bySymbol_.find(inst.callee.symbol);
        return found == bySymbol_.end() ? -1 : found->second;
    }

    void findCycles() {
        const std::size_t count = module_.functions.size();
        index_.assign(count, -1);
        low_.assign(count, 0);
        onStack_.assign(count, false);
        component_.assign(count, -1);
        cyclic_.assign(count, false);
        for (std::size_t i = 0; i < count; ++i)
            if (index_[i] < 0) connect(static_cast<int>(i));
    }

    void connect(int function) {
        index_[static_cast<std::size_t>(function)] = low_[static_cast<std::size_t>(function)] = counter_++;
        stack_.push_back(function);
        onStack_[static_cast<std::size_t>(function)] = true;
        for (const auto& block : module_.functions[static_cast<std::size_t>(function)].blocks)
            for (const auto& inst : block.insts) {
                const int target = callee(inst);
                if (target < 0) continue;
                if (target == function) cyclic_[static_cast<std::size_t>(function)] = true;
                if (index_[static_cast<std::size_t>(target)] < 0) {
                    connect(target);
                    low_[static_cast<std::size_t>(function)] = std::min(
                        low_[static_cast<std::size_t>(function)], low_[static_cast<std::size_t>(target)]);
                } else if (onStack_[static_cast<std::size_t>(target)]) {
                    low_[static_cast<std::size_t>(function)] = std::min(
                        low_[static_cast<std::size_t>(function)], index_[static_cast<std::size_t>(target)]);
                }
            }
        if (low_[static_cast<std::size_t>(function)] != index_[static_cast<std::size_t>(function)]) return;
        std::vector<int> members;
        while (true) {
            const int member = stack_.back();
            stack_.pop_back();
            onStack_[static_cast<std::size_t>(member)] = false;
            component_[static_cast<std::size_t>(member)] = function;
            members.push_back(member);
            if (member == function) break;
        }
        if (members.size() > 1)
            for (const int member : members) cyclic_[static_cast<std::size_t>(member)] = true;
    }

    void visit(int function) {
        if (state_[static_cast<std::size_t>(function)] != 0) return;
        state_[static_cast<std::size_t>(function)] = 1;
        for (const auto& block : module_.functions[static_cast<std::size_t>(function)].blocks)
            for (const auto& inst : block.insts) {
                const int target = callee(inst);
                if (target >= 0) visit(target);
            }
        inlineInto(module_.functions[static_cast<std::size_t>(function)], function);
        state_[static_cast<std::size_t>(function)] = 2;
    }

    bool fits(const Function& caller, int callerIndex, int target) const {
        const Function& function = module_.functions[static_cast<std::size_t>(target)];
        if (target == callerIndex || cyclic_[static_cast<std::size_t>(target)]) return false;
        if (component_[static_cast<std::size_t>(target)] == component_[static_cast<std::size_t>(callerIndex)])
            return false;
        if (usesFrame(function) || function.blocks.empty() || !returns(function)) return false;
        return size(function) <= kSmallCallee && size(caller) + size(function) <= kLargestCaller;
    }

    void inlineInto(Function& caller, int callerIndex) {
        for (std::size_t b = 0; b < caller.blocks.size(); ++b) {
            for (std::size_t i = 0; i < caller.blocks[b].insts.size(); ++i) {
                const Inst& inst = caller.blocks[b].insts[i];
                const int target = callee(inst);
                if (target < 0 || !fits(caller, callerIndex, target)) continue;
                const Function& function = module_.functions[static_cast<std::size_t>(target)];
                if (inst.args.size() != function.params.size()) continue;
                expand(caller, static_cast<int>(b), i, function);
                break;
            }
        }
    }

    static void expand(Function& caller, int blockIndex, std::size_t at, const Function& callee) {
        const Inst call = caller.blocks[static_cast<std::size_t>(blockIndex)].insts[at];
        const int tail = static_cast<int>(caller.blocks.size());
        caller.blocks.push_back(Block{caller.blocks[static_cast<std::size_t>(blockIndex)].name + ".after", {}});
        Block& head = caller.blocks[static_cast<std::size_t>(blockIndex)];
        Block& rest = caller.blocks[static_cast<std::size_t>(tail)];
        rest.insts.assign(head.insts.begin() + static_cast<std::ptrdiff_t>(at) + 1, head.insts.end());
        head.insts.resize(at);
        for (const int next : successors(rest))
            for (auto& inst : caller.blocks[static_cast<std::size_t>(next)].insts) {
                if (inst.op != Op::Phi) break;
                for (auto& entry : inst.incoming)
                    if (entry.first == blockIndex) entry.first = tail;
            }

        std::vector<Value> names(callee.regKinds.size());
        std::vector<bool> named(callee.regKinds.size(), false);
        for (std::size_t k = 0; k < callee.params.size(); ++k) {
            names[static_cast<std::size_t>(callee.params[k])] = call.args[k];
            named[static_cast<std::size_t>(callee.params[k])] = true;
        }
        const auto rename = [&](Value& value) {
            if (!value.isReg()) return;
            const auto reg = static_cast<std::size_t>(value.reg);
            if (!named[reg]) {
                names[reg] = Value::ofReg(caller.newReg(callee.regKinds[reg]));
                named[reg] = true;
            }
            value = names[reg];
        };

        const int base = static_cast<int>(caller.blocks.size());
        std::vector<std::pair<int, Value>> results;
        for (std::size_t j = 0; j < callee.blocks.size(); ++j) {
            Block copy{callee.blocks[j].name + ".inline", {}};
            copy.insts.reserve(callee.blocks[j].insts.size());
            for (Inst inst : callee.blocks[j].insts) {
                if (inst.dst >= 0) {
                    Value defined = Value::ofReg(inst.dst);
                    rename(defined);
                    inst.dst = defined.reg;
                }
                forEachUse(inst, rename);
                if (inst.target >= 0) inst.target += base;
                if (inst.other >= 0) inst.other += base;
                for (auto& entry : inst.incoming) entry.first += base;
                if (inst.op == Op::Ret) {
                    if (call.dst >= 0 && !inst.a.isNone())
                        results.emplace_back(base + static_cast<int>(j), inst.a);
                    Inst jump;
                    jump.op = Op::Jump;
                    jump.target = tail;
                    inst = jump;
                }
                copy.insts.push_back(std::move(inst));
            }
            caller.blocks.push_back(std::move(copy));
        }

        Inst enter;
        enter.op = Op::Jump;
        enter.target = base;
        caller.blocks[static_cast<std::size_t>(blockIndex)].insts.push_back(enter);

        if (call.dst < 0) return;
        Inst phi;
        phi.op = Op::Phi;
        phi.kind = call.kind;
        phi.dst = call.dst;
        phi.incoming = std::move(results);
        auto& insts = caller.blocks[static_cast<std::size_t>(tail)].insts;
        insts.insert(insts.begin(), std::move(phi));
    }

    Module& module_;
    std::unordered_map<int, int> bySymbol_;
    std::vector<int> state_;
    std::vector<int> index_;
    std::vector<int> low_;
    std::vector<bool> onStack_;
    std::vector<int> component_;
    std::vector<bool> cyclic_;
    std::vector<int> stack_;
    int counter_ = 0;
};
}

void inlineCalls(Module& module) {
    Inliner(module).run();
}
}
