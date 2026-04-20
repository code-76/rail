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
 *   Parser implementation partition.
 */

#include "rail/frontend/parser.hpp"
#include "parser_detail.hpp"

#include <cctype>
#include <utility>

#include "rail/core/diagnostic.hpp"

namespace rail::frontend
{

using namespace detail;


    Parser::Parser(std::vector<Token> tokens, std::string filePath)
        : tokens_(std::move(tokens)), filePath_(std::move(filePath)) {}

    // Function: Parser::parseProgram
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
    std::unique_ptr<ast::Program> Parser::parseProgram()
    {
        auto program = std::make_unique<ast::Program>();
        program->location = core::SourceLocation{filePath_, 1, 1};

        while (!atEnd() || !pendingDeclarations_.empty())
        {
            if (!pendingDeclarations_.empty())
            {
                program->declarations.push_back(std::move(pendingDeclarations_.front()));
                pendingDeclarations_.pop_front();
                continue;
            }
            if (auto decl = parseTopLevel())
                program->declarations.push_back(std::move(decl));
        }

        return program;
    }

    // Function: Parser::atEnd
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
    bool Parser::atEnd() const noexcept
    {
        return current().kind == TokenKind::EndOfFile;
    }

    // Function: Parser::current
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    const Token &Parser::current() const noexcept
    {
        return tokens_[index_];
    }

    // Function: Parser::previous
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    const Token &Parser::previous() const noexcept
    {
        return tokens_[index_ - 1];
    }

    // Function: Parser::advance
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    const Token &Parser::advance() noexcept
    {
        if (!atEnd())
        {
            ++index_;
        }
        return previous();
    }

    // Function: Parser::check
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    bool Parser::check(TokenKind kind) const noexcept
    {
        if (atEnd())
        {
            return false;
        }
        return current().kind == kind;
    }

    // Function: Parser::match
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
    bool Parser::match(TokenKind kind) noexcept
    {
        if (!check(kind))
        {
            return false;
        }
        (void)advance();
        return true;
    }

    // Function: Parser::expect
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    const Token &Parser::expect(TokenKind kind, const std::string &message)
    {
        if (!check(kind))
            throwExpectedToken(kind, message);
        return advance();
    }

    // Function: Parser::throwExpectedToken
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    [[noreturn]] void Parser::throwExpectedToken(TokenKind kind, const std::string &message) const
    {
        const auto &token = current();
        std::string finalMessage = message;
        finalMessage += "; found ";
        finalMessage += describeTokenForDiagnostic(token);
        core::throwDiagnostic(token.location, finalMessage, expectationHint(kind));
    }

