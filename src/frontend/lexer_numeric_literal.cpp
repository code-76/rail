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
 *   Numeric literal scanning for integers, floats, and prefixed hexadecimal forms.
 */

#include "rail/frontend/lexer.hpp"

#include <cctype>

namespace rail::frontend
{
    // Function: Lexer::lexNumber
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
    Token Lexer::lexNumber()
    {
        const auto location = core::SourceLocation{filePath_, line_, column_};
        std::string text;

        const auto isDecimalDigit = [](const char ch)
        {
            return std::isdigit(static_cast<unsigned char>(ch)) != 0;
        };

        const auto isHexDigit = [](const char ch)
        {
            return std::isxdigit(static_cast<unsigned char>(ch)) != 0;
        };

        if ((peek() == 'F' || peek() == 'f') && peek(1) == '0' && (peek(2) == 'x' || peek(2) == 'X'))
            text.push_back(advance());

        if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X'))
        {
            text.push_back(advance());
            text.push_back(advance());
            while (!atEnd())
            {
                const char c = peek();
                if (isHexDigit(c))
                {
                    text.push_back(advance());
                    continue;
                }
                if (c == '_' && isHexDigit(peek(1)) && !text.empty() && isHexDigit(text.back()))
                {
                    text.push_back(advance());
                    continue;
                }
                break;
            }
            return makeToken(TokenKind::IntegerLiteral, std::move(text), location);
        }

        bool sawDot = false;
        while (!atEnd())
        {
            const char c = peek();
            if (isDecimalDigit(c))
            {
                text.push_back(advance());
                continue;
            }
            if (c == '_' && isDecimalDigit(peek(1)) && !text.empty() && isDecimalDigit(text.back()))
            {
                text.push_back(advance());
                continue;
            }
            if (c == '.' && !sawDot)
            {
                if (peek(1) == '.')
                    break;
                sawDot = true;
                text.push_back(advance());
                continue;
            }
            break;
        }

        if (sawDot && (peek() == 'f' || peek() == 'F'))
            text.push_back(advance());

        return makeToken(sawDot ? TokenKind::FloatingLiteral : TokenKind::IntegerLiteral, std::move(text), location);
    }
}
