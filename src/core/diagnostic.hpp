#pragma once

#include <string>
#include <utility>
#include <vector>

namespace kith {
struct SourcePos {
    std::string file;
    int line = 1;
    int column = 1;
};

struct Diagnostic {
    SourcePos pos;
    std::string code;
    std::string message;
    std::string hint;
};

class Diagnostics {
public:
    void error(const SourcePos& pos, std::string code, std::string message,
               std::string hint = {}) {
        items.push_back({pos, std::move(code), std::move(message), std::move(hint)});
    }

    bool hasErrors() const { return !items.empty(); }
    const std::vector<Diagnostic>& all() const { return items; }

private:
    std::vector<Diagnostic> items;
};
}
