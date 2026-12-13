#include "parser.hpp"
#include "ast_walk.hpp"
#include <algorithm>
#include <utility>

namespace kith {
namespace {
bool isMapMethod(const std::string& method) {
    return method == ".has" || method == ".get" || method == ".remove" ||
        method == ".keys" || method == ".values";
}

bool isModuleName(const std::string& name) {
    static const char* const modules[] = {
        "output", "input", "string", "array", "math", "memory", "file", "env", "rand", "time",
        "sys", "os", "net", "process", "draw", "proj", "compiler", "map", "_kith"
    };
    for (const char* module : modules)
        if (name == module) return true;
    return false;
}

bool formatDigits(const std::string& spec, std::size_t& at, std::int64_t& value) {
    const std::size_t start = at;
    value = 0;
    while (at < spec.size() && spec[at] >= '0' && spec[at] <= '9') {
        value = value * 10 + (spec[at] - '0');
        if (value > 4096) return false;
        ++at;
    }
    return at > start;
}

bool readFormat(const std::string& spec, std::int64_t& flags, std::int64_t& digits,
                std::int64_t& width) {
    flags = 0;
    digits = -1;
    width = 0;
    std::size_t at = 0;
    if (at < spec.size() && (spec[at] == '<' || spec[at] == '>' || spec[at] == '^')) {
        flags |= spec[at] == '<' ? 1 : spec[at] == '>' ? 2 : 3;
        ++at;
    }
    if (at < spec.size() && spec[at] == '#') {
        flags |= 16;
        ++at;
    }
    if (at < spec.size() && spec[at] == '0') {
        flags |= 4;
        ++at;
    }
    if (at < spec.size() && spec[at] >= '1' && spec[at] <= '9' &&
        !formatDigits(spec, at, width))
        return false;
    if (at < spec.size() && spec[at] == ',') {
        flags |= 8;
        ++at;
    }
    if (at < spec.size() && spec[at] == '.') {
        ++at;
        if (!formatDigits(spec, at, digits)) return false;
    }
    if (at < spec.size()) {
        static const std::string kinds = "dxXbof%";
        const std::size_t kind = kinds.find(spec[at]);
        if (kind == std::string::npos) return false;
        flags |= static_cast<std::int64_t>(kind + 1) << 8;
        ++at;
    }
    return at == spec.size() && !spec.empty();
}

std::size_t formatColon(const std::string& inner) {
    int depth = 0;
    std::size_t found = std::string::npos;
    for (std::size_t at = 0; at < inner.size(); ++at) {
        const char c = inner[at];
        if (c == '"') {
            ++at;
            while (at < inner.size() && inner[at] != '"') at += inner[at] == '\\' ? 2 : 1;
        } else if (c == '(' || c == '[' || c == '{') {
            ++depth;
        } else if (c == ')' || c == ']' || c == '}') {
            --depth;
        } else if (c == ':' && depth == 0) {
            found = at;
        }
    }
    return found;
}
}

Parser::Parser(std::string file, std::string source, Diagnostics& diagnostics,
               int baseLine, int baseColumn)
    : file_(std::move(file)), diagnostics_(diagnostics) {
    Lexer lexer(file_, std::move(source), diagnostics_, baseLine, baseColumn);
    tokens_ = lexer.scan();
}

const Token& Parser::peek(int lookahead) const {
    const auto at = current_ + static_cast<std::size_t>(lookahead);
    return tokens_[at < tokens_.size() ? at : tokens_.size() - 1];
}

bool Parser::check(TokenKind kind) const { return peek().kind == kind; }

bool Parser::match(TokenKind kind) {
    if (!check(kind)) return false;
    ++current_;
    return true;
}

Token Parser::consume(TokenKind kind, const std::string& message) {
    if (check(kind)) return tokens_[current_++];
    diagnostics_.error(peek().pos, "K101", message,
                       "Check the nearby syntax and make sure every block is closed.");
    return Token{kind, "", peek().pos, 0};
}

bool Parser::takesName(TokenKind kind) const {
    switch (kind) {
        case TokenKind::Identifier:
        case TokenKind::Func:
        case TokenKind::Struct:
        case TokenKind::Fixed:
        case TokenKind::If:
        case TokenKind::Elif:
        case TokenKind::Else:
        case TokenKind::While:
        case TokenKind::For:
        case TokenKind::Repeat:
        case TokenKind::Match:
        case TokenKind::Global:
        case TokenKind::Free:
        case TokenKind::Break:
        case TokenKind::Continue:
        case TokenKind::Return:
        case TokenKind::True:
        case TokenKind::False:
            return true;
        default:
            return false;
    }
}

Token Parser::consumeName(const std::string& message) {
    if (takesName(peek().kind)) return tokens_[current_++];
    diagnostics_.error(peek().pos, "K101", message,
                       "Check the nearby syntax and make sure every block is closed.");
    return Token{TokenKind::Identifier, "", peek().pos, 0};
}

void Parser::skipNewlines() {
    while (match(TokenKind::Newline)) {}
}

Program Parser::parse(bool allowEntry) {
    Program program;
    std::vector<StmtPtr> topLevel;
    SourcePos topLevelPos = peek().pos;
    skipNewlines();
    while (!check(TokenKind::End)) {
        if (check(TokenKind::Directive)) {
            const Token directive = tokens_[current_++];
            if (directive.integer == 1) {
                program.imports.push_back(SourceImport{directive.text, directive.pos});
            } else if (directive.text == "process" || directive.text == "draw" ||
                       directive.text == "net") {
                program.modules[directive.text] = true;
            } else {
                diagnostics_.error(directive.pos, "K010", "Unknown module '" + directive.text + "'.",
                                   "Supported modules are process, draw and net, or #\"./file.kth\".");
            }
            skipNewlines();
            continue;
        }
        if (check(TokenKind::Identifier) && peek().text == "enum" &&
            peek(1).kind == TokenKind::Identifier) {
            if (!topLevel.empty())
                diagnostics_.error(peek().pos, "K112",
                    "An enum declaration cannot follow top-level statements.",
                    "Put your enums, structs and functions at the top of the file and the other statements below them.");
            ++current_;
            parseEnum(program);
            skipNewlines();
            continue;
        }
        if (match(TokenKind::Struct)) {
            if (!topLevel.empty())
                diagnostics_.error(peek().pos, "K112",
                    "A struct declaration cannot follow top-level statements.",
                    "Put your structs and functions at the top of the file and the other statements below them, or wrap the statements in func main().");
            program.structs.push_back(parseStruct(program.functions));
            skipNewlines();
            continue;
        }
        if (match(TokenKind::Func)) {
            if (!topLevel.empty())
                diagnostics_.error(peek().pos, "K112",
                    "A function declaration cannot follow top-level statements.",
                    "Put your structs and functions at the top of the file and the other statements below them, or wrap the statements in func main().");
            Function function = parseFunction();
            if (!allowEntry && function.name == "main")
                diagnostics_.error(function.pos, "K115",
                    "Imported files cannot declare main.",
                    "Keep func main() or top-level statements in the entry file only.");
            program.functions.push_back(std::move(function));
            skipNewlines();
            continue;
        }
        if (check(TokenKind::Fixed)) {
            const std::size_t before = current_;
            StmtPtr declaration = parseSimpleStatement();
            if (declaration->expression && isConstantValue(*declaration->expression)) {
                program.constants.push_back(Constant{declaration->name, declaration->pos,
                                                     std::move(declaration->expression)});
                match(TokenKind::Semicolon);
                skipNewlines();
                continue;
            }
            if (!allowEntry) {
                diagnostics_.error(declaration->pos, "K123",
                    "A fixed value in an imported file must be a compile-time constant.",
                    "Use literals, operators and earlier constants, e.g. fixed LIMIT = 64 * 1024.");
                skipNewlines();
                continue;
            }
            current_ = before;
        }
        if (!allowEntry) {
            diagnostics_.error(peek().pos, "K116",
                "Imported files cannot contain top-level statements.",
                "Move executable statements into a function, or into the entry file.");
            recoverStatement();
            skipNewlines();
            continue;
        }
        while (match(TokenKind::Semicolon)) skipNewlines();
        if (check(TokenKind::End)) break;
        if (topLevel.empty()) topLevelPos = peek().pos;
        const std::size_t before = current_;
        topLevel.push_back(parseStatement());
        collectAssignedNames(*topLevel.back(), topLevelVariables_);
        if (current_ == before) ++current_;
        match(TokenKind::Semicolon);
        skipNewlines();
    }

    if (!topLevel.empty()) {
        bool userMain = false;
        for (const auto& function : program.functions)
            if (function.name == "main") userMain = true;
        if (userMain) {
            diagnostics_.error(topLevelPos, "K113",
                "A program cannot combine top-level statements with func main().",
                "Move the statements into func main() or remove the function.");
        } else {
            Function implicitMain;
            implicitMain.name = "main";
            implicitMain.topLevel = true;
            implicitMain.pos = topLevelPos;
            implicitMain.body = std::move(topLevel);
            program.functions.push_back(std::move(implicitMain));
        }
    }

    if (allowEntry && program.functions.empty())
        diagnostics_.error(peek().pos, "K103", "No functions were declared.",
                           "Add func main() { output.line(\"Hello, Kith!\") }.");
    return program;
}

ExprPtr Parser::parseExpressionOnly() {
    skipNewlines();
    auto result = parseExpression();
    skipNewlines();
    if (!check(TokenKind::End))
        diagnostics_.error(peek().pos, "K104", "Only one value fits inside { } in text.",
                           "Write one value, such as {name} or {price * 2}.");
    return result;
}

Function Parser::parseFunction() {
    Function function;
    function.pos = peek().pos;
    function.name = consume(TokenKind::Identifier, "Expected a function name.").text;
    consume(TokenKind::LeftParen, "Expected ( after the function name.");
    skipNewlines();
    if (!check(TokenKind::RightParen)) {
        do {
            skipNewlines();
            const Token parameter = consume(TokenKind::Identifier, "Expected a parameter name.");
            function.parameters.push_back(parameter.text);
            function.defaults.push_back(parseDefault(parameter, function.defaults));
            skipNewlines();
        } while (match(TokenKind::Comma));
    }
    consume(TokenKind::RightParen, "Expected ) after function parameters.");
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { to start the function body.");
    std::vector<GlobalDecl>* enclosing = globalDecls_;
    globalDecls_ = &function.globalDecls;
    function.body = parseBlock();
    globalDecls_ = enclosing;
    match(TokenKind::Semicolon);
    return function;
}

std::shared_ptr<Expr> Parser::parseDefault(const Token& name,
                                           const std::vector<std::shared_ptr<Expr>>& earlier) {
    if (!match(TokenKind::Equal)) {
        for (const auto& value : earlier)
            if (value) {
                diagnostics_.error(name.pos, "K131",
                    "'" + name.text + "' needs a default value, because a name before it has one.",
                    "Put the names with default values last, or give '" + name.text +
                        "' a default too.");
                break;
            }
        return nullptr;
    }
    ExprPtr value = parseExpression();
    if (!isDefaultValue(*value))
        diagnostics_.error(value->pos, "K131",
            "The default value of '" + name.text + "' must be fixed when the program is built.",
            "Use a number, text, true/false, a constant, an enum member, [], {} or a struct "
            "built from those.");
    return std::shared_ptr<Expr>(value.release());
}

bool Parser::isDefaultValue(const Expr& expression) const {
    if (isConstantValue(expression)) return true;
    const bool constructs = expression.kind == Expr::Kind::Call &&
        expression.text.find('.') == std::string::npos;
    if (expression.kind == Expr::Kind::ArrayLiteral || constructs ||
        (expression.kind == Expr::Kind::Call && expression.text == "map.new")) {
        for (const auto& item : expression.arguments)
            if (!isDefaultValue(*item)) return false;
        return true;
    }
    return false;
}

void Parser::parseEnum(Program& program) {
    EnumDef definition;
    definition.pos = peek().pos;
    definition.name = consume(TokenKind::Identifier, "Expected an enum name.").text;
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { to start the enum body.");
    skipNewlines();
    ExprPtr next = makeInteger(0, definition.pos);
    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        if (!takesName(peek().kind)) {
            consume(TokenKind::Identifier, "Expected a member name inside the enum.");
            recoverStatement();
            skipNewlines();
            match(TokenKind::Comma);
            skipNewlines();
            continue;
        }
        const Token member = tokens_[current_++];
        const std::string full = definition.name + "." + member.text;
        ExprPtr value = match(TokenKind::Equal) ? parseExpression() : cloneExpr(*next);
        value->pos = member.pos;
        if (std::find(definition.members.begin(), definition.members.end(), member.text) !=
            definition.members.end()) {
            diagnostics_.error(member.pos, "K127",
                "'" + member.text + "' is repeated in enum '" + definition.name + "'.",
                "Give every member of an enum its own name.");
        } else {
            definition.members.push_back(member.text);
            program.constants.push_back(Constant{full, member.pos, std::move(value)});
        }
        next = makeBinary("+", makeName(full, member.pos), makeInteger(1, member.pos), member.pos);
        skipNewlines();
        match(TokenKind::Comma);
        skipNewlines();
    }
    consume(TokenKind::RightBrace, "Expected } to close this enum.");
    match(TokenKind::Semicolon);
    if (definition.members.empty())
        diagnostics_.error(definition.pos, "K127",
            "Enum '" + definition.name + "' must have at least one member.",
            "Write enum Color { Red, Green, Blue }.");
    program.enums.push_back(std::move(definition));
}

StructDef Parser::parseStruct(std::vector<Function>& methods) {
    StructDef definition;
    definition.pos = peek().pos;
    definition.name = consume(TokenKind::Identifier, "Expected a struct name.").text;
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { to start the struct body.");
    skipNewlines();
    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        if (match(TokenKind::Func)) {
            Function method = parseFunction();
            method.owner = definition.name;
            if (method.parameters.empty() || method.parameters.front() != "self") {
                method.parameters.insert(method.parameters.begin(), "self");
                method.defaults.insert(method.defaults.begin(), nullptr);
            }
            method.name = definition.name + "." + method.name;
            methods.push_back(std::move(method));
        } else if (check(TokenKind::Identifier)) {
            const Token field = tokens_[current_++];
            definition.fields.push_back(field.text);
            definition.defaults.push_back(parseDefault(field, definition.defaults));
        } else {
            consume(TokenKind::Identifier, "Expected a field name inside the struct.");
            recoverStatement();
        }
        skipNewlines();
        match(TokenKind::Comma);
        skipNewlines();
    }
    consume(TokenKind::RightBrace, "Expected } to close this struct.");
    match(TokenKind::Semicolon);
    if (definition.fields.empty())
        diagnostics_.error(definition.pos, "K114",
            "Struct '" + definition.name + "' must declare at least one field.",
            "Write struct Name { field } with one or more field names.");
    return definition;
}

bool Parser::looksLikeTargetAssign() const {
    if (!check(TokenKind::Identifier)) return false;
    int look = 1;
    bool sawAccess = false;
    while (true) {
        while (peek(look).kind == TokenKind::Newline) ++look;
        if (peek(look).kind == TokenKind::Dot && takesName(peek(look + 1).kind)) {
            look += 2;
            sawAccess = true;
            continue;
        }
        if (peek(look).kind == TokenKind::LeftBracket) {
            int depth = 0;
            do {
                const TokenKind kind = peek(look).kind;
                if (kind == TokenKind::End) return false;
                if (kind == TokenKind::LeftBracket) ++depth;
                else if (kind == TokenKind::RightBracket) --depth;
                ++look;
            } while (depth > 0);
            sawAccess = true;
            continue;
        }
        break;
    }
    while (peek(look).kind == TokenKind::Newline) ++look;
    return sawAccess && (peek(look).kind == TokenKind::Equal ||
                         peek(look).kind == TokenKind::CompoundAssign);
}

ExprPtr Parser::makeName(const std::string& name, SourcePos pos) const {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Name;
    expression->pos = pos;
    expression->text = name;
    return expression;
}

ExprPtr Parser::makeInteger(std::int64_t value, SourcePos pos) const {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Integer;
    expression->type = ValueType::Integer;
    expression->pos = pos;
    expression->integer = value;
    return expression;
}

ExprPtr Parser::makeBinary(std::string op, ExprPtr left, ExprPtr right, SourcePos pos) const {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Binary;
    expression->pos = pos;
    expression->text = std::move(op);
    expression->left = std::move(left);
    expression->right = std::move(right);
    return expression;
}

ExprPtr Parser::makeIndex(ExprPtr array, ExprPtr index, SourcePos pos) const {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Index;
    expression->pos = pos;
    expression->left = std::move(array);
    expression->right = std::move(index);
    return expression;
}

StmtPtr Parser::makeAssign(std::string name, ExprPtr value, SourcePos pos) const {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Assign;
    statement->pos = pos;
    statement->name = std::move(name);
    statement->expression = std::move(value);
    return statement;
}

std::vector<StmtPtr> Parser::parseBlock() {
    std::vector<StmtPtr> statements;
    skipNewlines();
    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        while (match(TokenKind::Semicolon)) skipNewlines();
        if (check(TokenKind::RightBrace) || check(TokenKind::End)) break;
        const std::size_t before = current_;
        statements.push_back(parseStatement());
        if (current_ == before) ++current_;
        match(TokenKind::Semicolon);
        skipNewlines();
    }
    consume(TokenKind::RightBrace, "Expected } to close this block.");
    return statements;
}

StmtPtr Parser::parseStatement() {
    if (check(TokenKind::Identifier) && peek().text == "attempt" &&
        peek(1).kind == TokenKind::LeftBrace) {
        ++current_;
        return parseAttempt();
    }
    if (match(TokenKind::If)) return parseIf();
    if (match(TokenKind::While)) return parseWhile();
    if (match(TokenKind::For)) return parseFor();
    if (match(TokenKind::Repeat)) return parseRepeat();
    if (match(TokenKind::Match)) return parseMatch();
    if (match(TokenKind::Global)) return parseGlobal();
    if (match(TokenKind::Free)) return parseFree();
    if (match(TokenKind::Break)) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Break;
        statement->pos = tokens_[current_ - 1].pos;
        return statement;
    }
    if (match(TokenKind::Continue)) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Continue;
        statement->pos = tokens_[current_ - 1].pos;
        return statement;
    }
    if (match(TokenKind::Return)) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Return;
        statement->pos = tokens_[current_ - 1].pos;
        if (!check(TokenKind::Newline) && !check(TokenKind::RightBrace) &&
            !check(TokenKind::End))
            statement->expression = parseExpression();
        return statement;
    }
    return parseSimpleStatement();
}

