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
        definition.fieldTypes.assign(definition.fields.size(), ValueType::Unknown);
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
    resolveGlobals(program);
    inferTypes(program);
    computeGlobalNeeds(program);

    for (auto& function : program.functions) {
        Names initialized;
        Names fixedNames;
        for (const auto& parameter : function.parameters) initialized.insert(parameter);
        checkStatements(function, function.body, initialized, fixedNames);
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
    function.slotTypes.assign(function.slotNames.size(), ValueType::Unknown);
    function.slotElementTypes.assign(function.slotNames.size(), ValueType::Unknown);
    function.slotStructNames.assign(function.slotNames.size(), std::string());
    function.slotGlobal.assign(function.slotNames.size(), false);
    function.parameterTypes.assign(function.parameters.size(), ValueType::Unknown);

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
    function.slotTypes.resize(function.slotNames.size(), ValueType::Unknown);
    function.slotElementTypes.resize(function.slotNames.size(), ValueType::Unknown);
    function.slotStructNames.resize(function.slotNames.size());
}

namespace {
bool isBitwiseOperator(const std::string& op) {
    return op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>" || op == ">>>";
}

bool bitwiseOperand(ValueType type) {
    return type == ValueType::Unknown || type == ValueType::Integer || type == ValueType::Pointer;
}
}

bool Analyzer::numeric(ValueType type) const {
    return type == ValueType::Integer || type == ValueType::Float;
}

ValueType Analyzer::mergeTypes(ValueType left, ValueType right) const {
    if (left == ValueType::Unknown) return right;
    if (right == ValueType::Unknown) return left;
    if (left == right) return left;
    if (numeric(left) && numeric(right))
        return left == ValueType::Float || right == ValueType::Float
            ? ValueType::Float : ValueType::Integer;
    if ((left == ValueType::Pointer && right == ValueType::Integer) ||
        (right == ValueType::Pointer && left == ValueType::Integer))
        return ValueType::Pointer;
    return ValueType::Unknown;
}

ValueType Analyzer::refineType(ValueType known, ValueType found) const {
    const ValueType merged = mergeTypes(known, found);
    return merged == ValueType::Unknown ? known : merged;
}

void Analyzer::setSlotType(Function& function, int slot, ValueType type) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotTypes.size()) return;
    const auto merged = refineType(function.slotTypes[static_cast<std::size_t>(slot)], type);
    if (merged != function.slotTypes[static_cast<std::size_t>(slot)]) {
        function.slotTypes[static_cast<std::size_t>(slot)] = merged;
        typesChanged_ = true;
    }
}

void Analyzer::setSlotElementType(Function& function, int slot, ValueType elementType) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotElementTypes.size()) return;
    auto& stored = function.slotElementTypes[static_cast<std::size_t>(slot)];
    const bool widen = stored == ValueType::Integer && elementType == ValueType::Float &&
        function.slotTypes[static_cast<std::size_t>(slot)] == ValueType::Map;
    if ((stored == ValueType::Unknown && elementType != ValueType::Unknown) || widen) {
        stored = elementType;
        typesChanged_ = true;
    }
}

void Analyzer::setSlotDetails(Function& function, int slot, const Expr& value) {
    if (value.type == ValueType::Array || value.type == ValueType::Map)
        setSlotElementType(function, slot, value.elementType);
    if (value.type == ValueType::Struct || value.type == ValueType::Map) setSlotStructName(function, slot, value.structName);
}

void Analyzer::setSlotStructName(Function& function, int slot, const std::string& structName) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotStructNames.size()) return;
    auto& stored = function.slotStructNames[static_cast<std::size_t>(slot)];
    if (stored.empty() && !structName.empty()) {
        stored = structName;
        typesChanged_ = true;
    }
}

