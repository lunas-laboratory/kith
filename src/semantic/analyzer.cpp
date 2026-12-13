#include "analyzer.hpp"
#include <algorithm>

namespace kith {
bool Analyzer::analyze(Program& program) {
    program_ = &program;
    functionArities_.clear();
    functionsByName_.clear();
    structsByName_.clear();
    processModuleActive_ = program.modules.count("process") != 0;
    drawModuleActive_ = program.modules.count("draw") != 0;
    bool hasMain = false;

    for (auto& definition : program.structs) {
        if (structsByName_.count(definition.name)) {
            diagnostics_.error(definition.pos, "K242",
                "Struct '" + definition.name + "' is declared more than once.",
                "Give every struct a unique name.");
        } else {
            structsByName_[definition.name] = &definition;
        }
        definition.fieldTypes.assign(definition.fields.size(), Type());
        Names seenFields;
        for (const auto& field : definition.fields) {
            if (!seenFields.insert(field).second)
                diagnostics_.error(definition.pos, "K240",
                    "Field '" + field + "' is repeated in struct '" + definition.name + "'.",
                    "Use a distinct name for every field.");
        }
    }

    for (auto& function : program.functions) {
        if (structsByName_.count(function.name)) {
            diagnostics_.error(function.pos, "K241",
                "Function '" + function.name + "' collides with a struct of the same name.",
                "Rename the function or the struct.");
        }
        if (functionArities_.count(function.name)) {
            diagnostics_.error(function.pos, "K201", "Function '" + function.name + "' is declared more than once.",
                               "Give every function a unique name.");
        } else {
            functionArities_[function.name] = function.parameters.size();
            functionsByName_[function.name] = &function;
        }
        hasMain = hasMain || function.name == "main";
        if (function.parameters.size() > 32)
            diagnostics_.error(function.pos, "K202", "A function can have at most 32 parameters.",
                               "Split the function or pass a struct instead of a long parameter list.");
    }
    if (!hasMain)
        diagnostics_.error(SourcePos{"", 1, 1}, "K203", "The program has no main function.",
                           "Add func main() { output.line(\"Hello, Kith!\") } as the entry point.");

    for (auto& function : program.functions) collectSlots(function);
    prepareMethods(program);
    resolveGlobals(program);
    inferTypes(program);
    computeGlobalNeeds(program);

    for (auto& function : program.functions) {
        Names initialized;
        Names fixedNames;
        for (const auto& parameter : function.parameters) initialized.insert(parameter);
        checkStatements(function, function.body, initialized, fixedNames);
        checkImplicitReturn(function);
    }
    return !diagnostics_.hasErrors();
}

void Analyzer::addSlot(Function& function, const std::string& name, const SourcePos&) {
    if (function.slots.find(name) != function.slots.end()) return;
    const int slot = static_cast<int>(function.slotNames.size());
    function.slots.emplace(name, slot);
    function.slotNames.push_back(name);
}

void Analyzer::collectSlots(Function& function) {
    function.slots.clear();
    function.slotNames.clear();
    for (const auto& parameter : function.parameters) addSlot(function, parameter, function.pos);
    collectStatements(function, function.body);
    function.slotTypes.assign(function.slotNames.size(), Type());
    function.slotGlobal.assign(function.slotNames.size(), false);
    function.parameterTypes.assign(function.parameters.size(), Type());

    Names seen;
    for (const auto& parameter : function.parameters) {
        if (!seen.insert(parameter).second)
            diagnostics_.error(function.pos, "K204", "Parameter '" + parameter + "' is repeated.",
                               "Use a distinct name for every parameter.");
    }
}

void Analyzer::collectStatements(Function& function, const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) {
        if (statement->kind == Stmt::Kind::Assign && statement->target == nullptr &&
            !statement->name.empty())
            addSlot(function, statement->name, statement->pos);
        if (statement->initializer && statement->initializer->kind == Stmt::Kind::Assign &&
            statement->initializer->target == nullptr && !statement->initializer->name.empty())
            addSlot(function, statement->initializer->name, statement->initializer->pos);
        if (statement->step && statement->step->kind == Stmt::Kind::Assign &&
            statement->step->target == nullptr && !statement->step->name.empty())
            addSlot(function, statement->step->name, statement->step->pos);
        for (const auto& branch : statement->branches)
            collectStatements(function, branch.body);
        collectStatements(function, statement->elseBody);
        collectStatements(function, statement->body);
    }
    function.slotTypes.resize(function.slotNames.size());
}

namespace {
bool isBitwiseOperator(const std::string& op) {
    return op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>" || op == ">>>";
}

bool bitwiseOperand(ValueType type) {
    return type == ValueType::Unknown || type == ValueType::Integer || type == ValueType::Pointer;
}
}

Type Analyzer::readable(const Type& type) const {
    return guess_ == Guess::Numbers && type.kind == ValueType::Unknown
        ? Type(ValueType::Integer) : type;
}

Type Analyzer::makeList(Expr& expression, const Type& element) {
    if (expression.type.kind != ValueType::Array || !expression.type.element)
        expression.type = listType();
    note(learnCell(expression.type.element, element));
    return expression.type;
}

void Analyzer::setSlotType(Function& function, int slot, const Type& type) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotTypes.size()) return;
    note(learnType(function.slotTypes[static_cast<std::size_t>(slot)], type));
}

void Analyzer::setStructFieldType(StructDef& definition, std::size_t field, const Type& type) {
    if (field < definition.fieldTypes.size()) note(learnType(definition.fieldTypes[field], type));
}

bool Analyzer::isArrayOperation(const Expr& expression) const {
    if (expression.text != "read" && expression.text != "write" && expression.text != "array")
        return false;
    if (expression.text == "array") return true;
    if (expression.arguments.empty()) return false;
    return expression.arguments.front()->type == ValueType::Array;
}

bool Analyzer::isStructConstructor(const std::string& name) const {
    return structsByName_.count(name) != 0;
}

StructDef* Analyzer::findStruct(const std::string& name) {
    const auto found = structsByName_.find(name);
    return found == structsByName_.end() ? nullptr : found->second;
}

const StructDef* Analyzer::findStruct(const std::string& name) const {
    const auto found = structsByName_.find(name);
    return found == structsByName_.end() ? nullptr : found->second;
}

Type Analyzer::structWithField(const std::string& field) const {
    Type found;
    for (const auto& [name, definition] : structsByName_) {
        if (findFieldIndex(*definition, field) < 0) continue;
        if (found == ValueType::Struct) return {};
        found = structType(name);
    }
    return found;
}

int Analyzer::findFieldIndex(const StructDef& definition, const std::string& field) const {
    for (std::size_t i = 0; i < definition.fields.size(); ++i)
        if (definition.fields[i] == field) return static_cast<int>(i);
    return -1;
}

void Analyzer::setReturnType(Function& function, const Type& type) {
    if (function.name != "main") note(learnType(function.returnType, type));
}

bool Analyzer::intrinsic(const std::string& name, std::size_t& arity) const {
    if (name == "array") {
        arity = 1;
        return true;
    }
    if (name == "array.push" || name == "array.concat") {
        arity = 2;
        return true;
    }
    if (name == "array.pop" || name == "array.sort" || name == "array.reverse") {
        arity = 1;
        return true;
    }
    if (name == "array.find" || name == "array.has") {
        arity = 2;
        return true;
    }
    if (name == "array.insert") {
        arity = 3;
        return true;
    }
    if (name == "_kith.syscall") {
        arity = 7;
        return true;
    }
    if (name == "_kith.table" || name == "_kith.attempting" || name == "_kith.why") {
        arity = 0;
        return true;
    }
    if (name == "_kith.release" || name == "_kith.copy") {
        arity = 1;
        return true;
    }
    if (name == "int" || name == "float" || name == "_kith.bits" || name == "_kith.bits32" ||
        name == "_kith.view" || name == "_kith.fresh" ||
        name == "_kith.value" || name == "_kith.value32") {
        arity = 1;
        return true;
    }
    if (name == "compiler.black_box") {
        arity = 1;
        return true;
    }
    if (name == "time.start") {
        arity = 1;
        return true;
    }
    if (name == "time.stop" || name == "process.current_id" || name == "sys.args_count" ||
        name == "time.now" || name == "sys.hostname") {
        arity = 0;
        return true;
    }
    if (name == "sys.exec" || name == "os.run" || name == "os.output" || name == "_kith.fail" || name == "net.resolve" ||
        name == "net.recv" || name == "net.close" || name == "net.listen" ||
        name == "net.accept" || name == "sys.open") {
        arity = 1;
        return true;
    }
    if (name == "sys.int" || name == "arg" || name == "net.open" || name == "net.ports") {
        arity = 2;
        return true;
    }
    if (name == "net.connect" || name == "net.send" || name == "net.reply") {
        arity = 2;
        return true;
    }
    if (name == "time.nanos") {
        arity = 0;
        return true;
    }
    if (name == "time.micros" || name == "time.ticks" || name == "time.frequency" ||
        name == "sys.cpu" || name == "sys.uptime" || name == "time.date" ||
        name == "time.clock") {
        arity = 0;
        return true;
    }
    if (name == "output.line" || name == "output.write" || name == "output.error" ||
        name == "sleep" ||
        name == "memory.alloc" || name == "memory.allocate" || name == "memory.free" ||
        name == "memory.read" || name == "memory.read8" || name == "memory.read64" ||
        name == "memory.read_string" || name == "memory.info" || name == "sys.exit") {
        arity = 1;
        return true;
    }
    if (name == "memory.write" || name == "memory.write8" || name == "memory.write64" ||
        name == "memory.resize" || name == "memory.write_string") {
        arity = 2;
        return true;
    }
    if (name == "memory.clear") {
        arity = 2;
        return true;
    }
    if (name == "memory.copy" || name == "memory.compare" || name == "memory.fill") {
        arity = 3;
        return true;
    }
    if (name == "memory.protect") {
        arity = 3;
        return true;
    }
    if (name == "file.read" || name == "file.exists" || name == "file.remove" ||
        name == "file.list" || name == "file.size" || name == "file.isdir" ||
        name == "file.lines" || name == "env.get") {
        arity = 1;
        return true;
    }
    if (name == "memory.find") {
        arity = 4;
        return true;
    }
    if (name == "rand.int" || name == "file.rename" || name == "env.set" ||
        name == "file.copy") {
        arity = 2;
        return true;
    }
    if (name == "file.write" || name == "file.append") {
        arity = 2;
        return true;
    }
    if (name == "rand.float") {
        arity = 0;
        return true;
    }
    if (name == "input.line") {
        arity = 0;
        return true;
    }
    if (name == "string.length" || name == "string.parse_int" ||
        name == "string.trim" || name == "string.upper" ||
        name == "string.lower" || name == "string.chars" ||
        name == "string.encode64" || name == "string.decode64" ||
        name == "string.encode_hex" || name == "string.decode_hex" ||
        name == "string.lines" || name == "string.hash") {
        arity = 1;
        return true;
    }
    if (name == "string.from_int" || name == "string.from_float") {
        arity = 1;
        return true;
    }
    if (name == "string.parse_float") {
        arity = 1;
        return true;
    }
    if (name == "string.compare" || name == "string.concat" ||
        name == "string.split" || name == "string.join" ||
        name == "string.has" || name == "string.repeat" ||
        name == "string.starts_with" || name == "string.ends_with" ||
        name == "string.find") {
        arity = 2;
        return true;
    }
    if (name == "array.slice") {
        arity = 3;
        return true;
    }
    if (name == "string.replace") {
        arity = 3;
        return true;
    }
    if (name == "string.slice") {
        arity = 3;
        return true;
    }
    if (name == "math.pi" || name == "math.tau" || name == "math.e") {
        arity = 0;
        return true;
    }
    if (name == "math.abs" || name == "math.sign" || name == "math.sqrt" ||
        name == "math.floor" || name == "math.ceil" || name == "math.round" ||
        name == "math.trunc" || name == "math.fract" || name == "math.sin" ||
        name == "math.cos" || name == "math.tan" || name == "math.asin" ||
        name == "math.acos" || name == "math.atan" || name == "math.log" ||
        name == "math.log2" || name == "math.log10" || name == "math.exp" ||
        name == "math.to_degrees" || name == "math.to_radians") {
        arity = 1;
        return true;
    }
    if (name == "math.min" || name == "math.max" || name == "math.atan2" ||
        name == "math.pow" || name == "math.hypot" || name == "math.copy_sign") {
        arity = 2;
        return true;
    }
    if (name == "math.clamp" || name == "math.lerp") {
        arity = 3;
        return true;
    }
    return false;
}