StmtPtr Parser::parseSimpleStatement() {
    if (match(TokenKind::Fixed)) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->isFixed = true;
        statement->pos = tokens_[current_ - 1].pos;
        statement->name = consume(TokenKind::Identifier, "Expected a name after fixed.").text;
        consume(TokenKind::Equal, "Expected = in constant declaration.");
        statement->expression = parseExpression();
        return statement;
    }
    if (check(TokenKind::Identifier) &&
        (peek(1).kind == TokenKind::Equal || peek(1).kind == TokenKind::CompoundAssign)) {
        const Token name = tokens_[current_++];
        const Token assign = tokens_[current_++];
        auto value = parseExpression();
        if (assign.kind == TokenKind::CompoundAssign)
            value = makeBinary(assign.text, makeName(name.text, name.pos), std::move(value), assign.pos);
        else if (value && value->kind == Expr::Kind::Call && value->text == "net.scan") {
            skipNewlines();
            if (!check(TokenKind::LeftBrace)) {
                diagnostics_.error(peek().pos, "K101",
                    "net.scan needs a block for each open port.",
                    "Write open = net.scan(host, ports, together) { output.line(\"open: {port}\") }.");
                return makeAssign(name.text, std::move(value), name.pos);
            }
            consume(TokenKind::LeftBrace, "Expected { after net.scan(...).");
            return expandNetScan(name.text, std::move(value), parseBlock());
        }
        return makeAssign(name.text, std::move(value), name.pos);
    }
    if (looksLikeTargetAssign()) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->pos = peek().pos;
        statement->target = parsePrimary();
        if (check(TokenKind::CompoundAssign)) {
            const Token assign = tokens_[current_++];
            if (containsCall(*statement->target))
                diagnostics_.error(assign.pos, "K119",
                    "A compound assignment target cannot contain a function call.",
                    "Store the call result in a variable first, then write nums[i] " +
                        assign.text + "= value.");
            statement->expression = makeBinary(assign.text, cloneExpr(*statement->target),
                                               parseExpression(), assign.pos);
            return statement;
        }
        consume(TokenKind::Equal, "Expected = in assignment.");
        statement->expression = parseExpression();
        return statement;
    }
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = peek().pos;
    statement->expression = parseExpression();
    if (check(TokenKind::CompoundAssign))
        diagnostics_.error(peek().pos, "K120",
            "Only a variable, struct field or array element can be assigned with " +
                peek().text + "=.",
            "Write total " + peek().text + "= value, p.x " + peek().text +
                "= value, or nums[i] " + peek().text + "= value.");
    return statement;
}

