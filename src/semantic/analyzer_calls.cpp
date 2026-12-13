#include "analyzer.hpp"
#include "library.hpp"
#include "../frontend/ast_walk.hpp"
#include <algorithm>

namespace kith {
namespace {
bool isMethodCall(const Expr& call) {
    return !call.text.empty() && call.text[0] == '.' && !call.arguments.empty();
}

bool isMapCallName(const std::string& name) {
    return name == "map.has" || name == "map.get" || name == "map.remove" ||
        name == "map.keys" || name == "map.values";
}

ExprPtr nameOf(const Expr& source) {
    return cloneExpr(source);
}

ExprPtr indexOf(ExprPtr list, ExprPtr position, const SourcePos& pos) {
    auto index = std::make_unique<Expr>();
    index->kind = Expr::Kind::Index;
    index->pos = pos;
    index->left = std::move(list);
    index->right = std::move(position);
    return index;
}

std::string kindName(const Type& type) {
    switch (type.kind) {
        case ValueType::Integer: return "a whole number";
        case ValueType::Float: return "a decimal number";
        case ValueType::String: return "text";
        case ValueType::Array: return "a list";
        case ValueType::Map: return "a map";
        case ValueType::Struct: return "a " + type.structName;
        case ValueType::Pointer: return "an address";
        default: return "a value of unknown kind";
    }
}
}

Type Analyzer::methodOwner(const std::string& method) const {
    if (method == "push" || method == "pop" || method == "sort" || method == "reverse" ||
        method == "insert")
        return listType();
    Type found;
    for (const auto& [name, definition] : structsByName_) {
        if (!functionsByName_.count(name + "." + method)) continue;
        if (found == ValueType::Struct) return {};
        found = structType(name);
    }
    return found;
}

void Analyzer::prepareMethods(Program& program) {
    for (auto& function : program.functions) {
        if (function.owner.empty()) continue;
        StructDef* definition = findStruct(function.owner);
        if (!definition) continue;
        const std::string method = function.name.substr(function.owner.size() + 1);
        if (findFieldIndex(*definition, method) >= 0)
            diagnostics_.error(function.pos, "K128",
                "'" + method + "' is both a field and a method of '" + function.owner + "'.",
                "Give the method a different name, such as get_" + method + ".");
        if (function.parameterTypes.empty()) continue;
        function.parameterTypes[0] = structType(function.owner);
        const auto slot = function.slots.find(function.parameters[0]);
        if (slot != function.slots.end())
            function.slotTypes[static_cast<std::size_t>(slot->second)] = structType(function.owner);
    }
}

bool Analyzer::lowerSpecialCall(Function& function, Expr& call) {
    if ((call.text == "_kith.pair_first" || call.text == "_kith.pair_second") &&
        call.arguments.size() == 3) {
        const Type source = inferExpression(function, *call.arguments[0]);
        if (source != ValueType::Array && source != ValueType::Map) return false;
        const bool first = call.text == "_kith.pair_first";
        const SourcePos pos = call.pos;
        ExprPtr result;
        if (source == ValueType::Map) {
            ExprPtr key = indexOf(nameOf(*call.arguments[1]), nameOf(*call.arguments[2]), pos);
            result = first ? std::move(key) : indexOf(nameOf(*call.arguments[0]), std::move(key), pos);
        } else {
            result = first ? nameOf(*call.arguments[2])
                           : indexOf(nameOf(*call.arguments[1]), nameOf(*call.arguments[2]), pos);
        }
        call = std::move(*result);
        note(true);
        return true;
    }
    if (call.text == "fail" && call.arguments.size() == 1 && !functionsByName_.count("fail")) {
        const SourcePos pos = call.pos;
        auto message = std::make_unique<Expr>();
        message->kind = Expr::Kind::String;
        message->type = ValueType::String;
        message->pos = pos;
        message->stringParts.push_back({placeName(pos) + ": error: ", nullptr, pos});
        message->stringParts.push_back({"", std::move(call.arguments[0]), pos});
        message->stringParts.push_back({"\n", nullptr, pos});
        call.text = "_kith.fail";
        call.arguments.clear();
        call.arguments.push_back(std::move(message));
        note(true);
        return true;
    }
    if (call.text == "_kith.format" && call.arguments.size() == 4) {
        if (inferExpression(function, *call.arguments[0]) == ValueType::Unknown) return false;
        ExprPtr built = buildFormatCall(call);
        if (!built) return false;
        call = std::move(*built);
        note(true);
        return true;
    }
    return false;
}

void Analyzer::resolveCallTarget(Function& function, Expr& call) {
    const bool method = isMethodCall(call);
    if (!method && !(isMapCallName(call.text) && !call.arguments.empty())) return;
    Expr& receiver = *call.arguments[0];
    const std::string name = call.text.substr(method ? 1 : 4);
    if (method && receiver.kind == Expr::Kind::Name && !function.slots.count(receiver.text) &&
        findStruct(receiver.text)) {
        if (functionsByName_.count(receiver.text + "." + name)) {
            call.text = receiver.text + "." + name;
            call.arguments.erase(call.arguments.begin());
        }
        return;
    }
    const Type type = inferExpression(function, receiver);
    std::size_t arity = 0;
    std::string target;
    if (type == ValueType::Struct) {
        if (functionsByName_.count(type.structName + "." + name))
            target = type.structName + "." + name;
    } else if (type == ValueType::Array) {
        if (name == "join") target = "string.join";
        else if (isListMethod(name)) target = "array." + name;
    } else if (type == ValueType::String) {
        if (intrinsic("string." + name, arity)) target = "string." + name;
    } else if (type == ValueType::Map && method && isMapCallName("map." + name)) {
        target = "map." + name;
    }
    if (!target.empty() && target != call.text) {
        call.text = target;
        note(true);
    }
}

void Analyzer::fillArguments(Expr& call) {
    const std::vector<std::string>* names = nullptr;
    const std::vector<std::shared_ptr<Expr>>* defaults = nullptr;
    if (const auto found = functionsByName_.find(call.text); found != functionsByName_.end()) {
        names = &found->second->parameters;
        defaults = &found->second->defaults;
    } else if (const StructDef* definition = findStruct(call.text)) {
        names = &definition->fields;
        defaults = &definition->defaults;
    } else {
        return;
    }
    auto& arguments = call.arguments;
    const bool labeled = std::any_of(arguments.begin(), arguments.end(),
        [](const ExprPtr& argument) { return !argument->label.empty(); });
    const auto defaultAt = [&](std::size_t index) -> const Expr* {
        return index < defaults->size() ? (*defaults)[index].get() : nullptr;
    };
    const auto fresh = [&](std::size_t index) {
        ExprPtr value = cloneExpr(*defaultAt(index));
        value->pos = call.pos;
        return value;
    };
    if (!labeled) {
        if (arguments.size() >= names->size()) return;
        for (std::size_t i = arguments.size(); i < names->size(); ++i)
            if (!defaultAt(i)) return;
        for (std::size_t i = arguments.size(); i < names->size(); ++i)
            arguments.push_back(fresh(i));
        return;
    }

    std::vector<ExprPtr> placed(names->size());
    std::size_t next = 0;
    bool sawLabel = false;
    bool reported = false;
    for (auto& argument : arguments) {
        if (argument->label.empty()) {
            if (sawLabel) {
                diagnostics_.error(argument->pos, "K129",
                    "A value without a name cannot follow a named one in this call.",
                    "Put the values without names first, then the named ones.");
                reported = true;
                continue;
            }
            if (next >= placed.size()) {
                diagnostics_.error(argument->pos, "K129",
                    "'" + call.text + "' takes only " + std::to_string(names->size()) +
                        " value(s).",
                    "Remove the extra values.");
                reported = true;
                continue;
            }
            placed[next++] = std::move(argument);
            continue;
        }
        sawLabel = true;
        const std::string label = argument->label;
        const auto at = std::find(names->begin(), names->end(), label);
        if (at == names->end()) {
            reported = true;
            diagnostics_.error(argument->pos, "K129",
                "'" + call.text + "' has nothing named '" + label + "'.",
                "Use one of these names: " + [&] {
                    std::string list;
                    for (const auto& known : *names) list += (list.empty() ? "" : ", ") + known;
                    return list;
                }() + ".");
            continue;
        }
        const auto index = static_cast<std::size_t>(at - names->begin());
        if (placed[index]) {
            reported = true;
            diagnostics_.error(argument->pos, "K129",
                "'" + label + "' is given more than once in this call.",
                "Give every value only once.");
            continue;
        }
        argument->label.clear();
        placed[index] = std::move(argument);
    }
    for (std::size_t i = 0; i < placed.size(); ++i) {
        if (placed[i]) continue;
        if (defaultAt(i)) {
            placed[i] = fresh(i);
            continue;
        }
        if (!reported)
            diagnostics_.error(call.pos, "K129",
                "'" + call.text + "' needs a value for '" + (*names)[i] + "'.",
                "Pass it in order or by name, such as " + (*names)[i] + " = value.");
        reported = true;
        auto blank = std::make_unique<Expr>();
        blank->kind = Expr::Kind::Integer;
        blank->type = ValueType::Integer;
        blank->pos = call.pos;
        placed[i] = std::move(blank);
    }
    arguments = std::move(placed);
}

bool Analyzer::checkLibraryCall(Function& function, const Expr& call, const Names& initialized) {
    const auto checkArguments = [&] {
        for (const auto& argument : call.arguments)
            checkExpression(function, *argument, initialized);
    };
    for (const auto& argument : call.arguments)
        if (!argument->label.empty()) {
            diagnostics_.error(argument->pos, "K129",
                "'" + call.text + "' does not take values by name.",
                "Only functions and structs you write take values by name; pass this one "
                "in order.");
            break;
        }
    if (isMethodCall(call)) {
        const Expr& receiver = *call.arguments[0];
        const bool unknownName = receiver.kind == Expr::Kind::Name &&
            !function.slots.count(receiver.text);
        if (!unknownName) {
            const std::string method = call.text.substr(1);
            std::string hint = "Check the spelling of the method.";
            if (receiver.type == ValueType::Struct)
                hint = "Add func " + method + "() inside struct " + receiver.type.structName +
                    ", or check the spelling.";
            else if (receiver.type == ValueType::Array)
                hint = "Lists have push, pop, concat, slice, sort, reverse, find, has, insert "
                    "and join.";
            else if (receiver.type == ValueType::String)
                hint = "Text has the string functions as methods, such as name.upper() or "
                    "line.split(\",\").";
            diagnostics_.error(call.pos, "K272",
                kindName(receiver.type) + " has no method '" + method + "'.", hint);
        }
        checkArguments();
        return true;
    }
    if (call.text == "_kith.format") {
        const Type& type = call.arguments[0]->type;
        std::string message = "This value cannot be formatted this way.";
        std::string hint = "Use .2 or % with numbers, x, X, b or o with whole numbers, and only "
            "a width, alignment or .N with text.";
        if (isNumber(type.kind) && call.arguments[2]->integer > 18) {
            message = "A number can show at most 18 decimals.";
            hint = "Write .2 for two decimals, or any number of decimals up to .18.";
        } else if (type == ValueType::Float) {
            message = "A decimal number cannot be shown as hex, binary, octal or whole digits.";
            hint = "Convert it first, for example {int(value):x}.";
        } else if (type == ValueType::String) {
            message = "Text cannot take a number format.";
            hint = "Text takes a width, alignment or .N to cut it, such as {name:<10} or "
                "{name:.5}.";
        } else if (isContainer(type)) {
            message = "A list, map or struct cannot be formatted.";
            hint = "Format each value on its own.";
        }
        diagnostics_.error(call.pos, "K273", message, hint);
        checkArguments();
        return true;
    }
    if (call.text == "_kith.pair_first" || call.text == "_kith.pair_second") {
        if (call.text == "_kith.pair_first")
            diagnostics_.error(call.pos, "K249", "for a, b in needs a list or a map.",
                "Write for i, item in list or for key, value in map.");
        checkArguments();
        return true;
    }
    const bool popAt = call.text == "array.pop" && call.arguments.size() == 2;
    if (!isListHelper(call.text) && !popAt) return false;
    std::size_t want = 0;
    intrinsic(call.text, want);
    if (popAt) want = 2;
    const auto& arguments = call.arguments;
    const std::string usage = call.text == "array.insert" ? "array.insert(list, position, value)"
        : call.text == "array.find" || call.text == "array.has" ? call.text + "(list, value)"
        : popAt ? "array.pop(list, position)" : call.text + "(list)";
    if (arguments.size() != want) {
        diagnostics_.error(call.pos, "K235",
            call.text + " expects " + std::to_string(want) + " argument(s).",
            "Write " + usage + ".");
    } else if (arguments[0]->type != ValueType::Unknown && arguments[0]->type != ValueType::Array) {
        diagnostics_.error(call.pos, "K235", call.text + " expects a list as its first argument.",
            "Write " + usage + ".");
    } else if ((popAt || call.text == "array.insert") && arguments[1]->type != ValueType::Unknown &&
               arguments[1]->type != ValueType::Integer) {
        diagnostics_.error(arguments[1]->pos, "K235", "A list position must be a whole number.",
            "Write " + usage + ".");
    } else if (call.text != "array.reverse" && call.text != "array.insert" && !popAt) {
        const ValueType item = arguments[0]->type.elementType().kind;
        if (item != ValueType::Unknown && item != ValueType::Integer &&
            item != ValueType::Float && item != ValueType::String)
            diagnostics_.error(call.pos, "K235",
                call.text + " works on lists of numbers or text.",
                call.text == "array.sort"
                    ? "Sort a list of numbers or text, for example a list of names or ages."
                    : "Look through the list with a for loop and compare the parts you need.");
    }
    checkListCall(call);
    checkArguments();
    return true;
}
}
