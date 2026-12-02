#include "native_ir.hpp"
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace kith::native {
namespace {
struct Type {
    Kind kind = Kind::I64;
    std::int64_t size = 8;
    std::int64_t element = 8;
    bool array = false;
};

bool nameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$' ||
        c == '-';
}

class Cursor {
public:
    explicit Cursor(const std::string& text) : text_(text) {}

    void skip() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t')) ++at_;
    }
    bool end() {
        skip();
        return at_ >= text_.size() || text_[at_] == ';';
    }
    char peek() {
        skip();
        return at_ < text_.size() ? text_[at_] : '\0';
    }
    bool take(char c) {
        if (peek() != c) return false;
        ++at_;
        return true;
    }
    bool takeWord(const char* word) {
        skip();
        const std::size_t length = std::strlen(word);
        if (text_.compare(at_, length, word) != 0) return false;
        if (at_ + length < text_.size() && nameChar(text_[at_ + length])) return false;
        at_ += length;
        return true;
    }
    std::string word() {
        skip();
        const std::size_t start = at_;
        while (at_ < text_.size() && nameChar(text_[at_])) ++at_;
        return text_.substr(start, at_ - start);
    }
    std::string name() {
        skip();
        if (at_ < text_.size() && text_[at_] == '"') {
            const std::size_t close = text_.find('"', at_ + 1);
            const std::string result = text_.substr(at_ + 1, close - at_ - 1);
            at_ = close + 1;
            return result;
        }
        return word();
    }
    std::string rest() {
        skip();
        return text_.substr(at_);
    }
    std::size_t& at() { return at_; }
    const std::string& text() const { return text_; }

private:
    const std::string& text_;
    std::size_t at_ = 0;
};

bool isFlag(const std::string& word) {
    static const char* const flags[] = {"nsw", "nuw", "exact", "disjoint", "fast", "nnan",
                                        "ninf", "nsz", "arcp", "contract", "afn", "reassoc",
                                        "inbounds", "nneg", "samesign"};
    for (const char* flag : flags)
        if (word == flag) return true;
    return false;
}

bool isAttribute(const std::string& word) {
    static const char* const attributes[] = {"noundef", "nonnull", "signext", "zeroext",
                                             "inreg", "noalias", "nocapture", "readonly",
                                             "writeonly", "returned", "fastcc", "ccc",
                                             "tail", "musttail", "notail", "dso_local"};
    for (const char* attribute : attributes)
        if (word == attribute) return true;
    return false;
}

class ModuleParser {
public:
    ModuleParser(Module& module, std::string& error) : module_(module), error_(error) {}

    bool run(const std::string& text) {
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line)) {
            ++lineNumber_;
            if (!error_.empty()) return false;
            if (line.empty() || line[0] == ';' || line[0] == '!') continue;
            if (function_) {
                if (line == "}") {
                    finishFunction();
                    continue;
                }
                parseBodyLine(line);
                continue;
            }
            if (line.rfind("define ", 0) == 0) {
                startFunction(line);
            } else if (line[0] == '@') {
                parseGlobal(line);
            }
        }
        return error_.empty();
    }