bool Parser::isConstantValue(const Expr& expression) const {
    switch (expression.kind) {
        case Expr::Kind::Integer:
        case Expr::Kind::Float:
            return true;
        case Expr::Kind::String:
            return std::none_of(expression.stringParts.begin(), expression.stringParts.end(),
                [](const StringPart& part) { return static_cast<bool>(part.expression); });
        case Expr::Kind::Name:
            return topLevelVariables_.count(expression.text) == 0;
        case Expr::Kind::Member:
            return expression.left && expression.left->kind == Expr::Kind::Name &&
                topLevelVariables_.count(expression.left->text) == 0;
        case Expr::Kind::Unary:
            return expression.left && isConstantValue(*expression.left);
        case Expr::Kind::Binary:
            return expression.left && expression.right &&
                isConstantValue(*expression.left) && isConstantValue(*expression.right);
        default:
            return false;
    }
}

void Parser::collectAssignedNames(const Stmt& statement,
                                  std::unordered_set<std::string>& names) const {
    if (statement.kind == Stmt::Kind::Assign && !statement.target && !statement.name.empty())
        names.insert(statement.name);
    if (statement.initializer) collectAssignedNames(*statement.initializer, names);
    if (statement.step) collectAssignedNames(*statement.step, names);
    for (const auto& branch : statement.branches)
        for (const auto& inner : branch.body) collectAssignedNames(*inner, names);
    for (const auto& inner : statement.elseBody) collectAssignedNames(*inner, names);
    for (const auto& inner : statement.body) collectAssignedNames(*inner, names);
}

