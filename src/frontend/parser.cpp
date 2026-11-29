#include "parser.hpp"
#include <utility>

namespace kith {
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
            } else if (directive.text == "process" || directive.text == "draw") {
                program.modules[directive.text] = true;
            } else {
                diagnostics_.error(directive.pos, "K010", "Unknown module '" + directive.text + "'.",
                                   "Supported modules are process and draw, or #use \"file.kth\".");
            }
            skipNewlines();
            continue;
        }
        if (match(TokenKind::Struct)) {
            if (!topLevel.empty())
                diagnostics_.error(peek().pos, "K112",
                    "Statements at the top level must come before a struct or function declaration.",
                    "Move the top-level statements above the first struct/func, or wrap them in func main().");
            program.structs.push_back(parseStruct());
            skipNewlines();
            continue;
        }
        if (match(TokenKind::Func)) {
            if (!topLevel.empty())
                diagnostics_.error(peek().pos, "K112",
                    "Statements at the top level must come before a function declaration.",
                    "Move the top-level statements above the first func, or wrap them in func main().");
            Function function = parseFunction();
            if (!allowEntry && function.name == "main")
                diagnostics_.error(function.pos, "K115",
                    "Imported files cannot declare main.",
                    "Keep func main() or top-level statements in the entry file only.");
            program.functions.push_back(std::move(function));
            skipNewlines();
            continue;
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
        diagnostics_.error(peek().pos, "K104", "Unexpected token after interpolation expression.",
                           "Keep the text inside braces to a single expression.");
    return result;
}

