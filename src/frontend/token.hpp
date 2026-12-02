#pragma once

#include "../core/diagnostic.hpp"
#include <cstdint>
#include <string>

namespace kith {
enum class TokenKind {
    End, Newline, Identifier, Integer, Float, String, Directive,
    LeftBrace, RightBrace, LeftParen, RightParen, LeftBracket, RightBracket, Comma, Dot, Semicolon, Colon,
    Plus, Minus, Star, Slash, Percent,
    Equal, EqualEqual, Bang, BangEqual, AmpAmp, PipePipe,
    Less, LessEqual, Greater, GreaterEqual,
    Amp, Pipe, Caret, Tilde, ShiftLeft, ShiftRight, ShiftRightLogical,
    CompoundAssign,
    Func, Struct, Fixed, If, Elif, Else, While, For, Repeat, Match, Global, Free, Break, Continue, Return, True, False
};

struct Token {
    TokenKind kind = TokenKind::End;
    std::string text;
    SourcePos pos;
    std::int64_t integer = 0;
    double floating = 0.0;
};
}