bool Parser::containsCall(const Expr& expression) const {
    if (expression.kind == Expr::Kind::Call) return true;
    if (expression.left && containsCall(*expression.left)) return true;
    if (expression.right && containsCall(*expression.right)) return true;
    for (const auto& argument : expression.arguments)
        if (containsCall(*argument)) return true;
    return false;
}

StmtPtr Parser::parseAttempt() {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::If;
    statement->attempt = true;
    statement->pos = tokens_[current_ - 1].pos;
    consume(TokenKind::LeftBrace, "Expected { after attempt.");
    Branch body;
    auto probe = std::make_unique<Expr>();
    probe->kind = Expr::Kind::Call;
    probe->text = "_kith.attempting";
    probe->pos = statement->pos;
    body.condition = std::move(probe);
    body.body = parseBlock();
    statement->branches.push_back(std::move(body));
    skipNewlines();
    if (!check(TokenKind::Identifier) || peek().text != "fail" ||
        peek(1).kind != TokenKind::LeftBrace) {
        diagnostics_.error(peek().pos, "K275", "An attempt block needs a fail block after it.",
                           "Write attempt { ... } fail { ... }, and use why in the fail block "
                           "to see what went wrong.");
        return statement;
    }
    const SourcePos failPos = peek().pos;
    current_ += 2;
    std::vector<StmtPtr> handler = parseBlock();
    const std::string why = "_kith_why_" + std::to_string(failPos.line) + "_" +
        std::to_string(failPos.column);
    bool asksWhy = false;
    visitAllExpressions(handler, [&](const Expr& part) {
        if (part.kind != Expr::Kind::Name || part.text != "why") return;
        const_cast<Expr&>(part).text = why;
        asksWhy = true;
    });
    visitStatements(handler, [&](const Stmt& part) {
        if (part.name == "why") const_cast<Stmt&>(part).name = why;
    });
    if (asksWhy) {
        auto message = std::make_unique<Expr>();
        message->kind = Expr::Kind::Call;
        message->text = "_kith.why";
        message->pos = failPos;
        statement->elseBody.push_back(makeAssign(why, std::move(message), failPos));
    }
    for (auto& handled : handler) statement->elseBody.push_back(std::move(handled));
    return statement;
}

StmtPtr Parser::parseIf() {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::If;
    statement->pos = tokens_[current_ - 1].pos;
    Branch first;
    first.condition = parseExpression();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the if condition.");
    first.body = parseBlock();
    statement->branches.push_back(std::move(first));

    while (true) {
        skipNewlines();
        if (check(TokenKind::Else) && peek(1).kind == TokenKind::If) {
            diagnostics_.error(peek().pos, "K101", "Kith writes else if as elif.",
                               "Write elif condition { ... } instead of else if condition { ... }.");
            current_ += 2;
        } else if (!match(TokenKind::Elif)) {
            break;
        }
        Branch branch;
        branch.condition = parseExpression();
        skipNewlines();
        consume(TokenKind::LeftBrace, "Expected { after the elif condition.");
        branch.body = parseBlock();
        statement->branches.push_back(std::move(branch));
    }
    skipNewlines();
    if (match(TokenKind::Else)) {
        skipNewlines();
        consume(TokenKind::LeftBrace, "Expected { after else.");
        statement->elseBody = parseBlock();
    }
    return statement;
}

StmtPtr Parser::parseWhile() {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::While;
    statement->pos = tokens_[current_ - 1].pos;
    statement->expression = parseExpression();
    rejectTogether();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the while condition.");
    statement->body = parseBlock();
    return statement;
}

StmtPtr Parser::parseForClause() {
    return parseSimpleStatement();
}

