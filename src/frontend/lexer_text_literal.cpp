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
 *   Character and string literal scanning, including interpolated string handling.
 */

#include "rail/frontend/lexer.hpp"

#include "rail/core/diagnostic.hpp"

namespace rail::frontend
{
    // Function: Lexer::lexChar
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
    Token Lexer::lexChar()
    {
        const auto location = core::SourceLocation{filePath_, line_, column_};
        std::string text;
        (void)advance();

        if (atEnd())
            core::throwDiagnostic(location, "unterminated char literal");

        if (peek() == '\'')
        {
            (void)advance();
            return makeToken(TokenKind::CharLiteral, std::string(1, '\0'), location);
        }

        char value = 0;
        const char c = advance();
        if (c == '\\')
        {
            if (atEnd())
                core::throwDiagnostic(location, "unterminated char escape");
            const char esc = advance();
            switch (esc)
            {
            case 'n': value = '\n'; break;
            case 'r': value = '\r'; break;
            case 't': value = '\t'; break;
            case '0': value = '\0'; break;
            case 'a': value = '\a'; break;
            case 'b': value = '\b'; break;
            case 'f': value = '\f'; break;
            case 'v': value = '\v'; break;
            case '?': value = '?'; break;
            case '"': value = '"'; break;
            case '\'': value = '\''; break;
            case '\\': value = '\\'; break;
            default: value = esc; break;
            }
        }
        else
        {
            value = c;
        }

        if (!match('\''))
            core::throwDiagnostic(location, "unterminated char literal");

        text.push_back(value);
        return makeToken(TokenKind::CharLiteral, std::move(text), location);
    }

    // Function: Lexer::lexString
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
    Token Lexer::lexString(bool isInterpolated)
    {
        const auto location = core::SourceLocation{filePath_, line_, column_};
        std::string text;

        if (isInterpolated)
            (void)advance();
        (void)advance();

        int interpolationDepth = 0;
        bool exprInString = false;
        bool exprInChar = false;
        bool exprEscaped = false;

        while (!atEnd())
        {
            const char c = advance();

            if (isInterpolated && interpolationDepth > 0)
            {
                text.push_back(c);

                if (exprEscaped)
                {
                    exprEscaped = false;
                    continue;
                }

                if ((exprInString || exprInChar) && c == '\\')
                {
                    exprEscaped = true;
                    continue;
                }

                if (exprInString)
                {
                    if (c == '"')
                        exprInString = false;
                    continue;
                }

                if (exprInChar)
                {
                    if (c == '\'')
                        exprInChar = false;
                    continue;
                }

                if (c == '"')
                {
                    exprInString = true;
                    continue;
                }

                if (c == '\'')
                {
                    exprInChar = true;
                    continue;
                }

                if (c == '{')
                {
                    ++interpolationDepth;
                    continue;
                }

                if (c == '}')
                {
                    --interpolationDepth;
                    continue;
                }

                continue;
            }

            if (isInterpolated && c == '{')
            {
                text.push_back(c);
                interpolationDepth = 1;
                exprInString = false;
                exprInChar = false;
                exprEscaped = false;
                continue;
            }

            if (c == '"')
            {
                return makeToken(isInterpolated ? TokenKind::InterpolatedStringLiteral : TokenKind::StringLiteral,
                                 std::move(text),
                                 location);
            }

            if (c == '\\' && !atEnd())
            {
                text.push_back(c);
                text.push_back(advance());
                continue;
            }

            text.push_back(c);
        }

        core::throwDiagnostic(location, "unterminated string literal");
    }
}