Function Parser::parseFunction() {
    Function function;
    function.pos = peek().pos;
    function.name = consume(TokenKind::Identifier, "Expected a function name.").text;
    consume(TokenKind::LeftParen, "Expected ( after the function name.");
    if (!check(TokenKind::RightParen)) {
        do {
            function.parameters.push_back(
                consume(TokenKind::Identifier, "Expected a parameter name.").text);
        } while (match(TokenKind::Comma));
    }
    consume(TokenKind::RightParen, "Expected ) after function parameters.");
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { to start the function body.");
    function.body = parseBlock();
    match(TokenKind::Semicolon);
    return function;
}

StructDef Parser::parseStruct() {
    StructDef definition;
    definition.pos = peek().pos;
    definition.name = consume(TokenKind::Identifier, "Expected a struct name.").text;
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { to start the struct body.");
    skipNewlines();
    while (!check(TokenKind::RightBrace) && !check(TokenKind::End)) {
        definition.fields.push_back(
            consume(TokenKind::Identifier, "Expected a field name inside the struct.").text);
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
    return sawAccess && peek(look).kind == TokenKind::Equal;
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
    if (match(TokenKind::If)) return parseIf();
    if (match(TokenKind::While)) return parseWhile();
    if (match(TokenKind::For)) return parseFor();
    if (match(TokenKind::Repeat)) return parseRepeat();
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
    if (check(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->pos = peek().pos;
        statement->name = tokens_[current_++].text;
        ++current_;
        statement->expression = parseExpression();
        return statement;
    }
    if (looksLikeTargetAssign()) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->pos = peek().pos;
        statement->target = parsePrimary();
        consume(TokenKind::Equal, "Expected = in assignment.");
        statement->expression = parseExpression();
        return statement;
    }
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = peek().pos;
    statement->expression = parseExpression();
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
        if (!match(TokenKind::Elif)) break;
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
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the while condition.");
    statement->body = parseBlock();
    return statement;
}

StmtPtr Parser::parseForClause() {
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
    if (check(TokenKind::Identifier) && peek(1).kind == TokenKind::Equal) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->pos = peek().pos;
        statement->name = tokens_[current_++].text;
        ++current_;
        statement->expression = parseExpression();
        return statement;
    }
    if (looksLikeTargetAssign()) {
        auto statement = std::make_unique<Stmt>();
        statement->kind = Stmt::Kind::Assign;
        statement->pos = peek().pos;
        statement->target = parsePrimary();
        consume(TokenKind::Equal, "Expected = in assignment.");
        statement->expression = parseExpression();
        return statement;
    }
    auto statement = std::make_unique<Stmt>();
    statement->kind = Stmt::Kind::Expression;
    statement->pos = peek().pos;
    statement->expression = parseExpression();
    return statement;
}

StmtPtr Parser::parseForIn(const Token& item) {
    skipNewlines();
    auto collection = parseExpression();
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the for-in collection.");
    auto body = parseBlock();

    const int id = nextSynthetic_++;
    const std::string arrName = "_kith_in_arr_" + std::to_string(id);
    const std::string idxName = "_kith_in_idx_" + std::to_string(id);
    const SourcePos pos = item.pos;

    auto capture = makeAssign(arrName, std::move(collection), pos);

    auto length = std::make_unique<Expr>();
    length->kind = Expr::Kind::Member;
    length->pos = pos;
    length->text = "length";
    length->left = makeName(arrName, pos);

    auto loop = std::make_unique<Stmt>();
    loop->kind = Stmt::Kind::For;
    loop->pos = pos;
    loop->initializer = makeAssign(idxName, makeInteger(0, pos), pos);
    loop->expression = makeBinary("<", makeName(idxName, pos), std::move(length), pos);
    auto step = std::make_unique<Stmt>();
    step->kind = Stmt::Kind::Assign;
    step->pos = pos;
    step->name = idxName;
    step->expression = makeBinary("+", makeName(idxName, pos), makeInteger(1, pos), pos);
    loop->step = std::move(step);

    auto take = makeAssign(item.text,
        makeIndex(makeName(arrName, pos), makeName(idxName, pos), pos), pos);
    loop->body.push_back(std::move(take));
    for (auto& statement : body) loop->body.push_back(std::move(statement));

    auto block = std::make_unique<Stmt>();
    block->kind = Stmt::Kind::Block;
    block->pos = pos;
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
        return parseForIn(item);
    }

    if (!check(TokenKind::Semicolon))
        statement->initializer = parseForClause();

    if (statement->initializer && statement->initializer->kind == Stmt::Kind::Assign &&
        statement->initializer->target == nullptr && !statement->initializer->name.empty() &&
        check(TokenKind::Identifier) && peek().text == "to") {
        const std::string name = statement->initializer->name;
        const SourcePos namePos = statement->initializer->pos;
        ++current_;
        skipNewlines();
        auto endExpression = parseExpression();

        auto condition = std::make_unique<Expr>();
        condition->kind = Expr::Kind::Binary;
        condition->pos = namePos;
        condition->text = "<";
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
            "for expects 'to' or ';' after the initializer.",
            "Write for i = 0 to n { ... } or for i = 0; i < n; i = i + 1 { ... }.");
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
    skipNewlines();
    consume(TokenKind::LeftBrace, "Expected { after the repeat count.");
    statement->body = parseBlock();
    return statement;
}

int Parser::precedence(TokenKind kind) const {
    switch (kind) {
        case TokenKind::PipePipe: return 1;
        case TokenKind::AmpAmp: return 2;
        case TokenKind::EqualEqual: case TokenKind::BangEqual:
        case TokenKind::Less: case TokenKind::LessEqual:
        case TokenKind::Greater: case TokenKind::GreaterEqual: return 3;
        case TokenKind::Plus: case TokenKind::Minus: return 4;
        case TokenKind::Star: case TokenKind::Slash: case TokenKind::Percent: return 5;
        default: return 0;
    }
}

ExprPtr Parser::parseExpression(int minimumPrecedence) {
    auto left = parseUnary();
    while (precedence(peek().kind) >= minimumPrecedence) {
        const Token operation = tokens_[current_++];
        const int nextPrecedence = precedence(operation.kind) + 1;
        auto right = parseExpression(nextPrecedence);
        auto expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Binary;
        expression->pos = operation.pos;
        expression->text = operation.text;
        expression->left = std::move(left);
        expression->right = std::move(right);
        left = std::move(expression);
    }
    return left;
}

ExprPtr Parser::parseUnary() {
    if (match(TokenKind::Minus) || match(TokenKind::Bang)) {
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
    if (match(TokenKind::String)) return parseString(tokens_[current_ - 1]);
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
            if (!check(TokenKind::RightParen)) {
                do { expression->arguments.push_back(parseExpression()); }
                while (match(TokenKind::Comma));
            }
            consume(TokenKind::RightParen, "Expected ) after call arguments.");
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
    } else if (match(TokenKind::LeftParen)) {
        expression = parseExpression();
        consume(TokenKind::RightParen, "Expected ) after expression.");
    } else {
        diagnostics_.error(peek().pos, "K105", "Expected an expression.",
                           "A value can be a number, variable, function call, string, array, or arithmetic expression.");
        expression = std::make_unique<Expr>();
        expression->kind = Expr::Kind::Integer;
        expression->pos = peek().pos;
        if (!check(TokenKind::End)) ++current_;
        return expression;
    }

    while (true) {
        if (match(TokenKind::Dot)) {
            const Token member = consumeName("Expected a name after dot.");
            auto access = std::make_unique<Expr>();
            access->kind = Expr::Kind::Member;
            access->pos = member.pos;
            access->text = member.text;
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

ExprPtr Parser::parseString(const Token& token) {
    auto expression = std::make_unique<Expr>();
    expression->kind = Expr::Kind::String;
    expression->pos = token.pos;
    const std::string& value = token.text;
    std::size_t cursor = 0;
    while (cursor < value.size()) {
        const std::size_t opening = value.find('{', cursor);
        if (opening == std::string::npos) {
            expression->stringParts.push_back({value.substr(cursor), nullptr, token.pos});
            break;
        }
        if (opening > cursor)
            expression->stringParts.push_back({value.substr(cursor, opening - cursor), nullptr, token.pos});
        const std::size_t closing = value.find('}', opening + 1);
        if (closing == std::string::npos) {
            diagnostics_.error(token.pos, "K106", "Unclosed string interpolation.",
                               "Close the expression with } or escape the brace.");
            expression->stringParts.push_back({value.substr(opening), nullptr, token.pos});
            break;
        }
        const std::string inner = value.substr(opening + 1, closing - opening - 1);
        const int column = token.pos.column + static_cast<int>(opening) + 2;
        Parser inlineParser(file_, inner, diagnostics_, token.pos.line, column);
        auto valueExpression = inlineParser.parseExpressionOnly();
        expression->stringParts.push_back({"", std::move(valueExpression),
            SourcePos{token.pos.file, token.pos.line, column}});
        cursor = closing + 1;
    }
    if (value.empty()) expression->stringParts.push_back({"", nullptr, token.pos});
    return expression;
}

void Parser::recoverStatement() {
    while (!check(TokenKind::End) && !check(TokenKind::Newline) &&
           !check(TokenKind::RightBrace)) ++current_;
}
}