StmtPtr Parser::parseForIn(const Token& item, const Token* position) {
    skipNewlines();
    auto collection = parseExpression();
    const bool together = matchTogether();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the for-in collection.");
    auto body = parseBlock();

    const int id = nextSynthetic_++;
    const std::string arrName = "_kith_in_arr_" + std::to_string(id);
    const std::string idxName = "_kith_in_idx_" + std::to_string(id);
    const std::string srcName = "_kith_in_src_" + std::to_string(id);
    const SourcePos pos = item.pos;

    StmtPtr source;
    if (position) {
        if (position->text == item.text)
            diagnostics_.error(item.pos, "K249",
                "for needs two different names before in.",
                "Write for i, item in list or for key, value in map.");
        source = makeAssign(srcName, std::move(collection), pos);
        collection = makeName(srcName, pos);
    }
    auto capture = makeAssign(arrName, std::move(collection), pos);

    auto length = std::make_unique<Expr>();
    length->kind = Expr::Kind::Member;
    length->pos = pos;
    length->text = "length";
    length->left = makeName(arrName, pos);

    auto loop = makeCountedLoop(idxName, std::move(length), pos);
    loop->together = together;

    if (position) {
        const auto pairPart = [&](const char* name) {
            auto part = std::make_unique<Expr>();
            part->kind = Expr::Kind::Call;
            part->pos = pos;
            part->text = name;
            part->arguments.push_back(makeName(srcName, pos));
            part->arguments.push_back(makeName(arrName, pos));
            part->arguments.push_back(makeName(idxName, pos));
            return part;
        };
        loop->body.push_back(makeAssign(position->text, pairPart("_kith.pair_first"),
                                        position->pos));
        loop->body.push_back(makeAssign(item.text, pairPart("_kith.pair_second"), pos));
    } else {
        loop->body.push_back(makeAssign(item.text,
            makeIndex(makeName(arrName, pos), makeName(idxName, pos), pos), pos));
    }
    for (auto& statement : body) loop->body.push_back(std::move(statement));

    auto block = std::make_unique<Stmt>();
    block->kind = Stmt::Kind::Block;
    block->pos = pos;
    if (source) block->body.push_back(std::move(source));
    block->body.push_back(std::move(capture));
    block->body.push_back(std::move(loop));
    return block;
}

StmtPtr Parser::parseFor() {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::For;
    statement->pos = tokens_[current_ - 1].pos;
    skipNewlines();

    if (check(TokenKind::Identifier) && peek(1).kind == TokenKind::Identifier &&
        peek(1).text == "in") {
        const Token item = tokens_[current_++];
        ++current_;
        return parseForIn(item, nullptr);
    }
    if (check(TokenKind::Identifier) && peek(1).kind == TokenKind::Comma &&
        peek(2).kind == TokenKind::Identifier && peek(3).kind == TokenKind::Identifier &&
        peek(3).text == "in") {
        const Token position = tokens_[current_];
        const Token item = tokens_[current_ + 2];
        current_ += 4;
        return parseForIn(item, &position);
    }

    if (!check(TokenKind::Semicolon))
        statement->initializer = parseForClause();

    if (statement->initializer && statement->initializer->kind == Stmt::Kind::Assign &&
        statement->initializer->target == nullptr && !statement->initializer->name.empty() &&
        check(TokenKind::Identifier) &&
        (peek().text == "to" || peek().text == "through")) {
        const std::string name = statement->initializer->name;
        const SourcePos namePos = statement->initializer->pos;
        const bool inclusive = peek().text == "through";
        ++current_;
        skipNewlines();
        auto endExpression = parseExpression();
        statement->together = matchTogether();

        auto condition = std::make_unique<Expr>();
        condition->kind = Expr::Kind::Binary;
        condition->pos = namePos;
        condition->text = inclusive ? "<=" : "<";
        condition->left = std::make_unique<Expr>();
        condition->left->kind = Expr::Kind::Name;
        condition->left->pos = namePos;
        condition->left->text = name;
        condition->right = std::move(endExpression);
        statement->expression = std::move(condition);

        auto step = std::make_unique<Stmt>();
        step->kind = Stmt::Kind::Assign;
        step->pos = namePos;
        step->name = name;
        step->expression = std::make_unique<Expr>();
        step->expression->kind = Expr::Kind::Binary;
        step->expression->pos = namePos;
        step->expression->text = "+";
        step->expression->left = std::make_unique<Expr>();
        step->expression->left->kind = Expr::Kind::Name;
        step->expression->left->pos = namePos;
        step->expression->left->text = name;
        step->expression->right = std::make_unique<Expr>();
        step->expression->right->kind = Expr::Kind::Integer;
        step->expression->right->type = ValueType::Integer;
        step->expression->right->pos = namePos;
        step->expression->right->integer = 1;
        statement->step = std::move(step);

        skipNewlines();
        consume(TokenKind::LeftBrace, "Expected { after the for header.");
        statement->body = parseBlock();
        return statement;
    }

    if (!match(TokenKind::Semicolon)) {
        diagnostics_.error(peek().pos, "K249",
            "for expects 'to', 'through', or ';' after the initializer.",
            "Write for i = 0 to n { ... }, for i = 1 through 10 { ... }, or "
            "for i = 0; i < n; i = i + 1 { ... }.");
        return statement;
    }
    skipNewlines();
    if (!check(TokenKind::Semicolon))
        statement->expression = parseExpression();
    if (!match(TokenKind::Semicolon)) {
        diagnostics_.error(peek().pos, "K249", "for expects ';' after the condition.",
                           "Write for i = 0; i < n; i = i + 1 { ... }.");
        return statement;
    }
    skipNewlines();
    if (!check(TokenKind::LeftBrace) && !check(TokenKind::End))
        statement->step = parseForClause();
    rejectTogether();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the for header.");
    statement->body = parseBlock();
    return statement;
}

StmtPtr Parser::parseRepeat() {
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Repeat;
    statement->pos = tokens_[current_ - 1].pos;
    statement->expression = parseExpression();
    if (matchTogether()) {
        auto loop = makeCountedLoop("_kith_in_idx_" + std::to_string(nextSynthetic_++),
                                    std::move(statement->expression), statement->pos);
        loop->together = true;
        statement = std::move(loop);
    }
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the repeat count.");
    statement->body = parseBlock();
    return statement;
}

bool Parser::matchTogether() {
    if (!check(TokenKind::Identifier) || peek().text != "together") return false;
    ++current_;
    return true;
}

void Parser::rejectTogether() {
    const SourcePos pos = peek().pos;
    if (!matchTogether()) return;
    diagnostics_.error(pos, "K125",
        "together needs a loop whose number of rounds is known before it starts.",
        "Use for item in list together, for i = 0 to n together, or repeat n together. "
        "For a while or C-style loop, count the rounds first, or use a counted loop and skip "
        "rounds with continue.");
}