BuiltinInfo Analyzer::resolveProcess(const std::string& name) const {
    const bool userDeclared = functionsByName_.count(name) != 0;
    return lookupProcessBuiltin(name, processModuleActive_, userDeclared);
}

BuiltinInfo Analyzer::resolveDraw(const std::string& name, std::size_t arity) const {
    const bool userDeclared = functionsByName_.count(name) != 0;
    BuiltinInfo info = lookupDrawBuiltin(name, drawModuleActive_, userDeclared);
    if (info.op == BuiltinOp::None) return info;
    if (info.op == BuiltinOp::ColorRgb || name == "color" || name == "draw.color") {
        info = refineColorBuiltin(arity);
        if (info.op == BuiltinOp::None) return info;
    }
    return info;
}

Type Analyzer::inferExpression(Function& function, Expr& expression) {
    switch (expression.kind) {
        case Expr::Kind::Integer:
            expression.type = ValueType::Integer;
            return expression.type;
        case Expr::Kind::Float:
            expression.type = ValueType::Float;
            return expression.type;
        case Expr::Kind::String:
            for (auto& part : expression.stringParts)
                if (part.expression) inferExpression(function, *part.expression);
            expression.type = ValueType::String;
            return expression.type;
        case Expr::Kind::Name: {
            if (expression.text == "read" || expression.text == "write" ||
                expression.text == "execute" || expression.text == "noaccess")
                return expression.type = ValueType::Integer;
            const auto found = function.slots.find(expression.text);
            if (found == function.slots.end()) {
                expression.type = ValueType::Unknown;
                return expression.type;
            }
            return expression.type = function.slotTypes[static_cast<std::size_t>(found->second)];
        }
        case Expr::Kind::ArrayLiteral:
            makeList(expression, {});
            for (auto& item : expression.arguments)
                makeList(expression, inferExpression(function, *item));
            for (auto& item : expression.arguments)
                guessFromUse(function, *item, expression.type.elementType());
            return expression.type;
        case Expr::Kind::Member: {
            inferExpression(function, *expression.left);
            expression.fieldIndex = -1;
            if (expression.text == "length") {
                if (guess_ == Guess::Lengths)
                    guessFromUse(function, *expression.left, listType());
                expression.type = ValueType::Integer;
                return expression.type;
            }
            guessFromUse(function, *expression.left, structWithField(expression.text));
            if (expression.left->type == ValueType::Struct) {
                if (const StructDef* definition = findStruct(expression.left->type.structName)) {
                    expression.fieldIndex = findFieldIndex(*definition, expression.text);
                    if (expression.fieldIndex >= 0) {
                        return expression.type = readable(
                            definition->fieldTypes[static_cast<std::size_t>(expression.fieldIndex)]);
                    }
                }
            }
            expression.type = ValueType::Unknown;
            return expression.type;
        }
        case Expr::Kind::Index: {
            inferExpression(function, *expression.left);
            inferExpression(function, *expression.right);
            guessFromUse(function, *expression.left, indexedType(expression));
            if (expression.left->type == ValueType::Map)
                learnKey(expression.left->type, expression.right->type);
            if (expression.left->type == ValueType::Array || expression.left->type == ValueType::Map)
                return expression.type = readable(expression.left->type.elementType());
            if (expression.left->type == ValueType::String)
                return expression.type = ValueType::String;
            return expression.type = ValueType::Unknown;
        }
        case Expr::Kind::Unary: {
            const auto operand = inferExpression(function, *expression.left);
            expression.type = expression.text == "!" || expression.text == "~"
                ? ValueType::Integer
                : (operand == ValueType::Unknown ? ValueType::Integer : operand.kind);
            return expression.type;
        }
        case Expr::Kind::Binary: {
            const auto left = inferExpression(function, *expression.left);
            const auto right = inferExpression(function, *expression.right);
            const bool comparison = expression.text == "==" || expression.text == "!=" ||
                expression.text == "<" || expression.text == "<=" ||
                expression.text == ">" || expression.text == ">=";
            if (expression.text == "&&" || expression.text == "||" || comparison ||
                isBitwiseOperator(expression.text))
                expression.type = ValueType::Integer;
            else if (left == ValueType::Float || right == ValueType::Float)
                expression.type = ValueType::Float;
            else if (left == ValueType::String || right == ValueType::String)
                expression.type = ValueType::Unknown;
            else if (left == ValueType::Pointer && right == ValueType::Integer &&
                     (expression.text == "+" || expression.text == "-"))
                expression.type = ValueType::Pointer;
            else expression.type = ValueType::Integer;
            return expression.type;
        }
        case Expr::Kind::Call: {
            if (lowerSpecialCall(function, expression)) return inferExpression(function, expression);
            resolveCallTarget(function, expression);
            fillArguments(expression);
            std::vector<Type> arguments;
            arguments.reserve(expression.arguments.size());
            for (auto& argument : expression.arguments)
                arguments.push_back(inferExpression(function, *argument));
            guessArguments(function, expression);

            if (inferMapCall(expression)) return expression.type;
            if (expression.text == "_kith.format" || expression.text == "_kith.fresh" ||
                expression.text == "_kith.why")
                return expression.type = ValueType::String;
            if (expression.text == "_kith.attempting") return expression.type = ValueType::Integer;
            if (expression.text == "_kith.pair_first" || expression.text == "_kith.pair_second" ||
                (!expression.text.empty() && expression.text[0] == '.'))
                return expression.type = ValueType::Unknown;
            if (expression.text == "_kith.value" || expression.text == "_kith.value32")
                return expression.type = ValueType::Float;
            if (expression.text == "_kith.release" || expression.text == "_kith.copy" ||
                expression.text == "free")
                return expression.type = ValueType::Integer;
            if (expression.text == "_kith.syscall" || expression.text == "_kith.table" ||
                expression.text == "_kith.bits" || expression.text == "_kith.bits32" ||
                expression.text == "_kith.view")
                return expression.type = ValueType::Integer;
            if (expression.text == "os.output") return expression.type = ValueType::String;
            if (expression.text == "os.run" || expression.text == "_kith.fail")
                return expression.type = ValueType::Integer;
            if (expression.text == "int") return expression.type = ValueType::Integer;
            if (expression.text == "float") return expression.type = ValueType::Float;
            if (expression.text == "compiler.black_box")
                return expression.type = arguments.empty() ? Type() : arguments.front();
            if (expression.text == "memory.alloc" || expression.text == "memory.allocate" ||
                expression.text == "memory.resize") return expression.type = ValueType::Pointer;
            if (expression.text == "time.start" || expression.text == "time.stop" ||
                expression.text == "process.current_id" ||
                expression.text == "time.nanos" || expression.text == "time.micros" ||
                expression.text == "time.ticks" || expression.text == "time.frequency" ||
                expression.text == "time.now" || expression.text == "sys.args_count" ||
                expression.text == "sys.cpu" || expression.text == "sys.uptime")
                return expression.type = ValueType::Integer;
            if (expression.text == "sys.args")
                return expression.type = ValueType::String;
            if (expression.text == "sys.int")
                return expression.type = ValueType::Integer;
            if (expression.text == "arg") {
                if (!arguments.empty() && arguments.size() >= 2 &&
                    (arguments[1] == ValueType::String ||
                     expression.arguments[1]->kind == Expr::Kind::String))
                    return expression.type = ValueType::String;
                return expression.type = ValueType::Integer;
            }
            if (expression.text == "output.line" || expression.text == "output.write" ||
                expression.text == "output.error" ||
                expression.text == "sleep" || expression.text == "memory.free" ||
                expression.text == "memory.write" ||
                expression.text == "memory.write8" || expression.text == "memory.write64" ||
                expression.text == "memory.copy" || expression.text == "memory.clear" ||
                expression.text == "memory.fill" ||
                expression.text == "memory.protect" || expression.text == "sys.exit" ||
                expression.text == "file.write" || expression.text == "file.append" ||
                expression.text == "file.exists")
                return expression.type = ValueType::Integer;
            if (expression.text == "memory.read" || expression.text == "memory.read8" ||
                expression.text == "memory.read64" || expression.text == "memory.compare" ||
                expression.text == "string.hash" || expression.text == "sys.open")
                return expression.type = ValueType::Integer;
            if (expression.text == "sys.hostname" || expression.text == "time.date" ||
                expression.text == "time.clock")
                return expression.type = ValueType::String;
            if (expression.text == "file.read" || expression.text == "input.line" ||
                expression.text == "string.encode64" || expression.text == "string.decode64" ||
                expression.text == "string.encode_hex" || expression.text == "string.decode_hex" ||
                expression.text == "string.concat" || expression.text == "string.slice" ||
                expression.text == "string.join" || expression.text == "string.trim" ||
                expression.text == "string.upper" || expression.text == "string.lower" ||
                expression.text == "string.repeat" || expression.text == "string.replace" ||
                expression.text == "string.from_int" || expression.text == "string.from_float" ||
                expression.text == "env.get" || expression.text == "memory.read_string")
                return expression.type = ValueType::String;
            if (expression.text == "file.list" || expression.text == "string.split")
                return makeList(expression, ValueType::String);
            if (expression.text == "array.slice") {
                if (arguments.empty() || arguments[0] != ValueType::Array)
                    return makeList(expression, {});
                return expression.type = arguments[0];
            }
            if (expression.text == "memory.write_string")
                return expression.type = ValueType::Integer;
            if (expression.text == "file.remove" || expression.text == "rand.int" ||
                expression.text == "file.rename" || expression.text == "env.set" ||
                expression.text == "file.copy" || expression.text == "file.size" ||
                expression.text == "file.isdir" || expression.text == "memory.info" ||
                expression.text == "memory.find" || expression.text == "sys.exec")
                return expression.type = ValueType::Integer;
            if (expression.text == "net.resolve" || expression.text == "net.recv")
                return expression.type = ValueType::String;
            if (expression.text == "net.host")
                return makeList(expression, ValueType::String);
            if (expression.text == "net.ports")
                return makeList(expression, ValueType::Integer);
            if (expression.text == "net.connect" || expression.text == "net.open" ||
                expression.text == "net.send" || expression.text == "net.reply" ||
                expression.text == "net.close" || expression.text == "net.listen" ||
                expression.text == "net.accept")
                return expression.type = ValueType::Integer;
            if (expression.text == "file.lines" ||
                expression.text == "string.chars" ||
                expression.text == "string.lines")
                return makeList(expression, ValueType::String);
            if (expression.text == "string.starts_with" ||
                expression.text == "string.ends_with")
                return expression.type = ValueType::Integer;
            if (expression.text == "rand.float")
                return expression.type = ValueType::Float;
            if (expression.text == "string.length" || expression.text == "string.compare" ||
                expression.text == "string.parse_int" || expression.text == "string.has" ||
                expression.text == "string.find")
                return expression.type = ValueType::Integer;
            if (expression.text == "string.parse_float")
                return expression.type = ValueType::Float;
            if (expression.text == "math.pi" || expression.text == "math.tau" ||
                expression.text == "math.e" || expression.text == "math.sqrt" ||
                expression.text == "math.floor" || expression.text == "math.ceil" ||
                expression.text == "math.round" || expression.text == "math.trunc" ||
                expression.text == "math.fract" || expression.text == "math.sin" ||
                expression.text == "math.cos" || expression.text == "math.tan" ||
                expression.text == "math.asin" || expression.text == "math.acos" ||
                expression.text == "math.atan" || expression.text == "math.atan2" ||
                expression.text == "math.log" || expression.text == "math.log2" ||
                expression.text == "math.log10" || expression.text == "math.exp" ||
                expression.text == "math.pow" || expression.text == "math.hypot" ||
                expression.text == "math.lerp" || expression.text == "math.copy_sign" ||
                expression.text == "math.to_degrees" || expression.text == "math.to_radians")
                return expression.type = ValueType::Float;
            if (expression.text == "math.sign")
                return expression.type = ValueType::Integer;
            if (expression.text == "math.abs" || expression.text == "math.min" ||
                expression.text == "math.max" || expression.text == "math.clamp") {
                ValueType merged = ValueType::Integer;
                for (const auto& argumentType : arguments)
                    merged = mergeKinds(merged, argumentType);
                if (merged == ValueType::Unknown) merged = ValueType::Integer;
                return expression.type = merged;
            }

            if (expression.text == "array")
                return makeList(expression, arguments.size() >= 2 ? arguments[1]
                                                                  : Type(ValueType::Integer));
            if (expression.text == "array.push" || expression.text == "array.concat") {
                if (!arguments.empty() && arguments[0] == ValueType::Array)
                    expression.type = arguments[0];
                makeList(expression, {});
                if (arguments.size() < 2) return expression.type;
                if (expression.text == "array.push")
                    note(learnCell(expression.type.element, arguments[1]));
                else if (arguments[1] == ValueType::Array)
                    note(joinCells(expression.type.element, arguments[1].element));
                return expression.type;
            }
            if (expression.text == "array.pop")
                return expression.type = readable(
                    arguments.empty() ? Type() : arguments[0].elementType());
            if (expression.text == "array.sort" || expression.text == "array.reverse" ||
                expression.text == "array.insert") {
                if (!arguments.empty() && arguments[0] == ValueType::Array)
                    expression.type = arguments[0];
                makeList(expression, {});
                if (expression.text == "array.insert" && arguments.size() == 3)
                    note(learnCell(expression.type.element, arguments[2]));
                return expression.type;
            }
            if (expression.text == "array.find" || expression.text == "array.has") {
                if (arguments.size() == 2 && arguments[0] == ValueType::Array)
                    note(learnCell(arguments[0].element, arguments[1]));
                return expression.type = ValueType::Integer;
            }
            if (StructDef* definition = findStruct(expression.text)) {
                for (std::size_t i = 0; i < arguments.size() && i < definition->fields.size(); ++i)
                    setStructFieldType(*definition, i, arguments[i]);
                return expression.type = structType(definition->name);
            }
            if (isArrayOperation(expression)) {
                if (expression.text == "write" && arguments.size() >= 3)
                    note(learnCell(arguments[0].element, arguments[2]));
                return expression.type = readable(arguments[0].elementType());
            }

            const BuiltinInfo processCall = resolveProcess(expression.text);
            if (processCall.op != BuiltinOp::None) {
                switch (processCall.result) {
                    case BuiltinResult::Float: return expression.type = ValueType::Float;
                    case BuiltinResult::Address: return expression.type = ValueType::Pointer;
                    case BuiltinResult::StringArray:
                        return makeList(expression, ValueType::String);
                    case BuiltinResult::Integer: return expression.type = ValueType::Integer;
                }
                return expression.type = ValueType::Integer;
            }
            const BuiltinInfo drawCall = resolveDraw(expression.text, expression.arguments.size());
            if (drawCall.op != BuiltinOp::None) {
                switch (drawCall.result) {
                    case BuiltinResult::Float: return expression.type = ValueType::Float;
                    case BuiltinResult::Address: return expression.type = ValueType::Pointer;
                    case BuiltinResult::StringArray:
                    case BuiltinResult::Integer: return expression.type = ValueType::Integer;
                }
                return expression.type = ValueType::Integer;
            }

            const auto found = functionsByName_.find(expression.text);
            if (found == functionsByName_.end()) {
                expression.type = ValueType::Unknown;
                return expression.type;
            }
            Function& target = *found->second;
            for (std::size_t i = 0; i < arguments.size() && i < target.parameterTypes.size(); ++i) {
                note(learnType(target.parameterTypes[i], arguments[i]));
                const auto slot = target.slots.find(target.parameters[i]);
                if (slot != target.slots.end())
                    setSlotType(target, slot->second, target.parameterTypes[i]);
                guessFromUse(function, *expression.arguments[i], target.parameterTypes[i]);
            }
            return expression.type = target.returnType;
        }
    }
    return expression.type = ValueType::Unknown;
}