void Analyzer::setStructFieldType(StructDef& definition, std::size_t field, ValueType type) {
    if (field >= definition.fieldTypes.size()) return;
    const auto merged = refineType(definition.fieldTypes[field], type);
    if (merged != definition.fieldTypes[field]) {
        definition.fieldTypes[field] = merged;
        typesChanged_ = true;
    }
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

int Analyzer::findFieldIndex(const StructDef& definition, const std::string& field) const {
    for (std::size_t i = 0; i < definition.fields.size(); ++i)
        if (definition.fields[i] == field) return static_cast<int>(i);
    return -1;
}

void Analyzer::setReturnType(Function& function, ValueType type) {
    if (function.name == "main") return;
    const auto merged = refineType(function.returnType, type);
    if (merged != function.returnType) {
        function.returnType = merged;
        typesChanged_ = true;
    }
}

void Analyzer::setReturnValue(Function& function, Expr& value) {
    setReturnType(function, inferExpression(function, value));
    const bool widen = value.type == ValueType::Map &&
        function.returnElementType == ValueType::Integer && value.elementType == ValueType::Float;
    if ((value.type == ValueType::Array || value.type == ValueType::Map) &&
        ((function.returnElementType == ValueType::Unknown &&
          value.elementType != ValueType::Unknown) || widen)) {
        function.returnElementType = value.elementType;
        typesChanged_ = true;
    }
    if ((value.type == ValueType::Struct || value.type == ValueType::Map) &&
        function.returnStructName.empty() &&
        !value.structName.empty()) {
        function.returnStructName = value.structName;
        typesChanged_ = true;
    }
}

bool Analyzer::compatible(ValueType expected, ValueType actual) const {
    if (expected == ValueType::Unknown || actual == ValueType::Unknown) return true;
    if (expected == actual) return true;
    if (expected == ValueType::Float && actual == ValueType::Integer) return true;
    if (expected == ValueType::Pointer && actual == ValueType::Integer) return true;
    return false;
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
    if (name == "array.pop") {
        arity = 1;
        return true;
    }
    if (name == "_kith.syscall") {
        arity = 7;
        return true;
    }
    if (name == "_kith.table") {
        arity = 0;
        return true;
    }
    if (name == "int" || name == "float" || name == "_kith.bits" || name == "_kith.bits32" ||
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
    if (name == "sys.args" || name == "sys.exec" || name == "os.run" || name == "os.output" || name == "_kith.fail" || name == "net.resolve" ||
        name == "net.recv" || name == "net.close" || name == "net.listen" ||
        name == "net.accept" || name == "sys.open") {
        arity = 1;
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

ValueType Analyzer::inferExpression(Function& function, Expr& expression) {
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
            const std::size_t index = static_cast<std::size_t>(found->second);
            expression.type = function.slotTypes[index];
            if ((expression.type == ValueType::Array || expression.type == ValueType::Map) &&
                index < function.slotElementTypes.size())
                expression.elementType = function.slotElementTypes[index];
            if ((expression.type == ValueType::Struct || expression.type == ValueType::Map) &&
                index < function.slotStructNames.size())
                expression.structName = function.slotStructNames[index];
            return expression.type;
        }
        case Expr::Kind::ArrayLiteral: {
            if (expression.arguments.empty()) {
                expression.elementType = ValueType::Unknown;
                expression.type = ValueType::Array;
                return expression.type;
            }
            ValueType element = ValueType::Unknown;
            for (auto& elementExpression : expression.arguments) {
                const auto part = inferExpression(function, *elementExpression);
                element = mergeTypes(element, part);
            }
            if (element != ValueType::Integer && element != ValueType::Float &&
                element != ValueType::String) {
                expression.type = ValueType::Unknown;
                expression.elementType = ValueType::Unknown;
                return expression.type;
            }
            expression.elementType = element;
            expression.type = ValueType::Array;
            return expression.type;
        }
        case Expr::Kind::Member: {
            inferExpression(function, *expression.left);
            expression.fieldIndex = -1;
            if (expression.text == "length") {
                expression.type = ValueType::Integer;
                return expression.type;
            }
            if (expression.left->type == ValueType::Struct) {
                if (const StructDef* definition = findStruct(expression.left->structName)) {
                    expression.fieldIndex = findFieldIndex(*definition, expression.text);
                    if (expression.fieldIndex >= 0) {
                        expression.structName = definition->name;
                        const auto fieldType =
                            definition->fieldTypes[static_cast<std::size_t>(expression.fieldIndex)];
                        expression.type = fieldType == ValueType::Unknown
                            ? ValueType::Integer : fieldType;
                        return expression.type;
                    }
                }
            }
            expression.type = ValueType::Unknown;
            return expression.type;
        }
        case Expr::Kind::Index: {
            inferExpression(function, *expression.left);
            inferExpression(function, *expression.right);
            if (expression.left->type == ValueType::Map)
                learnMap(function, *expression.left, expression.right->type, ValueType::Unknown);
            if (expression.left->type == ValueType::Array || expression.left->type == ValueType::Map) {
                expression.elementType = expression.left->elementType;
                expression.type = expression.elementType == ValueType::Unknown
                    ? ValueType::Integer : expression.elementType;
                if (expression.type == ValueType::Struct)
                    expression.structName = expression.left->structName;
            } else {
                expression.type = ValueType::Unknown;
            }
            return expression.type;
        }
        case Expr::Kind::Unary: {
            const auto operand = inferExpression(function, *expression.left);
            expression.type = expression.text == "!" || expression.text == "~"
                ? ValueType::Integer
                : (operand == ValueType::Unknown ? ValueType::Integer : operand);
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
            std::vector<ValueType> arguments;
            arguments.reserve(expression.arguments.size());
            for (auto& argument : expression.arguments)
                arguments.push_back(inferExpression(function, *argument));

            if (inferMapCall(function, expression)) return expression.type;
            if (expression.text == "_kith.value" || expression.text == "_kith.value32")
                return expression.type = ValueType::Float;
            if (expression.text == "_kith.syscall" || expression.text == "_kith.table" ||
                expression.text == "_kith.bits" || expression.text == "_kith.bits32")
                return expression.type = ValueType::Integer;
            if (expression.text == "os.output") return expression.type = ValueType::String;
            if (expression.text == "os.run" || expression.text == "_kith.fail")
                return expression.type = ValueType::Integer;
            if (expression.text == "int") return expression.type = ValueType::Integer;
            if (expression.text == "float") return expression.type = ValueType::Float;
            if (expression.text == "compiler.black_box")
                return expression.type = arguments.empty() ? ValueType::Unknown : arguments.front();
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
            if (expression.text == "file.list") {
                expression.elementType = ValueType::String;
                return expression.type = ValueType::Array;
            }
            if (expression.text == "array.slice") {
                expression.elementType = expression.arguments.front()->elementType;
                if (expression.elementType == ValueType::Unknown)
                    expression.elementType = ValueType::Integer;
                return expression.type = ValueType::Array;
            }
            if (expression.text == "string.split") {
                expression.elementType = ValueType::String;
                return expression.type = ValueType::Array;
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
            if (expression.text == "net.connect" || expression.text == "net.send" ||
                expression.text == "net.reply" || expression.text == "net.close" || expression.text == "net.listen" ||
                expression.text == "net.accept")
                return expression.type = ValueType::Integer;
            if (expression.text == "file.lines" ||
                expression.text == "string.chars" ||
                expression.text == "string.lines") {
                expression.elementType = ValueType::String;
                return expression.type = ValueType::Array;
            }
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
                for (const auto argumentType : arguments)
                    merged = mergeTypes(merged, argumentType);
                if (merged == ValueType::Unknown) merged = ValueType::Integer;
                return expression.type = merged;
            }

            if (expression.text == "array") {
                if (arguments.size() >= 2) {
                    expression.elementType = arguments[1] == ValueType::Unknown
                        ? ValueType::Integer : arguments[1];
                } else {
                    expression.elementType = ValueType::Integer;
                }
                return expression.type = ValueType::Array;
            }
            if (expression.text == "array.push" || expression.text == "array.concat") {
                expression.elementType = expression.arguments.front()->elementType;
                if (expression.elementType == ValueType::Unknown && arguments.size() >= 2)
                    expression.elementType = expression.text == "array.push"
                        ? arguments[1] : expression.arguments[1]->elementType;
                return expression.type = ValueType::Array;
            }
            if (expression.text == "array.pop") {
                expression.type = expression.arguments.front()->elementType;
                if (expression.type == ValueType::Unknown) expression.type = ValueType::Integer;
                return expression.type;
            }
            if (StructDef* definition = findStruct(expression.text)) {
                expression.structName = definition->name;
                expression.type = ValueType::Struct;
                for (std::size_t i = 0; i < arguments.size() && i < definition->fields.size(); ++i)
                    setStructFieldType(*definition, i, arguments[i]);
                return expression.type;
            }
            if (isArrayOperation(expression)) {
                if (expression.text == "write") {
                    expression.type = arguments.size() >= 3 ? arguments[2] : ValueType::Integer;
                    return expression.type;
                }
                expression.type = expression.arguments.front()->elementType;
                if (expression.type == ValueType::Unknown) expression.type = ValueType::Integer;
                return expression.type;
            }

            const BuiltinInfo processCall = resolveProcess(expression.text);
            if (processCall.op != BuiltinOp::None) {
                switch (processCall.result) {
                    case BuiltinResult::Float: return expression.type = ValueType::Float;
                    case BuiltinResult::Address: return expression.type = ValueType::Pointer;
                    case BuiltinResult::StringArray:
                        expression.elementType = ValueType::String;
                        return expression.type = ValueType::Array;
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
                const auto merged = refineType(target.parameterTypes[i], arguments[i]);
                if (merged != target.parameterTypes[i]) {
                    target.parameterTypes[i] = merged;
                    typesChanged_ = true;
                }
                const auto slot = target.slots.find(target.parameters[i]);
                if (slot != target.slots.end()) {
                    setSlotType(target, slot->second, target.parameterTypes[i]);
                    setSlotDetails(target, slot->second, *expression.arguments[i]);
                    const auto index = static_cast<std::size_t>(slot->second);
                    learnDetails(function, *expression.arguments[i],
                                 target.slotElementTypes[index], target.slotStructNames[index]);
                }
            }
            expression.type = target.returnType;
            expression.elementType = target.returnElementType;
            expression.structName = target.returnStructName;
            return expression.type;
        }
    }
    expression.type = ValueType::Unknown;
    return expression.type;
}

void Analyzer::inferStatements(Function& function, const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) {
        switch (statement->kind) {
            case Stmt::Kind::Assign: {
                if (statement->target) {
                    inferExpression(function, *statement->target);
                    const auto valueType = inferExpression(function, *statement->expression);
                    if (statement->target->kind == Expr::Kind::Index &&
                        statement->target->left->type == ValueType::Map)
                        learnMap(function, *statement->target->left,
                                 statement->target->right->type, valueType);
                    if (statement->target->kind == Expr::Kind::Member &&
                        statement->target->left &&
                        statement->target->left->type == ValueType::Struct &&
                        statement->target->fieldIndex >= 0) {
                        if (StructDef* definition = findStruct(statement->target->left->structName))
                            setStructFieldType(*definition,
                                static_cast<std::size_t>(statement->target->fieldIndex), valueType);
                    }
                    break;
                }
                auto type = inferExpression(function, *statement->expression);
                if (type == ValueType::Map && statement->name.rfind("_kith_in_arr_", 0) == 0) {
                    auto keys = std::make_unique<Expr>();
                    keys->kind = Expr::Kind::Call;
                    keys->text = "map.keys";
                    keys->pos = statement->expression->pos;
                    keys->arguments.push_back(std::move(statement->expression));
                    statement->expression = std::move(keys);
                    type = inferExpression(function, *statement->expression);
                }
                const auto slot = function.slots.find(statement->name);
                if (slot != function.slots.end()) {
                    setSlotType(function, slot->second, type);
                    setSlotDetails(function, slot->second, *statement->expression);
                    if (statement->expression->text == "map.new")
                        statement->expression->elementType =
                            function.slotElementTypes[static_cast<std::size_t>(slot->second)];
                }
                break;
            }
            case Stmt::Kind::Expression:
                inferExpression(function, *statement->expression);
                break;
            case Stmt::Kind::Return:
                if (statement->expression) setReturnValue(function, *statement->expression);
                else setReturnType(function, ValueType::Integer);
                break;
            case Stmt::Kind::While:
                inferExpression(function, *statement->expression);
                inferStatements(function, statement->body);
                break;
            case Stmt::Kind::For: {
                const auto inferClause = [&](Stmt* clause) {
                    if (!clause) return;
                    if (clause->kind == Stmt::Kind::Assign) {
                        if (clause->target) {
                            inferExpression(function, *clause->target);
                            const auto valueType = inferExpression(function, *clause->expression);
                            if (clause->target->kind == Expr::Kind::Member &&
                                clause->target->left &&
                                clause->target->left->type == ValueType::Struct &&
                                clause->target->fieldIndex >= 0) {
                                if (StructDef* definition =
                                        findStruct(clause->target->left->structName))
                                    setStructFieldType(*definition,
                                        static_cast<std::size_t>(clause->target->fieldIndex),
                                        valueType);
                            }
                            return;
                        }
                        const auto type = inferExpression(function, *clause->expression);
                        const auto slot = function.slots.find(clause->name);
                        if (slot != function.slots.end()) {
                            setSlotType(function, slot->second, type);
                            if (type == ValueType::Array)
                                setSlotElementType(function, slot->second,
                                    clause->expression->elementType);
                            if (type == ValueType::Struct)
                                setSlotStructName(function, slot->second,
                                    clause->expression->structName);
                        }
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

void Analyzer::inferTypes(Program& program) {
    for (int iteration = 0; iteration < 32; ++iteration) {
        typesChanged_ = false;
        for (auto& function : program.functions) {
            inferStatements(function, function.body);
            if (function.name != "main" && !function.body.empty()) {
                const auto& last = function.body.back();
                if (last->kind == Stmt::Kind::Expression && last->expression)
                    setReturnValue(function, *last->expression);
            }
        }
        for (auto& function : program.functions) {
            for (std::size_t i = 0; i < function.parameters.size(); ++i) {
                const auto slot = function.slots.find(function.parameters[i]);
                if (slot == function.slots.end()) continue;
                auto type = refineType(function.parameterTypes[i],
                    function.slotTypes[static_cast<std::size_t>(slot->second)]);
                if (type != function.parameterTypes[i]) {
                    function.parameterTypes[i] = type;
                    typesChanged_ = true;
                }
                setSlotType(function, slot->second, function.parameterTypes[i]);
            }
            if (function.name == "main") function.returnType = ValueType::Integer;
        }
        syncGlobals(program);
        if (!typesChanged_) break;
    }

    for (auto& definition : program.structs) {
        for (auto& fieldType : definition.fieldTypes)
            if (fieldType == ValueType::Unknown) fieldType = ValueType::Integer;
    }

    for (auto& function : program.functions) {
        for (auto& type : function.parameterTypes)
            if (type == ValueType::Unknown) type = ValueType::Integer;
        for (std::size_t i = 0; i < function.parameters.size(); ++i) {
            const auto slot = function.slots.find(function.parameters[i]);
            if (slot != function.slots.end()) {
                auto& type = function.slotTypes[static_cast<std::size_t>(slot->second)];
                if (type == ValueType::Unknown) type = function.parameterTypes[i];
            }
        }
        for (auto& type : function.slotTypes)
            if (type == ValueType::Unknown) type = ValueType::Integer;
        if (function.returnType == ValueType::Unknown) function.returnType = ValueType::Integer;
        if (function.name == "main") function.returnType = ValueType::Integer;
    }

    syncGlobals(program);
    typesChanged_ = false;
    for (auto& function : program.functions) {
        inferStatements(function, function.body);
        if (function.name != "main" && !function.body.empty()) {
            const auto& last = function.body.back();
            if (last->kind == Stmt::Kind::Expression && last->expression)
                setReturnValue(function, *last->expression);
        }
    }
    syncGlobals(program);
}

namespace {
bool differentElements(ValueType expected, ValueType actual) {
    return expected != ValueType::Unknown && actual != ValueType::Unknown && expected != actual;
}
}

void Analyzer::learnDetails(Function& function, const Expr& target, ValueType elementType,
                            const std::string& structName) {
    const auto slot = function.slots.find(target.text);
    if (target.kind != Expr::Kind::Name || slot == function.slots.end()) return;
    Expr details;
    details.type = target.type;
    details.elementType = elementType;
    details.structName = structName;
    setSlotDetails(function, slot->second, details);
}

void Analyzer::learnMap(Function& function, const Expr& map, ValueType key, ValueType value) {
    const bool storable = numeric(value) || value == ValueType::String;
    learnDetails(function, map, storable ? value : ValueType::Unknown,
                 key == ValueType::String ? "text" : key == ValueType::Integer ? "number" : "");
}

bool Analyzer::inferMapCall(Function& function, Expr& call) {
    if (call.text.rfind("map.", 0) != 0) return false;
    auto& arguments = call.arguments;
    if (call.text == "map.new") {
        call.type = ValueType::Map;
        call.elementType = ValueType::Unknown;
        for (std::size_t i = 1; i < arguments.size(); i += 2)
            call.elementType = mergeTypes(call.elementType, arguments[i]->type);
        if (!arguments.empty())
            call.structName = arguments[0]->type == ValueType::String ? "text"
                : arguments[0]->type == ValueType::Integer ? "number" : "";
        return true;
    }
    call.type = ValueType::Integer;
    if (arguments.empty() || arguments[0]->type != ValueType::Map) return true;
    const Expr& map = *arguments[0];
    if (call.text == "map.keys" || call.text == "map.values") {
        call.type = ValueType::Array;
        call.elementType = call.text == "map.values" ? map.elementType
            : map.structName == "text" ? ValueType::String
            : map.structName == "number" ? ValueType::Integer : ValueType::Unknown;
    } else if (arguments.size() >= 2) {
        const bool get = call.text == "map.get" && arguments.size() == 3;
        learnMap(function, map, arguments[1]->type,
                 get ? arguments[2]->type : ValueType::Unknown);
        if (get)
            call.type = map.elementType != ValueType::Unknown ? map.elementType
                                                              : arguments[2]->type;
    }
    return true;
}

void Analyzer::checkMapKey(const Expr& map, const Expr& key) {
    const bool text = key.type == ValueType::String;
    if ((!text && key.type != ValueType::Integer) ||
        (!map.structName.empty() && map.structName != (text ? "text" : "number")))
        diagnostics_.error(key.pos, "K268", "This key does not fit the map.",
            "Use only text keys or only whole-number keys in one map.");
}

void Analyzer::checkMapValue(const Expr& map, const Expr& value) {
    const bool storable = numeric(value.type) || value.type == ValueType::String;
    if (!storable || !compatible(map.elementType, value.type))
        diagnostics_.error(value.pos, "K268", "This value does not fit the map.",
            "Keep every value in a map the same: all numbers or all text.");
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
        const auto slot = static_cast<std::size_t>(target.slots.at(target.parameters[i]));
        const bool otherStruct = argument.type == ValueType::Struct &&
            target.slotTypes[slot] == ValueType::Struct &&
            argument.structName != target.slotStructNames[slot];
        const bool otherList = argument.type == ValueType::Array &&
            differentElements(target.slotElementTypes[slot], argument.elementType);
        if (!compatible(target.slotTypes[slot], argument.type)) {
            diagnostics_.error(argument.pos, "K267",
                "'" + target.name + "' cannot take this kind of value for '" +
                    target.parameters[i] + "'.",
                "Pass the same kind of value in every call, or convert it first, for example "
                "with string.from_int.");
            continue;
        }
        const bool otherMap = argument.type == ValueType::Map &&
            (differentElements(target.slotElementTypes[slot], argument.elementType) ||
             (!argument.structName.empty() && argument.structName != target.slotStructNames[slot]));
        if (otherMap)
            diagnostics_.error(argument.pos, "K267",
                "'" + target.name + "' is called with different kinds of maps for '" +
                    target.parameters[i] + "'.",
                "Pass maps with the same kind of keys and values in every call.");
        if (otherStruct || otherList)
            diagnostics_.error(argument.pos, "K267",
                "'" + target.name + "' is called with different kinds of " +
                    (otherStruct ? "structs" : "lists") + " for '" + target.parameters[i] + "'.",
                otherStruct ? "Pass the same struct type in every call, or write one function per struct."
                            : "Keep every list passed here the same: all whole numbers, all decimals, or all text.");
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
        if (checkMapCall(expression)) {
            for (const auto& argument : expression.arguments)
                checkExpression(function, *argument, initialized);
            return;
        }
        if (!functionsByName_.count(expression.text) && expression.text != "compiler.black_box")
            for (const auto& argument : expression.arguments)
                if (argument->type == ValueType::Map)
                    diagnostics_.error(argument->pos, "K268", "A whole map cannot be used here.",
                        "Use its keys and values, such as ages[\"bob\"]. Maps cannot be stored in "
                        "lists or structs yet.");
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
            else if (expression.text == "array.push" &&
                     !compatible(expression.arguments.front()->elementType,
                                 expression.arguments[1]->type))
                diagnostics_.error(expression.pos, "K217",
                    "This value has a different type than the rest of the list.",
                    "Keep every element of a list the same type.");
            else if (expression.text == "array.concat" &&
                     differentElements(expression.arguments.front()->elementType,
                                       expression.arguments[1]->elementType))
                diagnostics_.error(expression.pos, "K217",
                    "These two lists hold different types of values.",
                    "Join only lists with the same type of elements.");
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
                    "Add #use process and pass a handle from open(...).");
            }
        } else if (intrinsic(expression.text, expectedArity)) {
            const bool validProtectionArity = expression.text == "memory.protect" &&
                (expression.arguments.size() == 3 || expression.arguments.size() == 4);
            if (expression.arguments.size() != expectedArity && !validProtectionArity)
                diagnostics_.error(expression.pos, "K207", expression.text + " expects " +
                    std::to_string(expectedArity) + " argument(s).",
                    "Check the number of arguments passed to this built-in function.");
        } else if (const StructDef* definition = findStruct(expression.text)) {
            if (expression.arguments.size() != definition->fields.size())
                diagnostics_.error(expression.pos, "K244",
                    "Struct '" + definition->name + "' expects " +
                        std::to_string(definition->fields.size()) +
                        " field value(s), but got " +
                        std::to_string(expression.arguments.size()) + ".",
                    "Pass one argument per field, in declaration order.");
        } else {
            const auto functionIt = functionArities_.find(expression.text);
            if (functionIt == functionArities_.end()) {
                if ((expression.text == "read" || expression.text == "write") &&
                    !processModuleActive_)
                    diagnostics_.error(expression.pos, "K235",
                        expression.text + " needs an array or #use process.",
                        "Pass an array as the first argument, or add #use process for memory reads.");
                else if (isProcessBuiltinName(expression.text))
                    diagnostics_.error(expression.pos, "K229",
                        "'" + expression.text + "' requires the process module.",
                        "Add #use process at the top of the file to use process functions.");
                else if (isDrawBuiltinName(expression.text))
                    diagnostics_.error(expression.pos, "K231",
                        "'" + expression.text + "' requires the draw module.",
                        "Add #use draw at the top of the file to use draw and color.");
                else
                    diagnostics_.error(expression.pos, "K209", "Unknown function '" + expression.text + "'.",
                                       "Check the function spelling or declare the function.");
            } else if (functionIt->second != expression.arguments.size()) {
                diagnostics_.error(expression.pos, "K210", "Function '" + expression.text +
                    "' expects " + std::to_string(functionIt->second) + " argument(s), but got " +
                    std::to_string(expression.arguments.size()) + ".",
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
            const bool fromNumber = from == ValueType::Unknown || numeric(from);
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
            !numeric(expression.arguments.front()->type))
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
                !numeric(expression.arguments[1]->type))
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
            !numeric(expression.arguments.front()->type))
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
                    "Add #use process at the top of the file to use process functions.");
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
        if (expression.text == "sys.args" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            !numeric(expression.arguments.front()->type))
            diagnostics_.error(expression.pos, "K218",
                "sys.args expects a numeric argument index.",
                "Pass an argument position starting at 0, for example sys.args(1).");
        if (expression.text == "env.get" && !expression.arguments.empty() &&
            expression.arguments.front()->type != ValueType::Unknown &&
            expression.arguments.front()->type != ValueType::String)
            diagnostics_.error(expression.pos, "K246",
                "env.get expects an environment variable name string.",
                "Pass the name as a string, for example \"PATH\".");
        if (expression.text == "rand.int" && expression.arguments.size() >= 2) {
            for (std::size_t i = 0; i < 2; ++i) {
                if (!numeric(expression.arguments[i]->type) &&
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
                if (argument->type != ValueType::Unknown && !numeric(argument->type))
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
        if (expression.type == ValueType::Unknown)
            diagnostics_.error(expression.pos, "K236",
                "Array elements must share one type (all integers, all floats, or all strings).",
                "Do not mix incompatible values in one array literal.");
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
            expression.left->type != ValueType::Array)
            diagnostics_.error(expression.pos, "K250",
                "Indexing requires an array.",
                "Write nums[0], or create an array with [1, 2, 3] / array(n).");
        if (expression.right->type != ValueType::Unknown &&
            expression.right->type != ValueType::Integer)
            diagnostics_.error(expression.pos, "K250",
                "Array index must be an integer.",
                "Write nums[i] with an integer index.");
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
                        expression.left->structName + "'.",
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
                    "Bitwise operator " + expression.text + " requires integer operands.",
                    left == ValueType::Float || right == ValueType::Float
                        ? "Convert with int(value) first; bit operations are not defined on floats."
                        : "Use integers or addresses with & | ^ << >> >>>.");
        } else if (logical) {
            if ((left != ValueType::Unknown && !numeric(left)) ||
                (right != ValueType::Unknown && !numeric(right)))
                diagnostics_.error(expression.pos, "K238",
                    expression.text + " requires numeric operands.",
                    "Use integer or float conditions; zero is false, non-zero is true.");
        } else if (comparison && left == ValueType::String && right == ValueType::String) {
            return;
        } else if ((left == ValueType::String || right == ValueType::String) ||
            (left == ValueType::Struct || right == ValueType::Struct) ||
            (left == ValueType::Array || right == ValueType::Array) ||
            (left == ValueType::Map || right == ValueType::Map) ||
            ((left == ValueType::Pointer || right == ValueType::Pointer) && !pointerArithmetic && !comparison)) {
            diagnostics_.error(expression.pos, "K219", "This operator is not defined for the operand types.",
                               "Use numeric values for arithmetic; strings, arrays, structs and raw addresses are not general numbers.");
        }
        if (expression.text == "%" && (left == ValueType::Float || right == ValueType::Float))
            diagnostics_.error(expression.pos, "K222", "The remainder operator requires integer operands.",
                               "Use integer values with % or use / for floating-point division.");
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
                    if (statement->expression->type == ValueType::Map)
                        diagnostics_.error(statement->pos, "K268",
                            "A map cannot be stored in a list, struct or other map yet.",
                            "Keep the map in its own variable.");
                    if (statement->target->kind == Expr::Kind::Index) {
                        if (statement->target->left->type == ValueType::Map)
                            checkMapValue(*statement->target->left, *statement->expression);
                        if (statement->target->left &&
                            statement->target->left->type == ValueType::Array) {
                            const auto expected = statement->target->type;
                            const auto actual = statement->expression->type;
                            if (!compatible(expected, actual) &&
                                expected != ValueType::Unknown && actual != ValueType::Unknown)
                                diagnostics_.error(statement->pos, "K217",
                                    "Array element is assigned incompatible value types.",
                                    "Keep every element of this array the same type.");
                        }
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
                                findStruct(statement->target->left->structName)) {
                            const auto expected = definition->fieldTypes[
                                static_cast<std::size_t>(statement->target->fieldIndex)];
                            if (!compatible(expected, statement->expression->type))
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
                const auto expected = slot == function.slots.end()
                    ? ValueType::Unknown
                    : function.slotTypes[static_cast<std::size_t>(slot->second)];
                const auto actual = statement->expression->type;
                const bool otherElements = expected == ValueType::Array &&
                    actual == ValueType::Array && slot != function.slots.end() &&
                    differentElements(
                        function.slotElementTypes[static_cast<std::size_t>(slot->second)],
                        statement->expression->elementType);
                const bool otherMap = expected == ValueType::Map && actual == ValueType::Map &&
                    (differentElements(
                         function.slotElementTypes[static_cast<std::size_t>(slot->second)],
                         statement->expression->elementType) ||
                     (!statement->expression->structName.empty() &&
                      statement->expression->structName !=
                          function.slotStructNames[static_cast<std::size_t>(slot->second)]));
                if (!compatible(expected, actual) || otherElements || otherMap)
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
                    const Expr& value = *statement->expression;
                    const bool otherMap = value.type == ValueType::Map &&
                        (differentElements(function.returnElementType, value.elementType) ||
                         (!value.structName.empty() &&
                          value.structName != function.returnStructName));
                    if (!compatible(function.returnType, value.type) || otherMap)
                        diagnostics_.error(statement->pos, "K220", "Return value does not match this function's inferred return type.",
                                           "Return a consistent value type from every return path.");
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