StmtPtr Parser::makeCountedLoop(const std::string& counter, ExprPtr limit, SourcePos pos) const {
    auto loop = std::make_unique<Stmt>();
    loop->kind = Stmt::Kind::For;
    loop->pos = pos;
    loop->initializer = makeAssign(counter, makeInteger(0, pos), pos);
    loop->expression = makeBinary("<", makeName(counter, pos), std::move(limit), pos);
    loop->step = makeAssign(counter,
        makeBinary("+", makeName(counter, pos), makeInteger(1, pos), pos), pos);
    return loop;
}

ExprPtr Parser::makeCall(std::string name, std::vector<ExprPtr> arguments, SourcePos pos) const {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Call;
    expression->pos = pos;
    expression->text = std::move(name);
    expression->arguments = std::move(arguments);
    return expression;
}

StmtPtr Parser::expandNetScan(std::string result, ExprPtr call, std::vector<StmtPtr> body) {
    const SourcePos pos = call->pos;
    if (call->arguments.size() < 2 || call->arguments.size() > 3) {
        diagnostics_.error(pos, "K207",
            "net.scan expects net.scan(hosts, ports) or net.scan(hosts, ports, together).",
            "Write open = net.scan(host, ports, together) { ... }.");
    }
    bool together = false;
    if (call->arguments.size() == 3) {
        if (!call->arguments[2] || call->arguments[2]->kind != Expr::Kind::Name ||
            call->arguments[2]->text != "together") {
            diagnostics_.error(call->arguments.size() == 3 && call->arguments[2]
                                   ? call->arguments[2]->pos : pos,
                "K218", "net.scan's third argument must be together.",
                "Write net.scan(host, ports, together) { ... }.");
        } else {
            together = true;
        }
    }

    const int id = nextSynthetic_++;
    const std::string hostsName = "_kith_scan_hosts_" + std::to_string(id);
    const std::string portsName = "_kith_scan_ports_" + std::to_string(id);
    const std::string openName = "_kith_scan_open_" + std::to_string(id);
    const std::string hostItem = "_kith_scan_h_" + std::to_string(id);
    const std::string idxName = "_kith_scan_i_" + std::to_string(id);

    auto empty = std::make_unique<Expr>();
    empty->kind = Expr::Kind::ArrayLiteral;
    empty->pos = pos;

    auto block = std::make_unique<Stmt>();
    block->kind = Stmt::Kind::Block;
    block->pos = pos;
    block->body.push_back(makeAssign(hostsName, std::move(call->arguments[0]), pos));
    block->body.push_back(makeAssign(portsName, std::move(call->arguments[1]), pos));
    block->body.push_back(makeAssign(openName, std::move(empty), pos));

    auto hostsLength = std::make_unique<Expr>();
    hostsLength->kind = Expr::Kind::Member;
    hostsLength->pos = pos;
    hostsLength->text = "length";
    hostsLength->left = makeName(hostsName, pos);

    auto hostLoop = makeCountedLoop(idxName, std::move(hostsLength), pos);
    hostLoop->body.push_back(makeAssign(hostItem,
        makeIndex(makeName(hostsName, pos), makeName(idxName, pos), pos), pos));

    auto portLoop = std::make_unique<Stmt>();
    portLoop->kind = Stmt::Kind::For;
    portLoop->pos = pos;
    portLoop->together = together;
    portLoop->initializer = makeAssign("port",
        makeIndex(makeName(portsName, pos), makeInteger(0, pos), pos), pos);
    portLoop->expression = makeBinary("<=", makeName("port", pos),
        makeIndex(makeName(portsName, pos), makeInteger(1, pos), pos), pos);
    portLoop->step = makeAssign("port",
        makeBinary("+", makeName("port", pos), makeInteger(1, pos), pos), pos);

    std::vector<ExprPtr> openArgs;
    openArgs.push_back(makeName(hostItem, pos));
    openArgs.push_back(makeName("port", pos));
    auto openTest = makeCall("net.open", std::move(openArgs), pos);

    auto whenOpen = std::make_unique<Stmt>();
    whenOpen->kind = Stmt::Kind::If;
    whenOpen->pos = pos;
    Branch branch;
    branch.condition = std::move(openTest);
    for (auto& statement : body) branch.body.push_back(std::move(statement));
    std::vector<ExprPtr> pushArgs;
    pushArgs.push_back(makeName(openName, pos));
    pushArgs.push_back(makeName("port", pos));
    branch.body.push_back(makeAssign(openName,
        makeCall("array.push", std::move(pushArgs), pos), pos));
    whenOpen->branches.push_back(std::move(branch));

    portLoop->body.push_back(std::move(whenOpen));
    hostLoop->body.push_back(std::move(portLoop));
    block->body.push_back(std::move(hostLoop));
    block->body.push_back(makeAssign(std::move(result), makeName(openName, pos), pos));
    return block;
}

StmtPtr Parser::parseGlobal() {
    const SourcePos pos = tokens_[current_ - 1].pos;
    if (!globalDecls_)
        diagnostics_.error(pos, "K124", "global can only be used inside a function.",
            "Variables at the top level are already global; write global name inside a function to change one.");
    do {
        const Token name = consume(TokenKind::Identifier, "Expected a variable name after global.");
        if (globalDecls_ && !name.text.empty()) globalDecls_->push_back(GlobalDecl{name.text, name.pos});
    } while (match(TokenKind::Comma));
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Block;
    statement->pos = pos;
    return statement;
}

StmtPtr Parser::parseFree() {
    auto call = std::make_unique<Expr>();
    call->kind = Expr::Kind::Call;
    call->text = "free";
    call->pos = tokens_[current_ - 1].pos;
    if (check(TokenKind::Equal) || check(TokenKind::CompoundAssign)) {
        diagnostics_.error(call->pos, "K126", "free is a Kith keyword, so it cannot name a variable.",
            "Pick another name, such as free_count.");
        ++current_;
        parseExpression();
    } else if (check(TokenKind::Newline) || check(TokenKind::RightBrace) || check(TokenKind::End))
        diagnostics_.error(call->pos, "K126", "free needs the value to free.",
            "Write free name, free list[i] or free pet.field.");
    else
        call->arguments.push_back(parseExpression());
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = call->pos;
    statement->expression = std::move(call);
    return statement;
}