void Analyzer::learnStore(const Expr& target, const Type& value) {
    if (!target.left) return;
    const Type& owner = target.left->type;
    if (target.kind == Expr::Kind::Index) {
        note(learnCell(owner.element, value));
    } else if (target.kind == Expr::Kind::Member && owner == ValueType::Struct &&
               target.fieldIndex >= 0) {
        if (StructDef* definition = findStruct(owner.structName))
            setStructFieldType(*definition, static_cast<std::size_t>(target.fieldIndex), value);
    }
}

void Analyzer::guessArguments(Function& function, Expr& call) {
    static const std::unordered_set<std::string> textFunctions = {
        "string.slice", "string.trim", "string.upper", "string.lower", "string.repeat",
        "string.replace", "string.split", "string.concat", "string.length", "string.has",
        "string.find", "string.starts_with", "string.ends_with", "string.chars",
        "string.lines", "string.parse_int", "string.parse_float", "string.compare"
    };
    auto& arguments = call.arguments;
    if (guess_ == Guess::None || arguments.empty()) return;
    if (call.text == "map.new") {
        for (std::size_t i = 1; i < arguments.size(); i += 2)
            guessFromUse(function, *arguments[i], call.type.elementType());
    } else if (call.text.rfind("map.", 0) == 0 &&
               (call.text != "map.has" || guess_ == Guess::Lengths)) {
        guessFromUse(function, *arguments[0], mapType());
    } else if (call.text.size() > 1 && call.text[0] == '.') {
        guessFromUse(function, *arguments[0], methodOwner(call.text.substr(1)));
    } else if (call.text.rfind("array.", 0) == 0 || call.text == "string.join") {
        guessFromUse(function, *arguments[0], listType());
        if (call.text == "array.push" && arguments.size() == 2)
            guessFromUse(function, *arguments[1], arguments[0]->type.elementType());
        if (call.text == "array.insert" && arguments.size() == 3)
            guessFromUse(function, *arguments[2], arguments[0]->type.elementType());
        if ((call.text == "array.find" || call.text == "array.has") && arguments.size() == 2)
            guessFromUse(function, *arguments[1], arguments[0]->type.elementType());
    } else if (textFunctions.count(call.text)) {
        guessFromUse(function, *arguments[0], ValueType::String);
    } else if (const StructDef* definition = findStruct(call.text)) {
        for (std::size_t i = 0; i < arguments.size() && i < definition->fieldTypes.size(); ++i)
            guessFromUse(function, *arguments[i], definition->fieldTypes[i]);
    }
}

void Analyzer::noteLoopSource(const Stmt& assignment) {
    const Expr& value = *assignment.expression;
    if (assignment.name.rfind("_kith_in_arr_", 0) == 0) {
        if (value.kind == Expr::Kind::Name) loopSources_[assignment.name] = value.text;
        return;
    }
    if (value.kind != Expr::Kind::Index || value.left->kind != Expr::Kind::Name) return;
    const auto source = loopSources_.find(value.left->text);
    if (source != loopSources_.end()) loopSources_[assignment.name] = source->second;
}

Type Analyzer::indexedType(const Expr& index) const {
    const auto source = loopSources_.find(index.right->text);
    const bool ownKey = index.left->kind == Expr::Kind::Name &&
        index.right->kind == Expr::Kind::Name && source != loopSources_.end() &&
        source->second == index.left->text;
    return ownKey || index.right->type == ValueType::String ? mapType() : listType();
}