    // Function: Parser::emitParserWarning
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
    void Parser::emitParserWarning(const core::SourceLocation &location, const std::string &message, const std::string &hint) const
    {
        core::emitWarning(location, message, hint);
    }
    // Function: Parser::parseAnnotations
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    std::vector<ast::Annotation> Parser::parseAnnotations()
    {
        std::vector<ast::Annotation> annotations;

        auto isAtomToken = [](TokenKind kind) -> bool
        {
            switch (kind)
            {
                case TokenKind::Identifier:
                case TokenKind::IntegerLiteral:
                case TokenKind::FloatingLiteral:
                case TokenKind::StringLiteral:
                case TokenKind::InterpolatedStringLiteral:
                case TokenKind::CharLiteral:
                case TokenKind::KwExtern:
                case TokenKind::KwFn:
                case TokenKind::KwContinue:
                case TokenKind::KwReturn:
                case TokenKind::KwLet:
                case TokenKind::KwConst:
                case TokenKind::KwIf:
                case TokenKind::KwElse:
                case TokenKind::KwWhile:
                case TokenKind::KwFor:
                case TokenKind::KwDo:
                case TokenKind::KwVoid:
                case TokenKind::KwBool:
                case TokenKind::KwInt:
                case TokenKind::KwShort:
                case TokenKind::KwLong:
                case TokenKind::KwUInt:
                case TokenKind::KwDouble:
                case TokenKind::KwFloat:
                case TokenKind::KwChar:
                case TokenKind::KwByte:
                case TokenKind::KwString:
                case TokenKind::KwTrue:
                case TokenKind::KwFalse:
                case TokenKind::KwPrivate:
                case TokenKind::KwPub:
                case TokenKind::KwStatic:
                case TokenKind::KwSelf:
                case TokenKind::KwSwitch:
                case TokenKind::KwCase:
                case TokenKind::KwDefault:
                case TokenKind::KwMatch:
                case TokenKind::KwEnum:
                case TokenKind::KwBreak:
                case TokenKind::KwExport:
                case TokenKind::KwNull:
                case TokenKind::KwNamespace:
                case TokenKind::KwModule:
                case TokenKind::KwMod:
                case TokenKind::KwType:
                case TokenKind::KwStruct:
                    return true;
                default:
                    return false;
            }
        };

        auto consumeAtom = [&](const std::string &message) -> std::string
        {
            if (!isAtomToken(current().kind))
                core::throwDiagnostic(current().location, message);
            return advance().lexeme;
        };

        auto parseAnnotationItem = [&](const core::SourceLocation &location) -> ast::Annotation
        {
            ast::Annotation ann;
            ann.location = location;
            ann.gated = false;
            if (match(TokenKind::Bang))
                core::throwDiagnostic(previous().location, "attributes no longer use '!'; write #[name] directly");
            const std::string rawName = consumeAtom("expected attribute name");
            if (match(TokenKind::LParen))
            {
                if (!check(TokenKind::RParen))
                {
                    ann.argument = consumeAtom("expected annotation argument inside parentheses");
                    if (match(TokenKind::Comma))
                        ann.secondaryArgument = consumeAtom("expected second annotation argument inside parentheses");
                }
                (void)expect(TokenKind::RParen, "expected ')' after annotation arguments");
            }

            if (rawName == "inline") { ann.name = "inline"; }
            else if (rawName == "entry") { ann.name = "entry"; }
            else if (rawName == "link") { ann.name = "link"; }
            else if (rawName == "deprecated" || rawName == "Deprecated") { ann.name = "Deprecated"; }
            else if (rawName == "experimental" || rawName == "Experimental") { ann.name = "Experimental"; }
            else if (rawName == "unsafe" || rawName == "Unsafe") { ann.name = "Unsafe"; }
            else if (rawName == "safe" || rawName == "Safe") { ann.name = "Safe"; }
            else if (rawName == "strict_return" || rawName == "StrictReturn") { ann.name = "StrictReturn"; }
            else if (rawName == "warning" || rawName == "Warning") { ann.name = "Warning"; }
            else if (rawName == "todo" || rawName == "Todo") { ann.name = "Todo"; }
            else if (rawName == "review" || rawName == "Review") { ann.name = "Review"; }
            else if (rawName == "audit" || rawName == "Audit") { ann.name = "Audit"; }
            else if (rawName == "notice" || rawName == "Notice") { ann.name = "Notice"; }
            else if (rawName == "trace" || rawName == "Trace") { ann.name = "Trace"; }
            else if (rawName == "align" || rawName == "Align") { ann.name = "Align"; }
            else if (rawName == "pack" || rawName == "Pack") { ann.name = "Pack"; }
            else if (rawName == "layout" || rawName == "Layout") { ann.name = "Layout"; }
            else if (rawName == "section" || rawName == "Section") { ann.name = "Section"; }
            else if (rawName == "export" || rawName == "Export") { ann.name = "Export"; }
            else if (rawName == "alias" || rawName == "Alias") { ann.name = "Alias"; }
            else if (rawName == "calling_conv" || rawName == "CallingConv") { ann.name = "CallingConv"; }
            else if (rawName == "target" || rawName == "Target") { ann.name = "Target"; }
            else if (rawName == "optimize" || rawName == "Optimize") { ann.name = "Optimize"; }
            else if (rawName == "since" || rawName == "Since") { ann.name = "Since"; }
            else if (rawName == "feature" || rawName == "Feature") { ann.name = "Feature"; }
            else if (rawName == "default" || rawName == "Default") { ann.name = "Default"; }
            else if (rawName == "range" || rawName == "Range") { ann.name = "Range"; }
            else if (rawName == "clamp" || rawName == "Clamp") { ann.name = "Clamp"; }
            else if (rawName == "thread_local" || rawName == "ThreadLocal") { ann.name = "ThreadLocal"; }
            else if (rawName == "no_init" || rawName == "NoInit") { ann.name = "NoInit"; }
            else if (rawName == "pinned" || rawName == "Pinned") { ann.name = "Pinned"; }
            else if (rawName == "readonly" || rawName == "Readonly") { ann.name = "Readonly"; }
            else if (rawName == "writeonly" || rawName == "Writeonly") { ann.name = "Writeonly"; }
            else if (rawName == "pure" || rawName == "Pure") { ann.name = "Pure"; }
            else if (rawName == "cold" || rawName == "Cold") { ann.name = "Cold"; }
            else if (rawName == "intrinsic" || rawName == "Intrinsic") { ann.name = "Intrinsic"; }
            else if (rawName == "builtin" || rawName == "Builtin") { ann.name = "Builtin"; }
            else if (rawName == "Namespace") { ann.name = "Namespace"; }
            else
                core::throwDiagnostic(location, "unknown builtin @" + rawName + "; declaration properties use #[...]");
            return ann;
        };

        auto canonicalizeSharpAttribute = [&](const core::SourceLocation &location,
                                              const std::string &rawName,
                                              const std::string &arg,
                                              const std::string &arg2,
                                              bool bracketForm) -> ast::Annotation
        {
            ast::Annotation ann;
            ann.location = location;
            ann.gated = false;

            if (rawName == "inline") { ann.name = "inline"; }
            else if (rawName == "entry") { ann.name = "entry"; }
            else if (rawName == "link") { ann.name = "link"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "deprecated") { ann.name = "Deprecated"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "experimental") { ann.name = "Experimental"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "unsafe" || rawName == "Unsafe") { ann.name = "Unsafe"; }
            else if (rawName == "safe" || rawName == "Safe") { ann.name = "Safe"; }
            else if (rawName == "strict_return" || rawName == "StrictReturn") { ann.name = "StrictReturn"; }
            else if (rawName == "warning") { ann.name = "Warning"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "todo") { ann.name = "Todo"; ann.argument = arg; }
            else if (rawName == "review") { ann.name = "Review"; ann.argument = arg; }
            else if (rawName == "audit") { ann.name = "Audit"; ann.argument = arg; }
            else if (rawName == "notice") { ann.name = "Notice"; ann.argument = arg; }
            else if (rawName == "trace") { ann.name = "Trace"; ann.argument = arg; }
            else if (rawName == "align") { ann.name = "Align"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "pack") { ann.name = "Pack"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "layout") { ann.name = "Layout"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "section") { ann.name = "Section"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "export") { ann.name = "Export"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "alias") { ann.name = "Alias"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "calling_conv") { ann.name = "CallingConv"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "target") { ann.name = "Target"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "optimize") { ann.name = "Optimize"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "since") { ann.name = "Since"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "feature") { ann.name = "Feature"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "default") { ann.name = "Default"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "range") { ann.name = "Range"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "clamp") { ann.name = "Clamp"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "thread_local" || rawName == "ThreadLocal") { ann.name = "ThreadLocal"; }
            else if (rawName == "no_init" || rawName == "NoInit") { ann.name = "NoInit"; }
            else if (rawName == "pinned" || rawName == "Pinned") { ann.name = "Pinned"; }
            else if (rawName == "readonly" || rawName == "Readonly") { ann.name = "Readonly"; }
            else if (rawName == "writeonly" || rawName == "Writeonly") { ann.name = "Writeonly"; }
            else if (rawName == "pure" || rawName == "Pure") { ann.name = "Pure"; }
            else if (rawName == "cold" || rawName == "Cold") { ann.name = "Cold"; }
            else if (rawName == "intrinsic") { ann.name = "Intrinsic"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "builtin") { ann.name = "Builtin"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "index") { ann.name = "Index"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "constructor") { ann.name = "struct"; ann.argument = "Initializer"; }
            else if (rawName == "strict" && arg == "initialize" && arg2.empty()) { ann.name = "Strict"; ann.argument = "Initialize"; }
            else if (rawName == "noinline") { ann.name = "struct"; ann.argument = "NoInline"; }
            else if (rawName == "CONSTRUCTOR") { ann.name = "struct"; ann.argument = "Initializer"; }
            else if (rawName == "INDEX") { ann.name = "Index"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "STRICT") { ann.name = "Strict"; ann.argument = "Initialize"; }
            else if (rawName == "NOINLINE") { ann.name = "struct"; ann.argument = "NoInline"; }
            else if (rawName == "ALIGN") { ann.name = "Align"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "PACK") { ann.name = "Pack"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "LAYOUT") { ann.name = "Layout"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "SECTION") { ann.name = "Section"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "EXPORT") { ann.name = "Export"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "ALIAS") { ann.name = "Alias"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "CALLINGCONV") { ann.name = "CallingConv"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "TARGET") { ann.name = "Target"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "OPTIMIZE") { ann.name = "Optimize"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "SINCE") { ann.name = "Since"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "FEATURE") { ann.name = "Feature"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "DEFAULT") { ann.name = "Default"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "RANGE") { ann.name = "Range"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "CLAMP") { ann.name = "Clamp"; ann.argument = arg; ann.secondaryArgument = arg2; }
            else if (rawName == "THREADLOCAL") { ann.name = "ThreadLocal"; }
            else if (rawName == "NOINIT") { ann.name = "NoInit"; }
            else if (rawName == "PINNED") { ann.name = "Pinned"; }
            else if (rawName == "READONLY") { ann.name = "Readonly"; }
            else if (rawName == "WRITEONLY") { ann.name = "Writeonly"; }
            else if (rawName == "PURE") { ann.name = "Pure"; }
            else if (rawName == "COLD") { ann.name = "Cold"; }
            else
                core::throwDiagnostic(location, "unknown attribute '#[" + rawName + "]'");

            if (!bracketForm && (ann.name == "struct" || ann.name == "Strict"))
                core::throwDiagnostic(location, "attribute '#[" + rawName + "]' requires bracket-form arguments");
            return ann;
        };

        auto parseLowLevelProperty = [&](const core::SourceLocation &location) -> ast::Annotation
        {
            if (match(TokenKind::At))
            {
                auto aliasType = parseType(false);
                ast::Annotation ann;
                ann.location = location;
                ann.gated = false;
                ann.name = "ImplicitAlias";
                ann.argument = core::toString(aliasType);
                return ann;
            }

            const std::string rawName = consumeAtom("expected attribute name inside '#[...]'");
            std::string arg;
            std::string arg2;
            bool bracketForm = false;
            if (match(TokenKind::LBracket))
            {
                bracketForm = true;
                if (!check(TokenKind::RBracket))
                {
                    arg = consumeAtom("expected attribute argument inside '#[...]'");
                    if (match(TokenKind::Comma))
                        arg2 = consumeAtom("expected second attribute argument inside '#[...]'");
                }
                (void)expect(TokenKind::RBracket, "expected ']' after '#[...]' arguments");
            }
            else if (match(TokenKind::LParen))
            {
                if (!check(TokenKind::RParen))
                {
                    arg = consumeAtom("expected attribute argument inside '#[...]'");
                    if (match(TokenKind::Comma))
                        arg2 = consumeAtom("expected second attribute argument inside '#[...]'");
                }
                (void)expect(TokenKind::RParen, "expected ')' after '#[...]' arguments");
            }
            return canonicalizeSharpAttribute(location, rawName, arg, arg2, bracketForm);
        };

        while (true)
        {
            if (match(TokenKind::At))
            {
                annotations.push_back(parseAnnotationItem(previous().location));
                continue;
            }

            if (check(TokenKind::Hash) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::LBracket)
            {
                const auto location = current().location;
                (void)advance();
                (void)advance();
                annotations.push_back(parseLowLevelProperty(location));
                (void)expect(TokenKind::RBracket, "expected ']' after '#[...]' property");
                continue;
            }

            const bool legacyDoubleBracketProperty =
                check(TokenKind::LBracket) &&
                (index_ + 1) < tokens_.size() &&
                tokens_[index_ + 1].kind == TokenKind::LBracket;
            if (legacyDoubleBracketProperty)
                core::throwDiagnostic(current().location, "invalid property syntax");

            break;
        }
        return annotations;
    }