StmtPtr Parser::parseMatch() {
    const SourcePos pos = tokens_[current_ - 1].pos;
    auto subject = parseExpression();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the match value.");
    skipNewlines();

    const std::string temp = "_kith_match_" + std::to_string(nextSynthetic_++);
    auto chain = std::make_unique<Stmt>();
    chain->kind = Stmt::Kind::If;
    chain->pos = pos;
    bool sawElse = false;

    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        const SourcePos armPos = peek().pos;
        if (match(TokenKind::Else)) {
            if (sawElse)
                diagnostics_.error(armPos, "K122", "A match can have only one else arm.",
                                   "Merge the else arms into one block.");
            skipNewlines();
            consume(TokenKind::LeftBrace, "Expected { after else.");
            chain->elseBody = parseBlock();
            sawElse = true;
            skipNewlines();
            continue;
        }
        if (sawElse)
            diagnostics_.error(armPos, "K122", "The else arm must be the last arm of a match.",
                               "Move the else arm to the end; arms after it can never run.");
        ExprPtr condition;
        do {
            skipNewlines();
            const SourcePos patternPos = peek().pos;
            auto low = parseExpression();
            ExprPtr test;
            if (check(TokenKind::Identifier) && peek().text == "to") {
                ++current_;
                auto high = parseExpression();
                test = makeBinary("&&",
                    makeBinary(">=", makeName(temp, patternPos), std::move(low), patternPos),
                    makeBinary("<", makeName(temp, patternPos), std::move(high), patternPos),
                    patternPos);
            } else {
                test = makeBinary("==", makeName(temp, patternPos), std::move(low), patternPos);
            }
            condition = condition
                ? makeBinary("||", std::move(condition), std::move(test), patternPos)
                : std::move(test);
        } while (match(TokenKind::Comma));
        skipNewlines();
        consume(TokenKind::LeftBrace, "Expected { after the match pattern.");
        Branch branch;
        branch.condition = std::move(condition);
        branch.body = parseBlock();
        chain->branches.push_back(std::move(branch));
        skipNewlines();
    }
    consume(TokenKind::RightBrace, "Expected } to close the match.");

    auto block = std::make_unique<Stmt>();
    block->kind = Stmt::Kind::Block;
    block->pos = pos;
    block->body.push_back(makeAssign(temp, std::move(subject), pos));
    if (chain->branches.empty()) {
        if (!sawElse)
            diagnostics_.error(pos, "K121", "A match needs at least one arm.",
                               "Write match value { 1 { ... } else { ... } }.");
        for (auto& statement : chain->elseBody) block->body.push_back(std::move(statement));
    } else {
        block->body.push_back(std::move(chain));
    }
    return block;
}

int Parser::precedence(TokenKind kind) const {
    switch (kind) {
        case TokenKind::PipePipe: return 1;
        case TokenKind::AmpAmp: return 2;
        case TokenKind::EqualEqual: case TokenKind::BangEqual:
        case TokenKind::Less: case TokenKind::LessEqual:
        case TokenKind::Greater: case TokenKind::GreaterEqual: return 3;
        case TokenKind::Pipe: return 4;
        case TokenKind::Caret: return 5;
        case TokenKind::Amp: return 6;
        case TokenKind::ShiftLeft: case TokenKind::ShiftRight:
        case TokenKind::ShiftRightLogical: return 7;
        case TokenKind::Plus: case TokenKind::Minus: return 8;
        case TokenKind::Star: case TokenKind::Slash: case TokenKind::Percent: return 9;
        default: return 0;
    }
}

ExprPtr Parser::parseExpression(int minimumPrecedence) {
    auto left = parseUnary();
    while (true) {
        const Token& token = peek();
        int level = precedence(token.kind);
        std::string op = token.text;
        if (level == 0 && token.kind == TokenKind::Identifier) {
            if (token.text == "less") {
                level = 3;
                op = "<";
            } else if (token.text == "more") {
                level = 3;
                op = ">";
            } else if (token.text == "at_most") {
                level = 3;
                op = "<=";
            } else if (token.text == "at_least") {
                level = 3;
                op = ">=";
            }
        }
        if (level < minimumPrecedence) break;
        const Token operation = tokens_[current_++];
        auto right = parseExpression(level + 1);
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Binary;
        expression->pos = operation.pos;
        expression->text = op;
        expression->left = std::move(left);
        expression->right = std::move(right);
        left = std::move(expression);
    }
    return left;
}

ExprPtr Parser::parseUnary() {
    if (match(TokenKind::Minus) || match(TokenKind::Bang) || match(TokenKind::Tilde)) {
        const Token operation = tokens_[current_ - 1];
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Unary;
        expression->pos = operation.pos;
        expression->text = operation.text;
        expression->left = parseUnary();
        return expression;
    }
    return parsePrimary();
}

void Parser::parseArguments(Expr& call) {
    skipNewlines();
    if (!check(TokenKind::RightParen)) {
        do {
            skipNewlines();
            if (takesName(peek().kind) && peek(1).kind == TokenKind::Equal) {
                const Token label = tokens_[current_];
                current_ += 2;
                skipNewlines();
                ExprPtr value = parseExpression();
                value->label = label.text;
                call.arguments.push_back(std::move(value));
            } else {
                call.arguments.push_back(parseExpression());
            }
            skipNewlines();
        } while (match(TokenKind::Comma));
    }
    consume(TokenKind::RightParen, "Expected ) after call arguments.");
}