void Analyzer::guessFromUse(Function& function, Expr& value, const Type& use) {
    const bool clear = isContainer(use) || use == ValueType::String;
    const bool guessing = guess_ == Guess::Uses || guess_ == Guess::Lengths;
    if (!guessing || value.type != ValueType::Unknown || !clear ||
        (use == ValueType::Map && !functionsByName_.count("_kith_map_read")))
        return;
    const auto slot = function.slots.find(value.text);
    const bool part = value.kind == Expr::Kind::Call && !value.arguments.empty() &&
        (value.text == "array.pop" || value.text == "map.get" || isArrayOperation(value));
    if (value.kind == Expr::Kind::Name && slot != function.slots.end())
        setSlotType(function, slot->second, use);
    else if (part)
        note(learnCell(value.arguments.front()->type.element, use));
    else
        learnStore(value, use);
}

void Analyzer::inferAssign(Function& function, Stmt& statement) {
    if (statement.target) {
        inferExpression(function, *statement.target);
        learnStore(*statement.target, inferExpression(function, *statement.expression));
        guessFromUse(function, *statement.expression, statement.target->type);
        return;
    }
    Type type = inferExpression(function, *statement.expression);
    noteLoopSource(statement);
    if (type == ValueType::Map && statement.name.rfind("_kith_in_arr_", 0) == 0) {
        auto keys = std::make_unique<Expr>();
        keys->kind = Expr::Kind::Call;
        keys->text = "map.keys";
        keys->pos = statement.expression->pos;
        keys->arguments.push_back(std::move(statement.expression));
        statement.expression = std::move(keys);
        type = inferExpression(function, *statement.expression);
    }
    const auto slot = function.slots.find(statement.name);
    if (slot == function.slots.end()) return;
    setSlotType(function, slot->second, type);
    guessFromUse(function, *statement.expression,
                 function.slotTypes[static_cast<std::size_t>(slot->second)]);
}

void Analyzer::inferStatements(Function& function, const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) {
        switch (statement->kind) {
            case Stmt::Kind::Assign:
                inferAssign(function, *statement);
                break;
            case Stmt::Kind::Expression:
                inferExpression(function, *statement->expression);
                break;
            case Stmt::Kind::Return:
                setReturnType(function, statement->expression
                    ? inferExpression(function, *statement->expression)
                    : Type(ValueType::Integer));
                if (statement->expression)
                    guessFromUse(function, *statement->expression, function.returnType);
                break;
            case Stmt::Kind::While:
                inferExpression(function, *statement->expression);
                inferStatements(function, statement->body);
                break;
            case Stmt::Kind::For: {
                const auto inferClause = [&](Stmt* clause) {
                    if (!clause) return;
                    if (clause->kind == Stmt::Kind::Assign) {
                        inferAssign(function, *clause);
                    } else if (clause->kind == Stmt::Kind::Expression && clause->expression) {
                        inferExpression(function, *clause->expression);
                    }
                };
                inferClause(statement->initializer.get());
                if (statement->expression)
                    inferExpression(function, *statement->expression);
                inferStatements(function, statement->body);
                inferClause(statement->step.get());
                break;
            }
            case Stmt::Kind::Repeat:
                inferExpression(function, *statement->expression);
                inferStatements(function, statement->body);
                break;
            case Stmt::Kind::Break:
            case Stmt::Kind::Continue:
                break;
            case Stmt::Kind::Block:
                inferStatements(function, statement->body);
                break;
            case Stmt::Kind::If:
                for (const auto& branch : statement->branches) {
                    inferExpression(function, *branch.condition);
                    inferStatements(function, branch.body);
                }
                inferStatements(function, statement->elseBody);
                break;
        }
    }
}

void Analyzer::inferFunction(Function& function) {
    loopSources_.clear();
    inferStatements(function, function.body);
    if (function.body.empty()) return;
    const Stmt& last = *function.body.back();
    if (last.kind == Stmt::Kind::Expression && last.expression)
        setReturnType(function, last.expression->type);
}

void Analyzer::inferRound(Program& program, bool backwards) {
    auto& functions = program.functions;
    for (std::size_t i = 0; i < functions.size(); ++i)
        inferFunction(functions[backwards ? functions.size() - 1 - i : i]);
    for (auto& function : functions) {
        for (std::size_t i = 0; i < function.parameters.size(); ++i) {
            const auto slot = function.slots.find(function.parameters[i]);
            if (slot == function.slots.end()) continue;
            note(learnType(function.parameterTypes[i],
                           function.slotTypes[static_cast<std::size_t>(slot->second)]));
            setSlotType(function, slot->second, function.parameterTypes[i]);
        }
        if (function.name == "main") function.returnType = ValueType::Integer;
    }
    syncGlobals(program);
}

void Analyzer::inferUntilStable(Program& program) {
    constexpr int kMostRounds = 10000;
    for (int round = 0; round < kMostRounds; ++round) {
        typesChanged_ = false;
        inferRound(program, round % 2 == 0);
        if (!typesChanged_) return;
    }
}

void Analyzer::inferTypes(Program& program) {
    for (const Guess guess : {Guess::None, Guess::Uses, Guess::Lengths, Guess::Numbers}) {
        guess_ = guess;
        inferUntilStable(program);
    }

    const auto useInteger = [](Type& type) {
        if (type == ValueType::Unknown) type = ValueType::Integer;
    };
    for (auto& definition : program.structs)
        for (auto& type : definition.fieldTypes) useInteger(type);
    for (auto& function : program.functions) {
        for (auto& type : function.parameterTypes) useInteger(type);
        for (auto& type : function.slotTypes) useInteger(type);
        useInteger(function.returnType);
    }
    inferUntilStable(program);
}

void Analyzer::learnKey(const Type& map, const Type& key) {
    if (key == ValueType::Integer || key == ValueType::String) note(learnCell(map.key, key));
}

bool Analyzer::inferMapCall(Expr& call) {
    if (call.text.rfind("map.", 0) != 0) return false;
    const auto& arguments = call.arguments;
    if (call.text == "map.new") {
        if (call.type != ValueType::Map || !call.type.element) call.type = mapType();
        for (std::size_t i = 0; i + 1 < arguments.size(); i += 2) {
            learnKey(call.type, arguments[i]->type);
            note(learnCell(call.type.element, arguments[i + 1]->type));
        }
        return true;
    }
    const Type map = arguments.empty() ? Type() : arguments[0]->type;
    if (call.text == "map.keys" || call.text == "map.values") {
        if (map != ValueType::Map) {
            makeList(call, {});
            return true;
        }
        call.type = listSharing(call.text == "map.keys" ? map.key : map.element);
        return true;
    }
    if (arguments.size() >= 2) learnKey(map, arguments[1]->type);
    if (call.text != "map.get") {
        call.type = ValueType::Integer;
        return true;
    }
    if (arguments.size() == 3) note(learnCell(map.element, arguments[2]->type));
    call.type = readable(map.elementType());
    return true;
}

bool Analyzer::storesMaps(const std::string& name) const {
    return functionsByName_.count(name) || isStructConstructor(name) || name == "array" ||
        name == "array.push" || name == "array.insert" || name == "write" ||
        name == "compiler.black_box";
}

void Analyzer::checkMapKey(const Expr& map, const Expr& key) {
    const ValueType type = key.type;
    if ((type != ValueType::String && type != ValueType::Integer) || map.type.keyType() != type)
        diagnostics_.error(key.pos, "K268", "This key does not fit the map.",
            "Use only text keys or only whole-number keys in one map.");
}

void Analyzer::checkMapValue(const Expr& map, const Expr& value) {
    if (!fitsCell(map.type.element, value.type))
        diagnostics_.error(value.pos, "K268", "This value does not fit the map.",
            "Keep every value in a map the same kind, such as all numbers, all text or all "
            "lists of numbers.");
}

void Analyzer::checkFree(Function& function, const Expr& call, const Names& initialized) {
    if (call.arguments.empty()) return;
    const Expr& value = *call.arguments.front();
    checkExpression(function, value, initialized);
    const bool place = value.kind == Expr::Kind::Name || value.kind == Expr::Kind::Index ||
        value.kind == Expr::Kind::Member;
    if (!place) {
        diagnostics_.error(value.pos, "K270", "free needs a variable, a list item or a field.",
            "Store the value in a variable first, then write free name.");
        return;
    }
    const bool memory = value.type == ValueType::String || isContainer(value.type.kind);
    if (value.type == ValueType::Pointer)
        diagnostics_.error(value.pos, "K270", "free cannot free memory from memory.allocate.",
            "Write memory.free(" + (value.kind == Expr::Kind::Name ? value.text : "pointer") +
                ") instead.");
    else if (!memory && value.type != ValueType::Unknown)
        diagnostics_.error(value.pos, "K270",
            "free needs text, a list, a map or a struct, but this is a " +
                std::string(value.type == ValueType::Float ? "decimal number" : "number") + ".",
            "Numbers need no freeing. Use memory.free for memory from memory.allocate.");
}

void Analyzer::checkListCall(const Expr& call) {
    const auto& arguments = call.arguments;
    if (arguments.empty() || arguments[0]->type != ValueType::Array) return;
    const Type& list = arguments[0]->type;
    const bool adds = (call.text == "array.push" && arguments.size() == 2) ||
        (call.text == "write" && arguments.size() == 3) ||
        (call.text == "array.insert" && arguments.size() == 3) ||
        ((call.text == "array.find" || call.text == "array.has") && arguments.size() == 2);
    if (adds && !fitsCell(list.element, arguments.back()->type))
        diagnostics_.error(call.pos, "K217",
            "This value is a different kind than the rest of the list.",
            "Keep every item of a list the same kind. A list cannot contain itself.");
    if (call.text == "array.concat" && arguments.size() == 2 &&
        arguments[1]->type == ValueType::Array && !sameContents(list, arguments[1]->type))
        diagnostics_.error(call.pos, "K217",
            "These two lists hold different kinds of values.",
            "Join only lists with the same kind of items.");
}

void Analyzer::checkConstructor(const StructDef& definition, const Expr& call) {
    if (call.arguments.size() != definition.fields.size()) {
        diagnostics_.error(call.pos, "K244",
            "Struct '" + definition.name + "' expects " +
                std::to_string(definition.fields.size()) + " field value(s), but got " +
                std::to_string(call.arguments.size()) + ".",
            "Pass one argument per field, in declaration order.");
        return;
    }
    for (std::size_t i = 0; i < call.arguments.size(); ++i)
        if (!fitsType(definition.fieldTypes[i], call.arguments[i]->type))
            diagnostics_.error(call.arguments[i]->pos, "K217",
                "Field '" + definition.fields[i] + "' of '" + definition.name +
                    "' holds a different kind of value elsewhere.",
                "Use one consistent value type for this field.");
}

void Analyzer::checkImplicitReturn(const Function& function) {
    if (function.body.empty() || function.name == "main") return;
    const Stmt& last = *function.body.back();
    if (last.kind != Stmt::Kind::Expression || !last.expression) return;
    const Type& type = last.expression->type;
    if (isContainer(type) && type.kind == function.returnType.kind &&
        !sameContents(function.returnType, type))
        diagnostics_.error(last.pos, "K220",
            "This function returns different kinds of values.",
            "Make every return give the same kind of value, such as always a number or always text.");
}

