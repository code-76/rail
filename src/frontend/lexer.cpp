/*
 * Rail Programming Language
 * Copyright (c) Code-76
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * This file is part of the official Rail Programming Language rolling-release
 * distribution maintained under the rail-lang organization.
 * Repository: https://github.com/rail-lang/rail
 * Website: https://rail-lang.xyz
 */

/*
 * Overview:
 *   Public lexer entry points and token-stream orchestration.
 */

#include "rail/frontend/lexer.hpp"

#include <cctype>

#include "rail/core/diagnostic.hpp"

namespace rail::frontend
{
    Lexer::Lexer(std::string filePath, std::string source)
        : filePath_(std::move(filePath)), source_(std::move(source)) {}

    // Function: Lexer::tokenize
    // Area: frontend parsing and source loading.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    std::vector<Token> Lexer::tokenize()
    {
        std::vector<Token> tokens;

        while (!atEnd())
        {
            skipWhitespaceAndComments();
            if (atEnd())
                break;

            const auto location = core::SourceLocation{filePath_, line_, column_};
            const char c = peek();

            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || ((c == 'F' || c == 'f') && peek(1) == '0' && (peek(2) == 'x' || peek(2) == 'X')))
            {
                if ((c == 'F' || c == 'f') && peek(1) == '0' && (peek(2) == 'x' || peek(2) == 'X'))
                    tokens.push_back(lexNumber());
                else
                    tokens.push_back(lexIdentifierOrKeyword());
                continue;
            }

            if (std::isdigit(static_cast<unsigned char>(c)))
            {
                tokens.push_back(lexNumber());
                continue;
            }

            if (c == '$' && peek(1) == '"')
            {
                tokens.push_back(lexString(true));
                continue;
            }

            if (c == '"')
            {
                tokens.push_back(lexString(false));
                continue;
            }

            if (c == '\'')
            {
                tokens.push_back(lexChar());
                continue;
            }

            switch (advance())
            {
            case '@':
                tokens.push_back(makeToken(TokenKind::At, "@", location));
                break;
            case '#':
                tokens.push_back(makeToken(TokenKind::Hash, "#", location));
                break;
            case '(':
                tokens.push_back(makeToken(TokenKind::LParen, "(", location));
                break;
            case ')':
                tokens.push_back(makeToken(TokenKind::RParen, ")", location));
                break;
            case '{':
                tokens.push_back(makeToken(TokenKind::LBrace, "{", location));
                break;
            case '}':
                tokens.push_back(makeToken(TokenKind::RBrace, "}", location));
                break;
            case '[':
                tokens.push_back(makeToken(TokenKind::LBracket, "[", location));
                break;
            case ']':
                tokens.push_back(makeToken(TokenKind::RBracket, "]", location));
                break;
            case ':':
                tokens.push_back(makeToken(TokenKind::Colon, ":", location));
                break;
            case ';':
                tokens.push_back(makeToken(TokenKind::Semicolon, ";", location));
                break;
            case ',':
                tokens.push_back(makeToken(TokenKind::Comma, ",", location));
                break;
            case '?':
                tokens.push_back(makeToken(TokenKind::Question, "?", location));
                break;
            case '.':
                if (match('.'))
                {
                    if (match('.'))
                        tokens.push_back(makeToken(TokenKind::Ellipsis, "...", location));
                    else
                        tokens.push_back(makeToken(TokenKind::DotDot, "..", location));
                }
                else
                {
                    tokens.push_back(makeToken(TokenKind::Dot, ".", location));
                }
                break;
            case '=':
                if (match('='))
                    tokens.push_back(makeToken(TokenKind::EqualEqual, "==", location));
                else
                    tokens.push_back(makeToken(TokenKind::Assign, "=", location));
                break;
            case '!':
                if (match('='))
                    tokens.push_back(makeToken(TokenKind::BangEqual, "!=", location));
                else
                    tokens.push_back(makeToken(TokenKind::Bang, "!", location));
                break;
            case '<':
                if (match('<'))
                    tokens.push_back(makeToken(TokenKind::ShiftLeft, "<<", location));
                else if (match('='))
                    tokens.push_back(makeToken(TokenKind::LessEqual, "<=", location));
                else
                    tokens.push_back(makeToken(TokenKind::Less, "<", location));
                break;
            case '>':
                if (match('>'))
                    tokens.push_back(makeToken(TokenKind::ShiftRight, ">>", location));
                else if (match('='))
                    tokens.push_back(makeToken(TokenKind::GreaterEqual, ">=", location));
                else
                    tokens.push_back(makeToken(TokenKind::Greater, ">", location));
                break;
            case '+':
                if (match('+'))
                    tokens.push_back(makeToken(TokenKind::PlusPlus, "++", location));
                else if (match('='))
                    tokens.push_back(makeToken(TokenKind::PlusAssign, "+=", location));
                else
                    tokens.push_back(makeToken(TokenKind::Plus, "+", location));
                break;
            case '-':
                if (match('-'))
                    tokens.push_back(makeToken(TokenKind::MinusMinus, "--", location));
                else if (match('='))
                    tokens.push_back(makeToken(TokenKind::MinusAssign, "-=", location));
                else if (match('>'))
                    tokens.push_back(makeToken(TokenKind::Arrow, "->", location));
                else
                    tokens.push_back(makeToken(TokenKind::Minus, "-", location));
                break;
            case '*':
                if (match('='))
                    tokens.push_back(makeToken(TokenKind::StarEqual, "*=", location));
                else
                    tokens.push_back(makeToken(TokenKind::Star, "*", location));
                break;
            case '&':
                if (match('&'))
                    tokens.push_back(makeToken(TokenKind::AmpAmp, "&&", location));
                else
                    tokens.push_back(makeToken(TokenKind::Ampersand, "&", location));
                break;
            case '|':
                if (match('|'))
                    tokens.push_back(makeToken(TokenKind::PipePipe, "||", location));
                else
                    tokens.push_back(makeToken(TokenKind::Pipe, "|", location));
                break;
            case '/':
                tokens.push_back(makeToken(TokenKind::Slash, "/", location));
                break;
            case '%':
                tokens.push_back(makeToken(TokenKind::Percent, "%", location));
                break;
            case '^':
                tokens.push_back(makeToken(TokenKind::Caret, "^", location));
                break;
            default:
                core::throwDiagnostic(location, std::string("unexpected character '") + c + "'");
            }
        }

        tokens.push_back(Token{TokenKind::EndOfFile, "", core::SourceLocation{filePath_, line_, column_}});
        return tokens;
    }

    // Function: Lexer::makeToken
    // Area: frontend parsing and source loading.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    Token Lexer::makeToken(TokenKind kind, std::string lexeme, core::SourceLocation location) const
    {
        return Token{kind, std::move(lexeme), std::move(location)};
    }
}