private:
    void fail(const std::string& message) {
        if (error_.empty())
            error_ = "native backend: line " + std::to_string(lineNumber_) + ": " + message;
    }

    Type parseType(Cursor& c) {
        Type type;
        if (c.take('[')) {
            const std::int64_t count = std::strtoll(c.word().c_str(), nullptr, 10);
            if (!c.takeWord("x")) fail("expected x in array type");
            const Type inner = parseType(c);
            if (!c.take(']')) fail("expected ] in array type");
            type.kind = Kind::I64;
            type.size = count * inner.size;
            type.element = inner.size;
            type.array = true;
            return type;
        }
        const std::string word = c.word();
        if (word == "i1") type.kind = Kind::I1;
        else if (word == "i8") type.kind = Kind::I8;
        else if (word == "i16") type.kind = Kind::I16;
        else if (word == "i32") type.kind = Kind::I32;
        else if (word == "i64" || word == "ptr") type.kind = Kind::I64;
        else if (word == "double") type.kind = Kind::F64;
        else if (word == "float") type.kind = Kind::F32;
        else if (word == "void") type.kind = Kind::Void;
        else fail("unknown type '" + word + "'");
        type.size = byteSize(type.kind);
        if (type.kind == Kind::I1) type.size = 1;
        type.element = type.size;
        return type;
    }

    int reg(const std::string& name) {
        const auto found = regs_.find(name);
        if (found != regs_.end()) return found->second;
        const int index = function_->newReg(Kind::I64);
        regs_.emplace(name, index);
        return index;
    }

    int define(const std::string& name, Kind kind) {
        const int index = reg(name);
        function_->regKinds[static_cast<std::size_t>(index)] = kind;
        return index;
    }

    int block(const std::string& name) {
        const auto found = blocks_.find(name);
        if (found != blocks_.end()) return found->second;
        function_->blocks.push_back({name, {}});
        const int index = static_cast<int>(function_->blocks.size()) - 1;
        blocks_.emplace(name, index);
        return index;
    }

    std::int64_t floatBits(const std::string& token, Kind kind) {
        double value = 0;
        if (token.rfind("0x", 0) == 0 || token.rfind("0X", 0) == 0) {
            std::uint64_t bits = std::strtoull(token.c_str() + 2, nullptr, 16);
            std::memcpy(&value, &bits, sizeof value);
        } else {
            value = std::strtod(token.c_str(), nullptr);
        }
        if (kind == Kind::F32) {
            const float narrow = static_cast<float>(value);
            std::uint32_t bits = 0;
            std::memcpy(&bits, &narrow, sizeof bits);
            return static_cast<std::int64_t>(bits);
        }
        std::int64_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        return bits;
    }

    std::int64_t constantIndices(Cursor& c, const Type& base) {
        std::int64_t offset = 0;
        bool first = true;
        while (c.take(',')) {
            parseType(c);
            const std::int64_t index = std::strtoll(c.word().c_str(), nullptr, 10);
            offset += index * (first ? base.size : base.element);
            first = false;
        }
        return offset;
    }

    Value parseValue(Cursor& c, Kind kind) {
        const char next = c.peek();
        if (next == '%') {
            c.take('%');
            return Value::ofReg(reg(c.name()));
        }
        if (next == '@') {
            c.take('@');
            return Value::ofSymbol(module_.symbol(c.name()), 0);
        }
        if (c.takeWord("getelementptr")) {
            c.takeWord("inbounds");
            if (!c.take('(')) fail("expected ( in constant expression");
            const Type base = parseType(c);
            c.take(',');
            parseType(c);
            Value pointer = parseValue(c, Kind::I64);
            pointer.number += constantIndices(c, base);
            c.take(')');
            return pointer;
        }
        if (c.takeWord("inttoptr") || c.takeWord("ptrtoint") || c.takeWord("bitcast")) {
            c.take('(');
            const Type from = parseType(c);
            Value inner = parseValue(c, from.kind);
            c.takeWord("to");
            parseType(c);
            c.take(')');
            return inner;
        }
        if (c.takeWord("true")) return Value::ofConst(1);
        if (c.takeWord("false") || c.takeWord("null") || c.takeWord("undef") ||
            c.takeWord("poison") || c.takeWord("zeroinitializer"))
            return Value::ofConst(0);
        const std::string token = c.word();
        if (token.empty()) {
            fail("expected a value");
            return Value::ofConst(0);
        }
        if (isFloat(kind)) return Value::ofConst(floatBits(token, kind));
        return Value::ofConst(std::strtoll(token.c_str(), nullptr, 10));
    }

    Value parseTypedValue(Cursor& c, Kind& kind) {
        const Type type = parseType(c);
        kind = type.kind;
        while (true) {
            const std::size_t saved = c.at();
            const std::string word = c.word();
            if (!word.empty() && isAttribute(word)) continue;
            c.at() = saved;
            break;
        }
        return parseValue(c, kind);
    }

    void skipFlags(Cursor& c) {
        while (true) {
            const std::size_t saved = c.at();
            const std::string word = c.word();
            if (!word.empty() && isFlag(word)) continue;
            c.at() = saved;
            return;
        }
    }

    Alias aliasOf(Cursor& c) {
        const std::string rest = c.rest();
        const std::size_t tag = rest.find("!tbaa !");
        if (tag == std::string::npos) return Alias::Unknown;
        const int number = std::atoi(rest.c_str() + tag + 7);
        if (number == 2) return Alias::Header;
        if (number == 4) return Alias::Item;
        if (number == 6) return Alias::Field;
        return Alias::Unknown;
    }

    void add(Inst inst) {
        function_->blocks[static_cast<std::size_t>(current_)].insts.push_back(std::move(inst));
    }

    void startFunction(const std::string& line) {
        Cursor c(line);
        c.takeWord("define");
        while (true) {
            const std::size_t saved = c.at();
            const std::string word = c.word();
            if (word == "internal" || word == "hidden" || word == "private" || word == "dso_local" ||
                word == "fastcc" || word == "ccc" || word == "noundef" || word == "zeroext" ||
                word == "signext")
                continue;
            c.at() = saved;
            break;
        }
        module_.functions.emplace_back();
        function_ = &module_.functions.back();
        regs_.clear();
        blocks_.clear();
        const Type result = parseType(c);
        function_->result = result.kind;
        if (!c.take('@')) fail("expected function name");
        function_->name = c.name();
        module_.symbol(function_->name);
        c.take('(');
        while (!c.take(')')) {
            Kind kind = Kind::I64;
            const Type type = parseType(c);
            kind = type.kind;
            while (c.peek() != '%' && c.peek() != ',' && c.peek() != ')' && !c.end()) c.word();
            if (c.take('%')) {
                const int index = define(c.name(), kind);
                function_->params.push_back(index);
                function_->paramKinds.push_back(kind);
            }
            c.take(',');
            if (c.end()) break;
        }
        current_ = -1;
    }

    void finishFunction() {
        promoteSlots();
        function_ = nullptr;
    }

    void parseBodyLine(const std::string& line) {
        if (line[0] != ' ' && line.back() == ':') {
            current_ = block(line.substr(0, line.size() - 1));
            return;
        }
        if (current_ < 0) current_ = block("entry");
        Cursor c(line);
        if (c.end()) return;
        std::string target;
        if (c.peek() == '%') {
            c.take('%');
            target = c.name();
            if (!c.take('=')) fail("expected = after %" + target);
        }
        std::string op = c.word();
        while (op == "tail" || op == "musttail" || op == "notail") op = c.word();
        if (op == "call") return parseCall(c, target);
        if (op == "load") return parseLoad(c, target);
        if (op == "store") return parseStore(c);
        if (op == "getelementptr") return parseAddress(c, target);
        if (op == "alloca") return parseAlloca(c, target);
        if (op == "br") return parseBranch(c);
        if (op == "ret") return parseReturn(c);
        if (op == "unreachable") {
            Inst inst;
            inst.op = Op::Unreachable;
            return add(inst);
        }
        if (op == "icmp" || op == "fcmp") return parseCompare(c, target, op == "fcmp");
        if (op == "select") return parseSelect(c, target);
        if (op == "phi") return parsePhi(c, target);
        if (op == "fneg") {
            skipFlags(c);
            Inst inst;
            inst.op = Op::FNeg;
            inst.a = parseTypedValue(c, inst.kind);
            inst.dst = define(target, inst.kind);
            return add(inst);
        }
        if (parseCast(c, op, target)) return;
        parseBinary(c, op, target);
    }

    void parseBinary(Cursor& c, const std::string& op, const std::string& target) {
        static const std::pair<const char*, Op> table[] = {
            {"add", Op::Add}, {"sub", Op::Sub}, {"mul", Op::Mul}, {"sdiv", Op::SDiv},
            {"srem", Op::SRem}, {"udiv", Op::UDiv}, {"urem", Op::URem}, {"and", Op::And},
            {"or", Op::Or}, {"xor", Op::Xor}, {"shl", Op::Shl}, {"lshr", Op::LShr},
            {"ashr", Op::AShr}, {"fadd", Op::FAdd}, {"fsub", Op::FSub}, {"fmul", Op::FMul},
            {"fdiv", Op::FDiv}};
        Inst inst;
        bool known = false;
        for (const auto& [name, code] : table)
            if (op == name) {
                inst.op = code;
                known = true;
            }
        if (!known) return fail("unsupported instruction '" + op + "'");
        skipFlags(c);
        inst.a = parseTypedValue(c, inst.kind);
        c.take(',');
        inst.b = parseValue(c, inst.kind);
        inst.dst = define(target, inst.kind);
        add(inst);
    }

    bool parseCast(Cursor& c, const std::string& op, const std::string& target) {
        static const char* const casts[] = {"zext", "sext", "trunc", "sitofp", "uitofp", "fptosi",
                                            "fptoui", "fpext", "fptrunc", "bitcast",
                                            "ptrtoint", "inttoptr"};
        bool cast = false;
        for (const char* name : casts) cast = cast || op == name;
        if (!cast) return false;
        skipFlags(c);
        Inst inst;
        inst.a = parseTypedValue(c, inst.from);
        c.takeWord("to");
        inst.kind = parseType(c).kind;
        if (op == "zext") inst.op = Op::ZExt;
        else if (op == "sext") inst.op = Op::SExt;
        else if (op == "trunc") inst.op = Op::Trunc;
        else if (op == "sitofp" || op == "uitofp") inst.op = Op::SIToFP;
        else if (op == "fptosi" || op == "fptoui") inst.op = Op::FPToSI;
        else if (op == "fpext") inst.op = Op::FPExt;
        else if (op == "fptrunc") inst.op = Op::FPTrunc;
        else if (op == "bitcast" && isFloat(inst.kind) && !isFloat(inst.from)) inst.op = Op::BitsToFloat;
        else if (op == "bitcast" && !isFloat(inst.kind) && isFloat(inst.from)) inst.op = Op::FloatToBits;
        else inst.op = Op::Copy;
        if (inst.op == Op::Copy) inst.kind = inst.from = Kind::I64;
        inst.dst = define(target, inst.kind);
        add(inst);
        return true;
    }

    Cond compareCondition(const std::string& word, bool floating) {
        if (!floating) {
            static const std::pair<const char*, Cond> table[] = {
                {"eq", Cond::Eq}, {"ne", Cond::Ne}, {"slt", Cond::SLt}, {"sle", Cond::SLe},
                {"sgt", Cond::SGt}, {"sge", Cond::SGe}, {"ult", Cond::ULt}, {"ule", Cond::ULe},
                {"ugt", Cond::UGt}, {"uge", Cond::UGe}};
            for (const auto& [name, cond] : table)
                if (word == name) return cond;
        } else {
            static const std::pair<const char*, Cond> table[] = {
                {"oeq", Cond::OEq}, {"one", Cond::ONe}, {"olt", Cond::OLt}, {"ole", Cond::OLe},
                {"ogt", Cond::OGt}, {"oge", Cond::OGe}, {"ueq", Cond::UEq}, {"une", Cond::UNe},
                {"ult", Cond::ULtF}, {"ule", Cond::ULeF}, {"ugt", Cond::UGtF},
                {"uge", Cond::UGeF}, {"ord", Cond::Ord}, {"uno", Cond::Uno}};
            for (const auto& [name, cond] : table)
                if (word == name) return cond;
        }
        fail("unknown comparison '" + word + "'");
        return Cond::Eq;
    }

    void parseCompare(Cursor& c, const std::string& target, bool floating) {
        skipFlags(c);
        Inst inst;
        inst.op = floating ? Op::FCmp : Op::ICmp;
        inst.cond = compareCondition(c.word(), floating);
        inst.a = parseTypedValue(c, inst.from);
        c.take(',');
        inst.b = parseValue(c, inst.from);
        inst.kind = inst.from;
        inst.dst = define(target, Kind::I1);
        add(inst);
    }

    void parseSelect(Cursor& c, const std::string& target) {
        Inst inst;
        inst.op = Op::Select;
        Kind ignored = Kind::I1;
        inst.a = parseTypedValue(c, ignored);
        c.take(',');
        inst.b = parseTypedValue(c, inst.kind);
        c.take(',');
        Kind other = inst.kind;
        inst.c = parseTypedValue(c, other);
        inst.dst = define(target, inst.kind);
        add(inst);
    }

    void parsePhi(Cursor& c, const std::string& target) {
        Inst inst;
        inst.op = Op::Phi;
        inst.kind = parseType(c).kind;
        do {
            if (!c.take('[')) return fail("expected [ in phi");
            const Value value = parseValue(c, inst.kind);
            c.take(',');
            c.take('%');
            const int from = block(c.name());
            c.take(']');
            inst.incoming.emplace_back(from, value);
        } while (c.take(','));
        inst.dst = define(target, inst.kind);
        add(inst);
    }

    void parseCall(Cursor& c, const std::string& target) {
        while (true) {
            const std::size_t saved = c.at();
            const std::string word = c.word();
            if (!word.empty() && isAttribute(word)) continue;
            c.at() = saved;
            break;
        }
        Inst inst;
        inst.op = Op::Call;
        inst.kind = parseType(c).kind;
        if (c.peek() == '(') {
            c.take('(');
            while (!c.take(')')) {
                if (c.take('.')) continue;
                if (c.take(',')) continue;
                parseType(c);
                if (c.end()) return fail("unterminated function type");
            }
            inst.variadic = true;
        }
        if (c.takeWord("asm")) {
            c.takeWord("sideeffect");
            for (int text = 0; text < 2; ++text) {
                c.take(',');
                if (c.peek() != '"') return fail("expected inline assembly text");
                const std::size_t close = c.text().find('"', c.at() + 1);
                c.at() = close + 1;
            }
            Inst opaque;
            opaque.op = Op::Opaque;
            opaque.kind = inst.kind;
            c.take('(');
            Kind ignored = inst.kind;
            opaque.a = parseTypedValue(c, ignored);
            c.take(')');
            opaque.dst = define(target, inst.kind);
            return add(opaque);
        }
        inst.callee = parseValue(c, Kind::I64);
        if (!c.take('(')) return fail("expected ( in call");
        while (!c.take(')')) {
            Kind kind = Kind::I64;
            inst.args.push_back(parseTypedValue(c, kind));
            inst.argKinds.push_back(kind);
            c.take(',');
            if (c.end()) return fail("unterminated call");
        }
        if (inst.callee.isSymbol() &&
            module_.symbols[static_cast<std::size_t>(inst.callee.symbol)] ==
                "llvm.fptosi.sat.i64.f64") {
            Inst convert;
            convert.op = Op::FPToSISat;
            convert.kind = Kind::I64;
            convert.from = Kind::F64;
            convert.a = inst.args.front();
            convert.dst = define(target, Kind::I64);
            return add(convert);
        }
        if (inst.kind != Kind::Void && !target.empty()) inst.dst = define(target, inst.kind);
        add(inst);
    }

    Memory pointer(Cursor& c) {
        Memory memory;
        memory.base = parseValue(c, Kind::I64);
        return memory;
    }

    void parseLoad(Cursor& c, const std::string& target) {
        c.takeWord("volatile");
        Inst inst;
        inst.op = Op::Load;
        inst.kind = parseType(c).kind;
        c.take(',');
        parseType(c);
        inst.memory = pointer(c);
        inst.alias = aliasOf(c);
        inst.dst = define(target, inst.kind);
        add(inst);
    }

    void parseStore(Cursor& c) {
        c.takeWord("volatile");
        Inst inst;
        inst.op = Op::Store;
        inst.c = parseTypedValue(c, inst.kind);
        c.take(',');
        parseType(c);
        inst.memory = pointer(c);
        inst.alias = aliasOf(c);
        add(inst);
    }

    void parseAddress(Cursor& c, const std::string& target) {
        skipFlags(c);
        const Type base = parseType(c);
        c.take(',');
        parseType(c);
        Value current = parseValue(c, Kind::I64);
        bool first = true;
        std::int64_t disp = 0;
        while (c.take(',')) {
            parseType(c);
            const Value index = parseValue(c, Kind::I64);
            const std::int64_t size = first ? base.size : base.element;
            first = false;
            if (index.isConst()) {
                disp += index.number * size;
                continue;
            }
            Inst step;
            step.op = Op::Address;
            step.memory.base = current;
            if (size == 1 || size == 2 || size == 4 || size == 8) {
                step.memory.index = index;
                step.memory.scale = static_cast<int>(size);
            } else {
                Inst scaled;
                scaled.op = Op::Mul;
                scaled.a = index;
                scaled.b = Value::ofConst(size);
                scaled.dst = function_->newReg(Kind::I64);
                add(scaled);
                step.memory.index = Value::ofReg(scaled.dst);
                step.memory.scale = 1;
            }
            step.memory.disp = disp;
            disp = 0;
            step.dst = function_->newReg(Kind::I64);
            add(step);
            current = Value::ofReg(step.dst);
        }
        Inst result;
        result.op = Op::Address;
        result.memory.base = current;
        result.memory.disp = disp;
        result.dst = define(target, Kind::I64);
        add(result);
    }

    void parseAlloca(Cursor& c, const std::string& target) {
        const Type type = parseType(c);
        Inst inst;
        inst.op = Op::Frame;
        inst.kind = type.array ? Kind::Void : type.kind;
        inst.memory.disp = static_cast<std::int64_t>(function_->frameSlots.size());
        function_->frameSlots.push_back(type.size < 8 ? 8 : (type.size + 7) / 8 * 8);
        inst.dst = define(target, Kind::I64);
        add(inst);
    }

    void parseBranch(Cursor& c) {
        Inst inst;
        if (c.takeWord("label")) {
            c.take('%');
            inst.op = Op::Jump;
            inst.target = block(c.name());
            return add(inst);
        }
        Kind kind = Kind::I1;
        inst.op = Op::Branch;
        inst.a = parseTypedValue(c, kind);
        c.take(',');
        c.takeWord("label");
        c.take('%');
        inst.target = block(c.name());
        c.take(',');
        c.takeWord("label");
        c.take('%');
        inst.other = block(c.name());
        add(inst);
    }

    void parseReturn(Cursor& c) {
        Inst inst;
        inst.op = Op::Ret;
        if (c.takeWord("void")) {
            inst.kind = Kind::Void;
            return add(inst);
        }
        inst.a = parseTypedValue(c, inst.kind);
        add(inst);
    }

    void promoteSlots() {
        Function& f = *function_;
        const std::size_t count = f.regKinds.size();
        std::vector<int> slotOf(count, -1);
        std::vector<Kind> access(count, Kind::Void);
        std::vector<bool> promotable(count, false);
        for (const auto& block : f.blocks)
            for (const auto& inst : block.insts)
                if (inst.op == Op::Frame && inst.kind != Kind::Void) {
                    promotable[static_cast<std::size_t>(inst.dst)] = true;
                    access[static_cast<std::size_t>(inst.dst)] = inst.kind;
                }
        const auto escape = [&](const Value& value) {
            if (value.isReg()) promotable[static_cast<std::size_t>(value.reg)] = false;
        };
        for (const auto& block : f.blocks)
            for (const auto& inst : block.insts) {
                const bool direct = (inst.op == Op::Load || inst.op == Op::Store) &&
                    inst.memory.base.isReg() && inst.memory.index.isNone() &&
                    inst.memory.disp == 0;
                if (direct) {
                    const auto slot = static_cast<std::size_t>(inst.memory.base.reg);
                    if (promotable[slot] && access[slot] != inst.kind) promotable[slot] = false;
                } else {
                    escape(inst.memory.base);
                }
                escape(inst.memory.index);
                escape(inst.a);
                escape(inst.b);
                escape(inst.c);
                escape(inst.callee);
                for (const auto& arg : inst.args) escape(arg);
                for (const auto& [from, value] : inst.incoming) escape(value);
            }
        for (auto& block : f.blocks)
            for (auto& inst : block.insts) {
                if (inst.op == Op::Frame && inst.dst >= 0 &&
                    promotable[static_cast<std::size_t>(inst.dst)]) {
                    f.regKinds[static_cast<std::size_t>(inst.dst)] = inst.kind;
                    inst = Inst{};
                    continue;
                }
                const bool direct = (inst.op == Op::Load || inst.op == Op::Store) &&
                    inst.memory.base.isReg() &&
                    promotable[static_cast<std::size_t>(inst.memory.base.reg)];
                if (!direct) continue;
                const int variable = inst.memory.base.reg;
                Inst copy;
                copy.op = Op::Copy;
                copy.kind = inst.kind;
                if (inst.op == Op::Load) {
                    copy.dst = inst.dst;
                    copy.a = Value::ofReg(variable);
                } else {
                    copy.dst = variable;
                    copy.a = inst.c;
                }
                inst = copy;
            }
        for (auto& block : f.blocks) {
            std::vector<Inst> kept;
            kept.reserve(block.insts.size());
            for (auto& inst : block.insts)
                if (inst.op != Op::Nop) kept.push_back(std::move(inst));
            block.insts = std::move(kept);
        }
    }

    void parseGlobal(const std::string& line) {
        Cursor c(line);
        c.take('@');
        const std::string name = c.name();
        c.take('=');
        bool writable = false;
        while (true) {
            const std::string word = c.word();
            if (word == "constant") break;
            if (word == "global") {
                writable = true;
                break;
            }
            if (word.empty()) return fail("bad global definition");
        }
        DataItem item;
        item.symbol = module_.symbol(name);
        item.writable = writable;
        const Type type = parseType(c);
        item.size = static_cast<std::uint64_t>(type.size);
        item.align = 8;
        if (c.peek() == 'c' && c.text().compare(c.at(), 2, "c\"") == 0) {
            c.at() += 2;
            const std::string& text = c.text();
            std::size_t& at = c.at();
            while (at < text.size() && text[at] != '"') {
                if (text[at] == '\\' && at + 2 < text.size()) {
                    item.bytes.push_back(static_cast<std::uint8_t>(
                        std::strtol(text.substr(at + 1, 2).c_str(), nullptr, 16)));
                    at += 3;
                } else {
                    item.bytes.push_back(static_cast<std::uint8_t>(text[at++]));
                }
            }
            ++at;
            item.align = 1;
        } else if (c.takeWord("zeroinitializer")) {
        } else {
            const Value value = parseValue(c, type.kind);
            std::int64_t number = value.number;
            item.bytes.resize(static_cast<std::size_t>(type.size));
            std::memcpy(item.bytes.data(), &number,
                        std::min<std::size_t>(sizeof number, item.bytes.size()));
        }
        const std::string tail = c.rest();
        const std::size_t align = tail.find("align ");
        if (align != std::string::npos) item.align = std::atoi(tail.c_str() + align + 6);
        if (item.align < 1) item.align = 1;
        module_.data.push_back(std::move(item));
    }

    Module& module_;
    std::string& error_;
    Function* function_ = nullptr;
    std::unordered_map<std::string, int> regs_;
    std::unordered_map<std::string, int> blocks_;
    int current_ = -1;
    int lineNumber_ = 0;
};
}

bool parseModule(const std::string& text, Module& module, std::string& error) {
    module.functions.reserve(text.size() / 2000 + 16);
    return ModuleParser(module, error).run(text);
}
}