bool Analyzer::checkMapCall(const Expr& call) {
    if (call.text.rfind("map.", 0) != 0) return false;
    const auto& arguments = call.arguments;
    if (call.text == "map.new") {
        for (std::size_t i = 0; i + 1 < arguments.size(); i += 2) {
            checkMapKey(call, *arguments[i]);
            checkMapValue(call, *arguments[i + 1]);
        }
        return true;
    }
    const std::size_t want = call.text == "map.get" ? 3
        : call.text == "map.has" || call.text == "map.remove" ? 2
        : call.text == "map.keys" || call.text == "map.values" ? 1 : 0;
    if (want == 0 || arguments.size() != want || arguments[0]->type != ValueType::Map) {
        diagnostics_.error(call.pos, "K269", "This is not a valid map operation.",
            "Use name.has(key), name.get(key, default), name.remove(key), name.keys() or "
            "name.values() on a map.");
        return true;
    }
    if (want >= 2) checkMapKey(*arguments[0], *arguments[1]);
    if (want == 3) checkMapValue(*arguments[0], *arguments[2]);
    return true;
}

void Analyzer::checkArgumentDetails(const Function& target, const Expr& call) {
    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
        const Expr& argument = *call.arguments[i];
        const Type& expected =
            target.slotTypes[static_cast<std::size_t>(target.slots.at(target.parameters[i]))];
        if (fitsType(expected, argument.type)) continue;
        if (expected.kind != argument.type.kind) {
            diagnostics_.error(argument.pos, "K267",
                "'" + target.name + "' cannot take this kind of value for '" +
                    target.parameters[i] + "'.",
                "Pass the same kind of value in every call, or convert it first, for example "
                "with string.from_int.");
            continue;
        }
        const bool map = expected == ValueType::Map;
        const bool structure = expected == ValueType::Struct;
        diagnostics_.error(argument.pos, "K267",
            "'" + target.name + "' is called with different kinds of " +
                (structure ? "structs" : map ? "maps" : "lists") + " for '" +
                target.parameters[i] + "'.",
            structure ? "Pass the same struct type in every call, or write one function per struct."
            : map ? "Pass maps with the same kind of keys and values in every call."
                  : "Pass lists with the same kind of items in every call, such as all numbers "
                    "or all text.");
    }
}