    // Function: Parser::qualifyDeclaration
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
    void Parser::qualifyDeclaration(ast::Decl &decl)
    {
        if (namespaceStack_.empty())
            return;

        const std::string prefix = currentNamespacePrefix();

        auto qualify = [&](std::string &name)
        {
            if (name.find("::") == std::string::npos)
                name = prefix + "::" + name;
        };

        if (auto *fn = dynamic_cast<ast::FunctionDecl *>(&decl))
        {
            qualify(fn->name);
            return;
        }
        if (auto *ext = dynamic_cast<ast::ExternDecl *>(&decl))
        {
            qualify(ext->name);
            return;
        }
        if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(&decl))
        {
            qualify(global->name);
            return;
        }
        if (auto *klass = dynamic_cast<ast::ClassDecl *>(&decl))
        {
            qualify(klass->name);
            return;
        }
        if (auto *en = dynamic_cast<ast::EnumDecl *>(&decl))
        {
            qualify(en->name);
            return;
        }
        if (auto *typeAlias = dynamic_cast<ast::TypeAliasDecl *>(&decl))
        {
            qualify(typeAlias->name);
            return;
        }
        if (auto *typeTemplate = dynamic_cast<ast::TypeTemplateDecl *>(&decl))
        {
            qualify(typeTemplate->name);
            return;
        }
    }


    void Parser::qualifyStatement(ast::Stmt &stmt)
    {
        if (namespaceStack_.empty())
            return;

        auto qualifyName = [&](std::string &name)
        {
            if (name.find("::") == std::string::npos)
                name = currentNamespacePrefix() + "::" + name;
        };

        if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(&stmt))
        {
            qualifyName(variable->name);
            return;
        }
        if (auto *localFn = dynamic_cast<ast::LocalFunctionDeclStmt *>(&stmt))
        {
            qualifyName(localFn->name);
            return;
        }
        if (auto *localType = dynamic_cast<ast::LocalTypeDeclStmt *>(&stmt))
        {
            if (localType->decl)
                qualifyDeclaration(*localType->decl);
            return;
        }
        if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(&stmt))
        {
            for (auto &child : group->statements)
                qualifyStatement(*child);
        }
    }

    // Function: Parser::parseNamespaceBlock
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    void Parser::parseNamespaceBlock()
    {
        const auto &nameToken = expect(TokenKind::StringLiteral, "expected namespace name string");
        if (nameToken.lexeme.empty())
            core::throwDiagnostic(nameToken.location, "namespace name cannot be empty");

        namespaceStack_.push_back(nameToken.lexeme);
        (void)expect(TokenKind::LBrace, "expected '{' to start namespace body");

        while (!check(TokenKind::RBrace) && !atEnd())
        {
            auto annotations = parseAnnotations();

            if (match(TokenKind::KwNamespace))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(annotations.front().location, "properties cannot be applied to namespace blocks");
                parseNamespaceBlock();
                continue;
            }

            std::unique_ptr<ast::Decl> decl;

            const bool isPublic = match(TokenKind::KwPub);
            if (match(TokenKind::KwPrivate))
                core::throwDiagnostic(previous().location, "invalid keyword 'private'");
            const bool isPrivateDecl = !isPublic;

            if (match(TokenKind::KwExtern))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, types, and variables");
                decl = parseExternDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwFn))
            {
                decl = parseFunctionDecl(false, std::move(annotations), isPrivateDecl);
            }
            else if (match(TokenKind::KwExport))
            {
                if (match(TokenKind::KwFn))
                    decl = parseFunctionDecl(true, std::move(annotations), isPrivateDecl);
                else if (match(TokenKind::KwLet))
                {
                    decl = parseGlobalVarDecl(true, true, isPrivateDecl, std::move(annotations));
                }
                else if (match(TokenKind::KwConst))
                {
                    decl = parseGlobalVarDecl(false, true, isPrivateDecl, std::move(annotations));
                }
                else
                    core::throwDiagnostic(current().location, "expected fn, let or const after export inside namespace");
            }
            else if (match(TokenKind::KwLet))
            {
                decl = parseGlobalVarDecl(true, false, isPrivateDecl, std::move(annotations));
            }
            else if (match(TokenKind::KwConst))
            {
                decl = parseGlobalVarDecl(false, false, isPrivateDecl, std::move(annotations));
            }
            else if (match(TokenKind::KwClass))
            {
                core::throwDiagnostic(previous().location, "unexpected token 'class'; hint: use 'struct' with impl methods");
            }
            else if (match(TokenKind::KwGroup))
            {
                core::throwDiagnostic(previous().location, "unexpected token 'group'; hint: use 'struct'");
            }
            else if (match(TokenKind::KwEnum))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, types, and variables");
                decl = parseEnumDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwType))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties cannot be applied to type aliases");
                decl = parseTypeDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwStruct))
            {
                decl = parseStructDecl(isPrivateDecl, std::move(annotations));
            }
            else
            {
                core::throwDiagnostic(current().location, "expected namespace declaration");
            }

            if (decl != nullptr)
            {
                qualifyDeclaration(*decl);
                pendingDeclarations_.push_back(std::move(decl));
            }
        }

        (void)expect(TokenKind::RBrace, "expected '}' to close namespace body");
        namespaceStack_.pop_back();
    }


    void Parser::parseModuleBlock()
    {
        const auto &nameToken = expect(TokenKind::Identifier, "expected module name");
        if (nameToken.lexeme.empty())
            core::throwDiagnostic(nameToken.location, "module name cannot be empty");

        namespaceStack_.push_back(nameToken.lexeme);
        (void)expect(TokenKind::LBrace, "expected '{' to start module body");

        while (!check(TokenKind::RBrace) && !atEnd())
        {
            auto annotations = parseAnnotations();

            if (match(TokenKind::KwModule))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(annotations.front().location, "properties cannot be applied to module blocks");
                parseModuleBlock();
                continue;
            }

            std::unique_ptr<ast::Decl> decl;
            const bool isPublic = match(TokenKind::KwPub);
            const bool isModuleVisible = !isPublic && match(TokenKind::KwMod);
            if (match(TokenKind::KwPrivate))
                core::throwDiagnostic(previous().location, "invalid keyword 'private'");
            const bool isPrivateDecl = !isPublic;
            (void)isModuleVisible;

            if (match(TokenKind::KwExtern))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, types, and variables");
                decl = parseExternDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwFn))
            {
                decl = parseFunctionDecl(false, std::move(annotations), isPrivateDecl);
            }
            else if (match(TokenKind::KwExport))
            {
                if (match(TokenKind::KwFn))
                    decl = parseFunctionDecl(true, std::move(annotations), isPrivateDecl);
                else if (match(TokenKind::KwLet))
                    decl = parseGlobalVarDecl(true, true, isPrivateDecl, std::move(annotations));
                else if (match(TokenKind::KwConst))
                    decl = parseGlobalVarDecl(false, true, isPrivateDecl, std::move(annotations));
                else
                    core::throwDiagnostic(current().location, "expected fn, let or const after export inside module");
            }
            else if (match(TokenKind::KwLet))
            {
                decl = parseGlobalVarDecl(true, false, isPrivateDecl, std::move(annotations));
            }
            else if (match(TokenKind::KwConst))
            {
                decl = parseGlobalVarDecl(false, false, isPrivateDecl, std::move(annotations));
            }
            else if (match(TokenKind::KwEnum))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, types, and variables");
                decl = parseEnumDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwType))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties cannot be applied to type aliases");
                decl = parseTypeDecl(isPrivateDecl);
            }
            else if (match(TokenKind::KwStruct))
            {
                decl = parseStructDecl(isPrivateDecl, std::move(annotations));
            }
            else
            {
                core::throwDiagnostic(current().location, "expected module declaration");
            }

            if (decl != nullptr)
            {
                qualifyDeclaration(*decl);
                pendingDeclarations_.push_back(std::move(decl));
            }
        }

        (void)expect(TokenKind::RBrace, "expected '}' to close module body");
        namespaceStack_.pop_back();
    }

    // Function: Parser::currentNamespacePrefix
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
    std::string Parser::currentNamespacePrefix() const
    {
        std::string prefix;
        for (std::size_t i = 0; i < namespaceStack_.size(); ++i)
        {
            if (i != 0)
                prefix += "::";
            prefix += namespaceStack_[i];
        }
        return prefix;
    }

    // Function: Parser::resolveTypeName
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
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    std::string Parser::resolveTypeName(const std::string &rawName) const
    {
        if (rawName == "self")
            return rawName;

        if (knownTypeNames_.contains(rawName))
            return rawName;

        if (!namespaceStack_.empty())
        {
            const auto qualified = currentNamespacePrefix() + "::" + rawName;
            if (knownTypeNames_.contains(qualified))
                return qualified;
        }

        return rawName;
    }

}
