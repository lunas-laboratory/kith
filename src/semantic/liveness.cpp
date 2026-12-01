#include "liveness.hpp"
#include "../frontend/ast_walk.hpp"

namespace kith {
namespace {
void addUses(const Expr& expression, NameSet& names) {
    if (expression.kind == Expr::Kind::Name) names.insert(expression.text);
    if (expression.left) addUses(*expression.left, names);
    if (expression.right) addUses(*expression.right, names);
    const bool keeps = expression.kind == Expr::Kind::Call && expression.text == "_kith.keep";
    for (std::size_t i = keeps ? 1 : 0; i < expression.arguments.size(); ++i)
        addUses(*expression.arguments[i], names);
    for (const auto& part : expression.stringParts)
        if (part.expression) addUses(*part.expression, names);
}

void add(NameSet& names, const NameSet& others) {
    names.insert(others.begin(), others.end());
}

class LivenessScan {
public:
    Liveness run(const Function& function) {
        list(function.body, {}, {}, {});
        return std::move(result_);
    }

private:
    NameSet list(const std::vector<StmtPtr>& statements, NameSet live, const NameSet& atBreak,
                 const NameSet& atContinue) {
        for (auto it = statements.rbegin(); it != statements.rend(); ++it)
            live = statement(**it, live, atBreak, atContinue);
        return live;
    }

    NameSet loop(const Stmt& statement, NameSet head) {
        while (true) {
            const NameSet next = statement.step ? this->statement(*statement.step, head, {}, {})
                                                : head;
            NameSet wider = head;
            add(wider, list(statement.body, next, result_.after[&statement], next));
            if (wider == head) return head;
            head = std::move(wider);
        }
    }

    NameSet statement(const Stmt& statement, const NameSet& after, const NameSet& atBreak,
                      const NameSet& atContinue) {
        result_.after[&statement] = after;
        NameSet live = after;
        switch (statement.kind) {
            case Stmt::Kind::Assign:
                if (isPlainAssign(statement)) live.erase(statement.name);
                break;
            case Stmt::Kind::Return:
                live.clear();
                break;
            case Stmt::Kind::Break:
                live = atBreak;
                break;
            case Stmt::Kind::Continue:
                live = atContinue;
                break;
            case Stmt::Kind::Block:
                live = list(statement.body, after, atBreak, atContinue);
                break;
            case Stmt::Kind::If:
                live = list(statement.elseBody, after, atBreak, atContinue);
                for (const auto& branch : statement.branches)
                    add(live, list(branch.body, after, atBreak, atContinue));
                break;
            case Stmt::Kind::While:
            case Stmt::Kind::Repeat:
            case Stmt::Kind::For:
                if (statement.expression) addUses(*statement.expression, live);
                live = loop(statement, live);
                break;
            case Stmt::Kind::Expression:
                break;
        }
        if (statement.target) addUses(*statement.target, live);
        if (statement.expression) addUses(*statement.expression, live);
        for (const auto& branch : statement.branches) addUses(*branch.condition, live);
        result_.during[&statement] = live;
        if (statement.initializer)
            live = this->statement(*statement.initializer, live, {}, {});
        return live;
    }

    Liveness result_;
};
}

Liveness findLiveness(const Function& function) {
    return LivenessScan().run(function);
}
}