ExprPtr Parser::parsePrimary() {
    if (match(TokenKind::Integer)) {
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Integer;
        expression->type = ValueType::Integer;
        expression->pos = tokens_[current_ - 1].pos;
        expression->integer = tokens_[current_ - 1].integer;
        expression->text = tokens_[current_ - 1].text;
        return expression;
    }
    if (match(TokenKind::Float)) {
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Float;
        expression->type = ValueType::Float;
        expression->pos = tokens_[current_ - 1].pos;
        expression->floating = tokens_[current_ - 1].floating;
        return expression;
    }
    if (match(TokenKind::True) || match(TokenKind::False)) {
        const Token token = tokens_[current_ - 1];
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Integer;
        expression->pos = token.pos;
        expression->integer = token.kind == TokenKind::True ? 1 : 0;
        return expression;
    }
    ExprPtr expression;
    if (match(TokenKind::Identifier)) {
        const Token first = tokens_[current_ - 1];
        std::string name = first.text;
        while (check(TokenKind::Dot) && takesName(peek(1).kind) &&
               peek(2).kind == TokenKind::LeftParen) {
            match(TokenKind::Dot);
            name += "." + consumeName("Expected a name after dot.").text;
        }
        expression = std::make_unique<Expr>();
        expression->pos = first.pos;
        if (match(TokenKind::LeftParen)) {
            expression->kind = Expr::Kind::Call;
            expression->text = std::move(name);
            parseArguments(*expression);
            const std::string method = expression->text.substr(
                std::min(expression->text.size(), first.text.size()));
            if (isMapMethod(method) && !isModuleName(first.text)) {
                expression->text = "map" + method;
                expression->arguments.insert(expression->arguments.begin(),
                                             makeName(first.text, first.pos));
            } else if (!method.empty() && !isModuleName(first.text)) {
                expression->text = method;
                expression->arguments.insert(expression->arguments.begin(),
                                             makeName(first.text, first.pos));
            }
        } else {
            expression->kind = Expr::Kind::Name;
            expression->text = std::move(name);
        }
    } else if (match(TokenKind::LeftBracket)) {
        const Token opening = tokens_[current_ - 1];
        expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::ArrayLiteral;
        expression->pos = opening.pos;
        skipNewlines();
        if (!check(TokenKind::RightBracket)) {
            do {
                skipNewlines();
                expression->arguments.push_back(parseExpression());
                skipNewlines();
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RightBracket, "Expected ] to close the array literal.");
    } else if (match(TokenKind::String)) {
        expression = parseString(tokens_[current_ - 1]);
    } else if (match(TokenKind::LeftBrace)) {
        expression = parseMap();
    } else if (match(TokenKind::LeftParen)) {
        expression = parseExpression();
        consume(TokenKind::RightParen, "Expected ) after expression.");
    } else {
        diagnostics_.error(peek().pos, "K105", "A value is missing here.",
                           "A value can be a number, a name, text in quotes, a list like [1, 2], a call like f(x), or a calculation like a + b.");
        expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Integer;
        expression->pos = peek().pos;
        if (!check(TokenKind::End)) ++current_;
        return expression;
    }

    while (true) {
        if (match(TokenKind::Dot)) {
            const Token member = consumeName("Expected a name after dot.");
            if (match(TokenKind::LeftParen)) {
                auto call = std::make_unique<Expr>();
                call->kind = Expr::Kind::Call;
                call->pos = member.pos;
                call->text = (isMapMethod("." + member.text) ? "map." : ".") + member.text;
                call->arguments.push_back(std::move(expression));
                parseArguments(*call);
                expression = std::move(call);
                continue;
            }
            auto access = std::make_unique<Expr>();
            access->kind = Expr::Kind::Member;
            access->pos = member.pos;
            access->text = member.text == "len" ? "length" : member.text;
            access->left = std::move(expression);
            expression = std::move(access);
            continue;
        }
        if (match(TokenKind::LeftBracket)) {
            skipNewlines();
            auto index = parseExpression();
            skipNewlines();
            const SourcePos pos = tokens_[current_ - 1].pos;
            consume(TokenKind::RightBracket, "Expected ] after the index.");
            expression = makeIndex(std::move(expression), std::move(index), pos);
            continue;
        }
        break;
    }
    return expression;
}

ExprPtr Parser::parseMap() {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::Call;
    expression->text = "map.new";
    expression->pos = tokens_[current_ - 1].pos;
    skipNewlines();
    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        expression->arguments.push_back(parseExpression());
        consume(TokenKind::Colon, "Expected : between a map key and its value.");
        skipNewlines();
        expression->arguments.push_back(parseExpression());
        skipNewlines();
        if (!match(TokenKind::Comma)) break;
        skipNewlines();
    }
    consume(TokenKind::RightBrace, "Expected } to close the map.");
    return expression;
}

std::size_t Parser::interpolationEnd(const std::string& raw, std::size_t at) {
    int depth = 1;
    while (at < raw.size()) {
        const char c = raw[at];
        if (c == '"') {
            ++at;
            while (at < raw.size() && raw[at] != '"') at += raw[at] == '\\' ? 2 : 1;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}' && --depth == 0) {
            return at;
        }
        ++at;
    }
    return std::string::npos;
}

ExprPtr Parser::parseString(const Token& token) {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::String;
    expression->pos = token.pos;
    const std::string& raw = token.text;
    std::string literal;
    const auto flushLiteral = [&]() {
        if (literal.empty()) return;
        expression->stringParts.push_back({std::move(literal), nullptr, token.pos});
        literal.clear();
    };
    std::size_t cursor = 0;
    while (cursor < raw.size()) {
        if (raw[cursor] == '\\') {
            if (!Lexer::decodeEscape(raw, cursor, literal)) ++cursor;
            continue;
        }
        if (raw[cursor] != '{') {
            literal.push_back(raw[cursor++]);
            continue;
        }
        const std::size_t closing = interpolationEnd(raw, cursor + 1);
        if (closing == std::string::npos) {
            diagnostics_.error(token.pos, "K106", "Unclosed string interpolation.",
                               "Close the expression with }, or write \\{ for a literal brace.");
            literal += raw.substr(cursor);
            break;
        }
        flushLiteral();
        std::string inner = raw.substr(cursor + 1, closing - cursor - 1);
        const int column = token.pos.column + static_cast<int>(cursor) + 2;
        const SourcePos partPos{token.pos.file, token.pos.line, column};
        const std::size_t colon = formatColon(inner);
        std::string spec;
        if (colon != std::string::npos) {
            spec = inner.substr(colon + 1);
            inner.resize(colon);
        }
        Parser inlineParser(file_, inner, diagnostics_, token.pos.line, column);
        auto valueExpression = inlineParser.parseExpressionOnly();
        if (colon != std::string::npos) {
            std::int64_t flags = 0;
            std::int64_t digits = -1;
            std::int64_t width = 0;
            if (!readFormat(spec, flags, digits, width))
                diagnostics_.error(partPos, "K273", "'" + spec + "' is not a format Kith knows.",
                    "Write {value:.2} for two decimals, {value:8} for a width of 8, {value:<8} "
                    "or {value:^8} to align, {value:08} to pad with zeros, {value:,} for "
                    "1,000 groups, and x, X, b, o or % at the end for hex, binary, octal or "
                    "percent.");
            auto format = std::make_unique<Expr>();
            format->kind = Expr::Kind::Call;
            format->pos = partPos;
            format->text = "_kith.format";
            format->arguments.push_back(std::move(valueExpression));
            format->arguments.push_back(makeInteger(flags, partPos));
            format->arguments.push_back(makeInteger(digits, partPos));
            format->arguments.push_back(makeInteger(width, partPos));
            valueExpression = std::move(format);
        }
        expression->stringParts.push_back({"", std::move(valueExpression), partPos});
        cursor = closing + 1;
    }
    flushLiteral();
    if (expression->stringParts.empty()) expression->stringParts.push_back({"", nullptr, token.pos});
    return expression;
}

void Parser::recoverStatement() {
    while (!check(TokenKind::End) && !check(TokenKind::Newline) &&
           !check(TokenKind::RightBrace)) ++current_;
}
}
