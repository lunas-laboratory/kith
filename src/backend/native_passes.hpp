#pragma once

#include "native_ir.hpp"

namespace kith::native {
template <typename Visit>
void forEachUse(Inst& inst, Visit&& visit) {
    visit(inst.a);
    visit(inst.b);
    visit(inst.c);
    visit(inst.memory.base);
    visit(inst.memory.index);
    visit(inst.callee);
    for (auto& arg : inst.args) visit(arg);
    for (auto& entry : inst.incoming) visit(entry.second);
}

template <typename Visit>
void forEachUse(const Inst& inst, Visit&& visit) {
    forEachUse(const_cast<Inst&>(inst), [&](Value& value) { visit(static_cast<const Value&>(value)); });
}

inline std::vector<int> successors(const Block& block) {
    if (block.insts.empty()) return {};
    const Inst& last = block.insts.back();
    if (last.op == Op::Jump) return {last.target};
    if (last.op == Op::Branch || last.op == Op::CompareBranch) return {last.target, last.other};
    return {};
}

std::vector<int> reversePostorder(const Function& function);
std::vector<int> dominators(const Function& function, const std::vector<int>& order);
void hoistLoopInvariants(Function& function);
void promoteLoopMemory(Function& function);
void rotateLoops(Function& function);
void inlineCalls(Module& module);
}