void Analyzer::checkExpression(Function& function, const Expr& expression, const Names& initialized) {
    if (expression.kind == Expr::Kind::Name) {
        if (expression.text == "read" || expression.text == "write" ||
            expression.text == "execute" || expression.text == "noaccess") return;
        const auto found = function.slots.find(expression.text);
        if (found == function.slots.end()) {
            diagnostics_.error(expression.pos, "K205", "Unknown variable '" + expression.text + "'.",
                               "Declare it with an assignment before reading it.");
        } else if (&function != script_ && isGlobalSlot(function, expression.text)) {
            return;
        } else if (!initialized.count(expression.text)) {
            if (&function != script_ && topLevelVariables_.count(expression.text))
                diagnostics_.error(expression.pos, "K258",
                    "'" + expression.text + "' is assigned in this function, so here it is a new local variable "
                        "without a value, not the top-level '" + expression.text + "'.",
                    "To change the top-level variable, write global " + expression.text +
                        " at the start of the function.");
            else
                diagnostics_.error(expression.pos, "K206", "Variable '" + expression.text + "' may be read before it is assigned.",
                                   "Assign a value before using this variable on every control-flow path.");
        }
        return;
    }
    if (expression.kind == Expr::Kind::Call) {
        std::size_t expectedArity = 0;
        if (checkLibraryCall(function, expression, initialized)) return;
        if (expression.text == "free") {
            checkFree(function, expression, initialized);
            return;
        }
        if (checkMapCall(expression)) {
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        checkListCall(expression);
        const bool prints = expression.text == "output.line" || expression.text == "output.write" ||
            expression.text == "output.error";
        if (!storesMaps(expression.text) && !prints)
            for (const auto& argument : expression.arguments)
                if (argument->type == ValueType::Map)
                    diagnostics_.error(argument->pos, "K268", "A whole map cannot be used here.",
                        "Use its keys and values, such as ages[\"bob\"].");
        if (expression.text == "array") {
            if (expression.arguments.size() != 1 && expression.arguments.size() != 2)
                diagnostics_.error(expression.pos, "K234",
                    "array expects array(length) or array(length, fill).",
                    "Write array(10) or array(10, 0).");
            else if (expression.arguments.front()->type != ValueType::Unknown &&
                     expression.arguments.front()->type != ValueType::Integer)
                diagnostics_.error(expression.pos, "K234", "array length must be an integer.",
                                   "Write array(10), not a float or string length.");
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        if (expression.text == "sys.args") {
            if (expression.arguments.size() != 1 && expression.arguments.size() != 2)
                diagnostics_.error(expression.pos, "K207",
                    "sys.args expects sys.args(index) or sys.args(index, default).",
                    "Write sys.args(1) or sys.args(1, \"host\").");
            else {
                if (expression.arguments.front()->type != ValueType::Unknown &&
                    !isNumber(expression.arguments.front()->type))
                    diagnostics_.error(expression.pos, "K218",
                        "sys.args expects a numeric argument index.",
                        "Pass an argument position starting at 0, for example sys.args(1).");
                if (expression.arguments.size() == 2 &&
                    expression.arguments[1]->type != ValueType::Unknown &&
                    expression.arguments[1]->type != ValueType::String)
                    diagnostics_.error(expression.pos, "K246",
                        "sys.args default must be text.",
                        "Write sys.args(1, \"127.0.0.1\").");
            }
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        if (expression.text == "net.host") {
            if (expression.arguments.empty())
                diagnostics_.error(expression.pos, "K207",
                    "net.host expects at least one host.",
                    "Write net.host(127.0.0.1) or net.host(127.0.0.1, 10.0.0.1).");
            for (const auto& argument : expression.arguments) {
                if (argument->type != ValueType::Unknown && argument->type != ValueType::String)
                    diagnostics_.error(argument->pos, "K246",
                        "net.host expects host names as text.",
                        "Write net.host(127.0.0.1) or net.host(\"example.com\").");
                checkExpression(function, *argument, initialized);
            }
            return;
        }
        if (expression.text == "array.push" || expression.text == "array.pop" ||
            expression.text == "array.concat") {
            const std::size_t want = expression.text == "array.pop" ? 1 : 2;
            if (expression.arguments.size() != want)
                diagnostics_.error(expression.pos, "K235",
                    expression.text + " expects " + std::to_string(want) + " argument(s).",
                    expression.text == "array.push"
                        ? "Write a = array.push(a, value); the array may move."
                        : expression.text == "array.concat"
                        ? "Write a = array.concat(a, b); the array may move."
                        : "Write array.pop(a).");
            else if (expression.arguments.front()->type != ValueType::Unknown &&
                     expression.arguments.front()->type != ValueType::Array)
                diagnostics_.error(expression.pos, "K235",
                    expression.text + " expects an array as its first argument.",
                    "Pass arrays to grow; push appends one value.");
            else if (expression.text == "array.concat" && expression.arguments.size() >= 2 &&
                     expression.arguments[1]->type != ValueType::Unknown &&
                     expression.arguments[1]->type != ValueType::Array)
                diagnostics_.error(expression.pos, "K235",
                    "array.concat expects arrays on both sides.",
                    "Write a = array.concat(a, b).");
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        if (isArrayOperation(expression)) {
            const std::size_t want = expression.text == "write" ? 3 : 2;
            if (expression.arguments.size() != want)
                diagnostics_.error(expression.pos, "K235",
                    expression.text + " on an array expects " + std::to_string(want) + " argument(s).",
                    expression.text == "write"
                        ? "Write write(nums, index, value) like write(proc, address, value)."
                        : "Write read(nums, index) like read(proc, address).");
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        const BuiltinInfo processCall = resolveProcess(expression.text);
        if (processCall.op != BuiltinOp::None) {
            if (expression.arguments.size() != processCall.arity)
                diagnostics_.error(expression.pos, "K226", expression.text + " expects " +
                    std::to_string(processCall.arity) + " argument(s), but got " +
                    std::to_string(expression.arguments.size()) + ".",
                    "Match the documented process signature; see the language reference.");
            const auto kinds = processBuiltinArgs(processCall.op);
            const auto requiresHandle = !kinds.empty() && kinds.front() == BuiltinArgKind::Handle;
            if (requiresHandle && !expression.arguments.empty()) {
                const auto handleType = expression.arguments.front()->type;
                if (handleType != ValueType::Unknown && handleType != ValueType::Integer)
                    diagnostics_.error(expression.pos, "K227",
                        "A process handle must be the value returned by open or open_id.",
                        "Store the handle in a variable and pass that variable to this call.");
            }
            if (processCall.op == BuiltinOp::ProcessOpenName && !expression.arguments.empty() &&
                expression.arguments.front()->type != ValueType::String &&
                expression.arguments.front()->type != ValueType::Unknown)
                diagnostics_.error(expression.pos, "K228",
                    "open expects an image name such as \"game.exe\".",
                    "Pass the executable name as a string literal.");
            if (processCall.op == BuiltinOp::ProcessPid && !expression.arguments.empty() &&
                expression.arguments.front()->type != ValueType::String &&
                expression.arguments.front()->type != ValueType::Unknown)
                diagnostics_.error(expression.pos, "K228",
                    "process.id expects an image name such as \"game.exe\".",
                    "Pass the executable name as a string literal.");
        } else if (resolveDraw(expression.text, expression.arguments.size()).op != BuiltinOp::None ||
                   (isDrawBuiltinName(expression.text) && drawModuleActive_)) {
            const BuiltinInfo drawCall = resolveDraw(expression.text, expression.arguments.size());
            if (drawCall.op == BuiltinOp::None) {
                diagnostics_.error(expression.pos, "K230",
                    "color expects 1, 3, or 4 argument(s).",
                    "Use color(0x00FF00), color(r, g, b), or color(r, g, b, a).");
            } else if (expression.arguments.size() != drawCall.arity) {
                const char* hint = "draw.circle(x, y, radius, color) — x and y are screen pixels.";
                if (expression.text == "draw.line")
                    hint = "draw.line(x1, y1, x2, y2, color) — endpoints in screen pixels.";
                else if (expression.text == "draw.target")
                    hint = "draw.target(\"Window Title\") binds the overlay to that window.";
                else if (expression.text == "draw.attach")
                    hint = "draw.attach(proc) binds the overlay to the process main window.";
                diagnostics_.error(expression.pos, "K226", expression.text + " expects " +
                    std::to_string(drawCall.arity) + " argument(s), but got " +
                    std::to_string(expression.arguments.size()) + ".",
                    hint);
            } else if (drawCall.op == BuiltinOp::DrawTarget && !expression.arguments.empty() &&
                       expression.arguments.front()->type != ValueType::String &&
                       expression.arguments.front()->type != ValueType::Unknown) {
                diagnostics_.error(expression.pos, "K232",
                    "draw.target expects a window title string.",
                    "Pass the title as shown in the target window's title bar.");
            } else if ((drawCall.op == BuiltinOp::DrawAttach ||
                        drawCall.op == BuiltinOp::DrawLoadMatrix) && !processModuleActive_) {
                diagnostics_.error(expression.pos, "K233",
                    expression.text + " requires the process module.",
                    "Add #process and pass a handle from open(...).");
            }
        } else if (intrinsic(expression.text, expectedArity)) {
            const bool validProtectionArity = expression.text == "memory.protect" &&
                (expression.arguments.size() == 3 || expression.arguments.size() == 4);
            if (expression.arguments.size() != expectedArity && !validProtectionArity)
                diagnostics_.error(expression.pos, "K207", expression.text + " expects " +
                    std::to_string(expectedArity) + " argument(s).",
                    "Check the number of arguments passed to this built-in function.");
        } else if (const StructDef* definition = findStruct(expression.text)) {
            checkConstructor(*definition, expression);
        } else {
            const auto functionIt = functionArities_.find(expression.text);
            if (functionIt == functionArities_.end()) {
                if ((expression.text == "read" || expression.text == "write") &&
                    !processModuleActive_)
                    diagnostics_.error(expression.pos, "K235",
                        expression.text + " needs an array or #process.",
                        "Pass an array as the first argument, or add #process for memory reads.");
                else if (isProcessBuiltinName(expression.text))
                    diagnostics_.error(expression.pos, "K229",
                        "'" + expression.text + "' requires the process module.",
                        "Add #process at the top of the file to use process functions.");
                else if (isDrawBuiltinName(expression.text))
                    diagnostics_.error(expression.pos, "K231",
                        "'" + expression.text + "' requires the draw module.",
                        "Add #draw at the top of the file to use draw and color.");
                else
                    diagnostics_.error(expression.pos, "K209", "Unknown function '" + expression.text + "'.",
                                       "Check the function spelling or declare the function.");
            } else if (functionIt->second != expression.arguments.size()) {
                const Function& target = *functionsByName_.at(expression.text);
                const std::size_t self = target.owner.empty() ? 0 : 1;
                diagnostics_.error(expression.pos, "K210",
                    std::string(self ? "Method '" : "Function '") + expression.text +
                    "' expects " + std::to_string(functionIt->second - self) +
                    " argument(s), but got " +
                    std::to_string(static_cast<long long>(expression.arguments.size()) -
                                   static_cast<long long>(self)) + ".",
                    "Make the call match the declared parameter list.");
            } else {
                checkArgumentDetails(*functionsByName_.at(expression.text), expression);
                if (&function == script_) checkGlobalsReady(expression, initialized);
            }
        }
        for (const auto& argument : expression.arguments)
            checkExpression(function, *argument, initialized);

        if (expression.text == "memory.protect" && expression.arguments.size() >= 3) {
            const auto validMode = [](const Expr& mode) {
                return mode.kind == Expr::Kind::Name &&
                    (mode.text == "read" || mode.text == "write" ||
                     mode.text == "execute" || mode.text == "noaccess");
            };
            bool validCombination = true;
            if (expression.arguments.size() == 4 && validMode(*expression.arguments[2]) &&
                validMode(*expression.arguments[3])) {
                const std::string first = expression.arguments[2]->text;
                const std::string second = expression.arguments[3]->text;
                validCombination =
                    ((first == "read" || first == "write") &&
                     (second == "read" || second == "write") && first != second) ||
                    (first == "execute" && (second == "read" || second == "write")) ||
                    (second == "execute" && (first == "read" || first == "write"));
            }
            if (!validMode(*expression.arguments[2]) ||
                (expression.arguments.size() == 4 &&
                 (!validMode(*expression.arguments[3]) || !validCombination))) {
                diagnostics_.error(expression.pos, "K225", "Unknown or incompatible memory protection mode.",
                    "Use read, write, execute, or noaccess; valid pairs are read/write and execute/read or execute/write.");
            }
        }
        if (expression.text == "time.start" && !expression.arguments.empty()) {
            const Expr& unit = *expression.arguments.front();
            if (unit.kind != Expr::Kind::Integer || unit.integer != 0 ||
                (unit.text != "0_ms" && unit.text != "0_s" && unit.text != "0_ns")) {
                diagnostics_.error(expression.pos, "K224",
                    "time.start expects 0_ms, 0_s, or 0_ns as its unit selector.",
                    "Use time.start(0_ms), time.start(0_s), or time.start(0_ns). The zero selects a display unit; it does not delay execution.");
            }
        }
        if ((expression.text == "int" || expression.text == "float") &&
            expression.arguments.size() == 1) {
            const ValueType from = expression.arguments.front()->type;
            const bool fromNumber = from == ValueType::Unknown || isNumber(from);
            if (expression.text == "int" && !fromNumber && from != ValueType::Pointer)
                diagnostics_.error(expression.pos, "K252",
                    "int expects a number or an address.",
                    from == ValueType::String
                        ? "Use string.parse_int(text) to read an integer from text."
                        : "Pass an integer, a float (truncated toward zero) or a pointer.");
            if (expression.text == "float" && !fromNumber)
                diagnostics_.error(expression.pos, "K252",
                    "float expects a number.",
                    from == ValueType::String
                        ? "Use string.parse_float(text) to read a float from text."
                        : "Pass an integer or a float.");
        }
        if (expression.text == "sleep" && !expression.arguments.empty() &&
            !isNumber(expression.arguments.front()->type))
            diagnostics_.error(expression.pos, "K218", "sleep requires a numeric duration.",
                               "Pass a number of seconds.");
        if ((expression.text == "file.read" || expression.text == "file.exists" ||
             expression.text == "file.write" || expression.text == "file.append" ||
             expression.text == "file.remove" || expression.text == "file.rename" ||
             expression.text == "file.copy" || expression.text == "file.list" ||
             expression.text == "file.isdir" || expression.text == "file.lines" ||
             expression.text == "file.size") &&
            !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                expression.text + " expects a file path string.",
                "Pass the path as a string, for example \"notes.txt\".");
        if (expression.text == "file.rename" && expression.arguments.size() >= 2 &&
            expression.arguments[1]->type != ValueType::Unknown &&
            expression.arguments[1]->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "file.rename expects a new path string as its second argument.",
                "Pass the destination as a string, for example \"backup.txt\".");
        if (expression.text == "file.copy" && expression.arguments.size() >= 2 &&
            expression.arguments[1]->type != ValueType::Unknown &&
            expression.arguments[1]->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "file.copy expects a destination path string as its second argument.",
                "Pass the destination as a string, for example \"backup.txt\".");
        if ((expression.text == "os.run" || expression.text == "os.output") &&
            !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246", expression.text + " expects a command as text.",
                "Write the command as in a terminal, for example " + expression.text +
                    "(\"git status\").");
        if (expression.text == "sys.exec" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "sys.exec expects a command string.",
                "Pass an executable and its arguments, for example \"cmd /c exit 42\".");
        if (expression.text == "sys.open" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "sys.open expects a path or address string.",
                "Pass a file path or URL, for example \"report.html\".");
        if (expression.text == "net.resolve" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "net.resolve expects a host name string.",
                "Pass a DNS name or address, for example \"localhost\".");
        if (expression.text == "string.chars" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "string.chars expects a string.",
                "Pass the text to split into single-byte pieces.");
        if ((expression.text == "string.encode64" || expression.text == "string.decode64" ||
             expression.text == "string.encode_hex" || expression.text == "string.decode_hex" ||
             expression.text == "string.lines" || expression.text == "string.hash") &&
            !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                expression.text + " expects a string.",
                "Pass the text to convert as a string.");
        if ((expression.text == "net.connect" || expression.text == "net.send" ||
             expression.text == "net.reply") &&
            expression.arguments.size() >= 2) {
            if (expression.arguments.front()->type != ValueType::Unknown &&
                expression.arguments.front()->type != ValueType::Integer &&
                expression.text != "net.connect")
                diagnostics_.error(expression.pos, "K227",
                    expression.text + " expects a socket handle as its first argument.",
                    "Use the handle returned by net.accept.");
            if (expression.text == "net.connect" &&
                expression.arguments.front()->type != ValueType::Unknown &&
                expression.arguments.front()->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    "net.connect expects a host name string first.",
                    "Pass a DNS name or address, then the port number.");
            if (expression.text == "net.connect" &&
                expression.arguments.size() >= 2 &&
                expression.arguments[1]->type != ValueType::Unknown &&
                !isNumber(expression.arguments[1]->type))
                diagnostics_.error(expression.pos, "K218",
                    "net.connect expects a numeric port as its second argument.",
                    "Pass the port number, for example 80.");
            if (expression.text != "net.connect" &&
                expression.arguments[1]->type != ValueType::Unknown &&
                expression.arguments[1]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    expression.text + " expects text as its second argument.",
                    "Pass the text to send as a string, for example \"hello\".");
        }
        if ((expression.text == "net.recv" || expression.text == "net.close" ||
             expression.text == "net.accept") && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::Integer)
            diagnostics_.error(expression.pos, "K227",
                expression.text + " expects a socket handle.",
                "Use the handle returned by net.connect, net.accept, or net.listen.");
        if (expression.text == "net.listen" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            !isNumber(expression.arguments.front()->type))
            diagnostics_.error(expression.pos, "K218",
                "net.listen expects a numeric port.",
                "Pass the port number to bind, for example 8080.");
        if ((expression.text == "string.starts_with" ||
             expression.text == "string.ends_with") &&
            expression.arguments.size() >= 2) {
            for (std::size_t part = 0; part < 2; ++part) {
                if (expression.arguments[part]->type != ValueType::Unknown &&
                    expression.arguments[part]->type != ValueType::String)
                    diagnostics_.error(expression.pos, "K246",
                        expression.text + " expects strings on both sides.",
                        "Pass text and the affix as strings, for example \"hello world\", \"hello\".");
            }
        }
        if (expression.text == "memory.find") {
            if (!processModuleActive_)
                diagnostics_.error(expression.pos, "K229",
                    "'memory.find' requires the process module.",
                    "Add #process at the top of the file to use process functions.");
            if (!expression.arguments.empty() &&
                expression.arguments.front()->type != ValueType::Unknown &&
                expression.arguments.front()->type != ValueType::Integer)
                diagnostics_.error(expression.pos, "K227",
                    "A process handle must be the value returned by open or open_id.",
                    "Store the handle in a variable and pass that variable to this call.");
            if (expression.arguments.size() >= 4 &&
                expression.arguments[3]->type != ValueType::Unknown &&
                expression.arguments[3]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    "memory.find expects a pattern string as its fourth argument.",
                    "Pass a pattern like \"48 8B ?? 75\", where ?? matches any byte.");
        }
        if (expression.text == "env.set" && !expression.arguments.empty()) {
            if (expression.arguments.front()->type != ValueType::Unknown &&
                expression.arguments.front()->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    "env.set expects an environment variable name string.",
                    "Pass the name as a string, for example \"PORT\".");
            if (expression.arguments.size() >= 2 &&
                expression.arguments[1]->type != ValueType::Unknown &&
                expression.arguments[1]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    "env.set expects a value string.",
                    "Pass the value as a string, for example \"8080\".");
        }
        if (expression.text == "memory.write_string" && expression.arguments.size() >= 2 &&
            expression.arguments[1]->type != ValueType::Unknown &&
            expression.arguments[1]->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "memory.write_string expects text as its second argument.",
                "Pass a Kith string to copy into raw memory.");
        if ((expression.text == "sys.int" || expression.text == "arg") &&
            expression.arguments.size() >= 2) {
            if (expression.arguments.front()->type != ValueType::Unknown &&
                !isNumber(expression.arguments.front()->type))
                diagnostics_.error(expression.pos, "K218",
                    expression.text + " expects a numeric argument index.",
                    "Pass an argument position starting at 0, for example " +
                        expression.text + "(2, 1).");
            if (expression.text == "sys.int" &&
                expression.arguments[1]->type != ValueType::Unknown &&
                !isNumber(expression.arguments[1]->type))
                diagnostics_.error(expression.pos, "K218",
                    "sys.int expects a numeric default.",
                    "Write sys.int(2, 1).");
            if (expression.text == "arg" &&
                expression.arguments[1]->type != ValueType::Unknown &&
                expression.arguments[1]->type != ValueType::String &&
                !isNumber(expression.arguments[1]->type))
                diagnostics_.error(expression.pos, "K218",
                    "arg expects a text or number default.",
                    "Write arg(1, \"host\") or arg(2, 80).");
        }
        if (expression.text == "net.open" && expression.arguments.size() >= 2) {
            if (expression.arguments.front()->type != ValueType::Unknown &&
                expression.arguments.front()->type != ValueType::String)
                diagnostics_.error(expression.pos, "K246",
                    "net.open expects a host name string first.",
                    "Pass a host such as \"127.0.0.1\".");
            if (expression.arguments[1]->type != ValueType::Unknown &&
                !isNumber(expression.arguments[1]->type))
                diagnostics_.error(expression.pos, "K218",
                    "net.open expects a numeric port as its second argument.",
                    "Pass a port number such as 80.");
        }
        if (expression.text == "env.get" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "env.get expects an environment variable name string.",
                "Pass the name as a string, for example \"PATH\".");
        if (expression.text == "rand.int" && expression.arguments.size() >= 2) {
            for (std::size_t i = 0; i < 2; ++i) {
                if (!isNumber(expression.arguments[i]->type) &&
                    expression.arguments[i]->type != ValueType::Unknown)
                    diagnostics_.error(expression.pos, "K218",
                        "rand.int expects two numeric bounds.",
                        "Pass a minimum and a maximum, for example rand.int(1, 10).");
            }
        }
        if ((expression.text == "file.write" || expression.text == "file.append") &&
            expression.arguments.size() >= 2 &&
            expression.arguments[1]->type != ValueType::Unknown &&
            expression.arguments[1]->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                expression.text + " expects text as its second argument.",
                "Pass the contents as a string.");
        if (expression.text == "string.length" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K247",
                "string.length expects a string.",
                "Pass a string value, or use value.length.");
        if ((expression.text == "string.parse_int" || expression.text == "string.parse_float" ||
             expression.text == "string.trim" || expression.text == "string.upper" ||
             expression.text == "string.lower") &&
            !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K247",
                expression.text + " expects a string.",
                "Pass the text to parse as a string.");
        if (expression.text == "string.from_int" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::Integer)
            diagnostics_.error(expression.pos, "K247",
                "string.from_int expects an integer.",
                "Write string.from_int(42).");
        if (expression.text == "string.from_float" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::Float &&
            expression.arguments.front()->type != ValueType::Integer)
            diagnostics_.error(expression.pos, "K247",
                "string.from_float expects a number.",
                "Write string.from_float(3.5).");
        if ((expression.text == "string.compare" || expression.text == "string.concat" ||
             expression.text == "string.split" || expression.text == "string.has" ||
             expression.text == "string.find") &&
            expression.arguments.size() >= 2) {
            for (std::size_t i = 0; i < 2; ++i) {
                if (expression.arguments[i]->type != ValueType::Unknown &&
                    expression.arguments[i]->type != ValueType::String)
                    diagnostics_.error(expression.pos, "K247",
                        expression.text + " expects string arguments.",
                        "Pass two string values.");
            }
        }
        if (expression.text == "string.join" && expression.arguments.size() >= 2) {
            if (expression.arguments[0]->type != ValueType::Unknown &&
                expression.arguments[0]->type != ValueType::Array)
                diagnostics_.error(expression.pos, "K247",
                    "string.join expects an array as its first argument.",
                    "Write string.join(parts, \", \").");
            if (expression.arguments[1]->type != ValueType::Unknown &&
                expression.arguments[1]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K247",
                    "string.join expects a string separator.",
                    "Write string.join(parts, \", \").");
        }
        if (expression.text == "array.slice" && expression.arguments.size() >= 3) {
            if (expression.arguments[0]->type != ValueType::Unknown &&
                expression.arguments[0]->type != ValueType::Array)
                diagnostics_.error(expression.pos, "K247",
                    "array.slice expects an array as its first argument.",
                    "Write array.slice(nums, 1, 2).");
            if ((expression.arguments[1]->type != ValueType::Unknown &&
                 expression.arguments[1]->type != ValueType::Integer) ||
                (expression.arguments[2]->type != ValueType::Unknown &&
                 expression.arguments[2]->type != ValueType::Integer))
                diagnostics_.error(expression.pos, "K247",
                    "array.slice start and length must be integers.",
                    "Write array.slice(nums, 1, 2).");
        }
        if (expression.text == "string.replace" && expression.arguments.size() >= 3) {
            for (std::size_t i = 0; i < 3; ++i) {
                if (expression.arguments[i]->type != ValueType::Unknown &&
                    expression.arguments[i]->type != ValueType::String)
                    diagnostics_.error(expression.pos, "K247",
                        "string.replace expects three strings.",
                        "Write string.replace(text, old, part).");
            }
        }
        if (expression.text == "string.repeat" && expression.arguments.size() >= 2) {
            if (expression.arguments[0]->type != ValueType::Unknown &&
                expression.arguments[0]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K247",
                    "string.repeat expects a string as its first argument.",
                    "Write string.repeat(\"ab\", 3).");
            if (expression.arguments[1]->type != ValueType::Unknown &&
                expression.arguments[1]->type != ValueType::Integer)
                diagnostics_.error(expression.pos, "K247",
                    "string.repeat count must be an integer.",
                    "Write string.repeat(\"ab\", 3).");
        }
        if (expression.text == "string.slice" && expression.arguments.size() >= 3) {
            if (expression.arguments[0]->type != ValueType::Unknown &&
                expression.arguments[0]->type != ValueType::String)
                diagnostics_.error(expression.pos, "K247",
                    "string.slice expects a string as its first argument.",
                    "Pass the source string, then start and length.");
            if ((expression.arguments[1]->type != ValueType::Unknown &&
                 expression.arguments[1]->type != ValueType::Integer) ||
                (expression.arguments[2]->type != ValueType::Unknown &&
                 expression.arguments[2]->type != ValueType::Integer))
                diagnostics_.error(expression.pos, "K247",
                    "string.slice start and length must be integers.",
                    "Write string.slice(text, 0, 3).");
        }
        if (expression.text.size() >= 5 && expression.text.compare(0, 5, "math.") == 0) {
            for (const auto& argument : expression.arguments) {
                if (argument->type != ValueType::Unknown && !isNumber(argument->type))
                    diagnostics_.error(expression.pos, "K248",
                        expression.text + " expects numeric arguments.",
                        "Pass integer or floating-point values.");
            }
        }
        return;
    }
    if (expression.kind == Expr::Kind::String) {
        for (const auto& part : expression.stringParts)
            if (part.expression) checkExpression(function, *part.expression, initialized);
        return;
    }
    if (expression.kind == Expr::Kind::ArrayLiteral) {
        for (const auto& element : expression.arguments)
            checkExpression(function, *element, initialized);
        for (const auto& element : expression.arguments) {
            if (fitsCell(expression.type.element, element->type)) continue;
            diagnostics_.error(element->pos, "K236", "Every item of a list must be the same kind.",
                "Use only numbers, only text, or only lists, maps or structs that hold the same "
                "things.");
            break;
        }
        return;
    }
    if (expression.kind == Expr::Kind::Index) {
        checkExpression(function, *expression.left, initialized);
        checkExpression(function, *expression.right, initialized);
        if (expression.left->type == ValueType::Map) {
            checkMapKey(*expression.left, *expression.right);
            return;
        }
        if (expression.left->type != ValueType::Unknown &&
            expression.left->type != ValueType::Array &&
            expression.left->type != ValueType::String)
            diagnostics_.error(expression.pos, "K250",
                "Only a list or text can be used with [ ] like this.",
                "Write nums[0] for the first item, or name[0] for the first character.");
        if (expression.right->type != ValueType::Unknown &&
            expression.right->type != ValueType::Integer)
            diagnostics_.error(expression.pos, "K250",
                "A list or text position must be a whole number.",
                "Write nums[i] where i is a whole number, such as 0, 1 or 2.");
        return;
    }
    if (expression.kind == Expr::Kind::Member) {
        checkExpression(function, *expression.left, initialized);
        if (expression.text == "length") {
            if (expression.left->type != ValueType::Unknown &&
                expression.left->type != ValueType::Array &&
                expression.left->type != ValueType::Map &&
                expression.left->type != ValueType::String)
                diagnostics_.error(expression.pos, "K237",
                    ".length is only defined for arrays and strings.",
                    "Create an array with [1, 2, 3], or use a string value.");
            return;
        }
        if (expression.left->type == ValueType::Struct) {
            if (expression.fieldIndex < 0)
                diagnostics_.error(expression.pos, "K243",
                    "Unknown field '" + expression.text + "' on struct '" +
                        expression.left->type.structName + "'.",
                    "Use a field name declared in the struct body.");
            return;
        }
        if (expression.left->type != ValueType::Unknown)
            diagnostics_.error(expression.pos, "K237",
                "Unknown member '" + expression.text + "'.",
                "Use .length on arrays/strings or a declared field on a struct value.");
        return;
    }
    if (expression.kind == Expr::Kind::Unary && expression.text == "~" && expression.left &&
        !bitwiseOperand(expression.left->type))
        diagnostics_.error(expression.pos, "K251", "Bitwise not ~ requires an integer operand.",
                           expression.left->type == ValueType::Float
                               ? "Convert with int(value) first; bit operations are not defined on floats."
                               : "Apply ~ to an integer or an address.");
    if (expression.kind == Expr::Kind::Binary && expression.left && expression.right) {
        const auto left = expression.left->type;
        const auto right = expression.right->type;
        const bool comparison = expression.text == "==" || expression.text == "!=" ||
            expression.text == "<" || expression.text == "<=" ||
            expression.text == ">" || expression.text == ">=";
        const bool logical = expression.text == "&&" || expression.text == "||";
        const bool pointerArithmetic = (left == ValueType::Pointer && right == ValueType::Integer &&
            (expression.text == "+" || expression.text == "-"));
        if (isBitwiseOperator(expression.text)) {
            if (!bitwiseOperand(left) || !bitwiseOperand(right))
                diagnostics_.error(expression.pos, "K251",
                    "The operator " + expression.text + " works on whole numbers only.",
                    left == ValueType::Float || right == ValueType::Float
                        ? "Convert with int(value) first."
                        : "Use whole numbers with & | ^ << >> >>>.");
        } else if (logical) {
            if ((left != ValueType::Unknown && !isNumber(left)) ||
                (right != ValueType::Unknown && !isNumber(right)))
                diagnostics_.error(expression.pos, "K238",
                    expression.text + " requires numeric operands.",
                    "Use integer or float conditions; zero is false, non-zero is true.");
        } else if (comparison && left == ValueType::String && right == ValueType::String) {
        } else if ((expression.text == "==" || expression.text == "!=") && isContainer(left.kind) &&
                   sameShape(left, right)) {
        } else if ((left == ValueType::String || right == ValueType::String) ||
            (left == ValueType::Struct || right == ValueType::Struct) ||
            (left == ValueType::Array || right == ValueType::Array) ||
            (left == ValueType::Map || right == ValueType::Map) ||
            ((left == ValueType::Pointer || right == ValueType::Pointer) && !pointerArithmetic && !comparison)) {
            diagnostics_.error(expression.pos, "K219", "This operator does not work with these kinds of values.",
                               "+ - * and / work on numbers. To join text, write it as \"{a}{b}\".");
        }
        if (expression.text == "%" && (left == ValueType::Float || right == ValueType::Float))
            diagnostics_.error(expression.pos, "K222", "% works on whole numbers only.",
                               "Use whole numbers with %, or convert first with int(x).");
    }
    if (expression.left) checkExpression(function, *expression.left, initialized);
    if (expression.right) checkExpression(function, *expression.right, initialized);
}

void Analyzer::checkStatements(Function& function, const std::vector<StmtPtr>& statements,
                               Names& initialized, Names& fixedNames, int loopDepth) {
    for (const auto& statement : statements) {
        switch (statement->kind) {
            case Stmt::Kind::Assign: {
                if (statement->target) {
                    checkExpression(function, *statement->target, initialized);
                    checkExpression(function, *statement->expression, initialized);
                    if (statement->target->kind == Expr::Kind::Index) {
                        if (statement->target->left->type == ValueType::Map)
                            checkMapValue(*statement->target->left, *statement->expression);
                        if (statement->target->left &&
                            statement->target->left->type == ValueType::Array) {
                            if (!fitsCell(statement->target->left->type.element,
                                          statement->expression->type))
                                diagnostics_.error(statement->pos, "K217",
                                    "This item is a different kind than the rest of the list.",
                                    "Keep every item of this list the same kind.");
                        }
                        if (statement->target->left &&
                            statement->target->left->type == ValueType::String)
                            diagnostics_.error(statement->pos, "K274",
                                "A character of text cannot be changed this way.",
                                "Build a new text instead, such as "
                                "\"{string.slice(name, 0, i)}{x}{string.slice(name, i + 1, name.length)}\".");
                    } else if (statement->target->kind != Expr::Kind::Member)
                        diagnostics_.error(statement->pos, "K245",
                            "Only a struct field or array index can appear on the left of this assignment.",
                            "Write name.field = value or nums[i] = value.");
                    else if (statement->target->left &&
                             statement->target->left->type != ValueType::Unknown &&
                             statement->target->left->type != ValueType::Struct)
                        diagnostics_.error(statement->pos, "K245",
                            "Field assignment requires a struct value on the left.",
                            "Construct a struct first, then write name.field = value.");
                    else if (statement->target->fieldIndex >= 0 &&
                             statement->target->left) {
                        if (const StructDef* definition =
                                findStruct(statement->target->left->type.structName)) {
                            const Type& expected = definition->fieldTypes[
                                static_cast<std::size_t>(statement->target->fieldIndex)];
                            if (!fitsType(expected, statement->expression->type))
                                diagnostics_.error(statement->pos, "K217",
                                    "Field '" + statement->target->text +
                                        "' is assigned an incompatible value type.",
                                    "Use one consistent value type for this field.");
                        }
                    }
                    break;
                }
                checkExpression(function, *statement->expression, initialized);
                const auto slot = function.slots.find(statement->name);
                const Type expected = slot == function.slots.end()
                    ? Type() : function.slotTypes[static_cast<std::size_t>(slot->second)];
                if (!fitsType(expected, statement->expression->type))
                    diagnostics_.error(statement->pos, "K217", "Variable '" + statement->name +
                        "' is assigned incompatible value types.",
                        "Use one consistent value type or convert the value explicitly.");
                if (fixedNames.count(statement->name) && !statement->isFixed) {
                    diagnostics_.error(statement->pos, "K211", "Cannot reassign fixed value '" + statement->name + "'.",
                                       "Remove fixed if the value should change.");
                } else if (&function != script_ && isGlobalSlot(function, statement->name) &&
                           topLevelFixed_.count(statement->name)) {
                    diagnostics_.error(statement->pos, "K211", "Cannot reassign fixed value '" + statement->name + "'.",
                                       "It is fixed at the top level of the program; remove fixed there if it should change.");
                }
                if (statement->isFixed) {
                    if (initialized.count(statement->name))
                        diagnostics_.error(statement->pos, "K212", "Value '" + statement->name + "' is already declared.",
                                           "Use a new name or assign to the existing mutable variable.");
                    fixedNames.insert(statement->name);
                }
                initialized.insert(statement->name);
                break;
            }
            case Stmt::Kind::Expression:
                checkExpression(function, *statement->expression, initialized);
                break;
            case Stmt::Kind::Return:
                if (statement->expression) {
                    checkExpression(function, *statement->expression, initialized);
                    if (!fitsType(function.returnType, statement->expression->type))
                        diagnostics_.error(statement->pos, "K220", "This function returns different kinds of values.",
                                           "Make every return give the same kind of value, such as always a number or always text.");
                }
                break;
            case Stmt::Kind::Break:
                if (loopDepth <= 0)
                    diagnostics_.error(statement->pos, "K239", "break is only valid inside a loop.",
                                       "Use break inside while, for, or repeat.");
                break;
            case Stmt::Kind::Continue:
                if (loopDepth <= 0)
                    diagnostics_.error(statement->pos, "K239", "continue is only valid inside a loop.",
                                       "Use continue inside while, for, or repeat.");
                break;
            case Stmt::Kind::Block:
                checkStatements(function, statement->body, initialized, fixedNames, loopDepth);
                break;
            case Stmt::Kind::While:
                checkExpression(function, *statement->expression, initialized);
                if (statement->expression->type != ValueType::Integer &&
                    statement->expression->type != ValueType::Float)
                    diagnostics_.error(statement->pos, "K227", "while requires a numeric condition.",
                                       "Use an integer or floating-point expression that is zero to stop.");
                {
                    Names inside = initialized;
                    Names localFixed = fixedNames;
                    checkStatements(function, statement->body, inside, localFixed, loopDepth + 1);
                }
                break;
            case Stmt::Kind::For: {
                Names inside = initialized;
                Names localFixed = fixedNames;
                if (statement->initializer) {
                    std::vector<StmtPtr> one;
                    one.push_back(std::move(statement->initializer));
                    checkStatements(function, one, inside, localFixed, loopDepth);
                    statement->initializer = std::move(one.front());
                }
                if (statement->expression) {
                    checkExpression(function, *statement->expression, inside);
                    if (statement->expression->type != ValueType::Integer &&
                        statement->expression->type != ValueType::Float)
                        diagnostics_.error(statement->pos, "K227",
                            "for requires a numeric condition (or an empty condition).",
                            "Use an integer or floating-point expression that is zero to stop.");
                }
                checkStatements(function, statement->body, inside, localFixed, loopDepth + 1);
                if (statement->step) {
                    std::vector<StmtPtr> one;
                    one.push_back(std::move(statement->step));
                    checkStatements(function, one, inside, localFixed, loopDepth + 1);
                    statement->step = std::move(one.front());
                }
                break;
            }
            case Stmt::Kind::Repeat:
                checkExpression(function, *statement->expression, initialized);
                if (statement->expression->type != ValueType::Integer)
                    diagnostics_.error(statement->pos, "K221", "repeat requires an integer count.",
                                       "Convert the count to an integer before repeating.");
                {
                    Names inside = initialized;
                    Names localFixed = fixedNames;
                    checkStatements(function, statement->body, inside, localFixed, loopDepth + 1);
                }
                break;
            case Stmt::Kind::If: {
                std::vector<Names> exits;
                for (const auto& branch : statement->branches) {
                    checkExpression(function, *branch.condition, initialized);
                    Names inside = initialized;
                    Names localFixed = fixedNames;
                    checkStatements(function, branch.body, inside, localFixed, loopDepth);
                    exits.push_back(std::move(inside));
                }
                if (!statement->elseBody.empty()) {
                    Names inside = initialized;
                    Names localFixed = fixedNames;
                    checkStatements(function, statement->elseBody, inside, localFixed, loopDepth);
                    exits.push_back(std::move(inside));
                } else {
                    exits.push_back(initialized);
                }
                Names merged;
                if (!exits.empty()) {
                    for (const auto& name : exits.front()) {
                        bool presentEverywhere = true;
                        for (const auto& exit : exits)
                            presentEverywhere = presentEverywhere && exit.count(name) != 0;
                        if (presentEverywhere) merged.insert(name);
                    }
                }
                initialized = std::move(merged);
                break;
            }
        }
    }
}
}
