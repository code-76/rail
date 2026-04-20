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

#include <utility>

#include "rail/core/diagnostic.hpp"
#include "rail/frontend/lexer.hpp"

namespace rail::frontend
{

using namespace detail;


namespace {

std::unique_ptr<ast::Expr> cloneExprForMatch(const ast::Expr &expr)
{
    auto copyLoc = [&](auto *out) { out->location = expr.location; return std::unique_ptr<ast::Expr>(out); };

    if (const auto *n = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr)) { auto *o = new ast::IntegerLiteralExpr(); o->value=n->value; o->forceUnsigned=n->forceUnsigned; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr)) { auto *o = new ast::DoubleLiteralExpr(); o->value=n->value; o->isFloat=n->isFloat; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::BoolLiteralExpr *>(&expr)) { auto *o = new ast::BoolLiteralExpr(); o->value=n->value; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::StringLiteralExpr *>(&expr)) { auto *o = new ast::StringLiteralExpr(); o->value=n->value; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::CharLiteralExpr *>(&expr)) { auto *o = new ast::CharLiteralExpr(); o->value=n->value; return copyLoc(o); }
    if (dynamic_cast<const ast::NullLiteralExpr *>(&expr)) { auto *o = new ast::NullLiteralExpr(); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::VariableExpr *>(&expr)) { auto *o = new ast::VariableExpr(); o->name=n->name; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::ParenExpr *>(&expr)) { auto *o = new ast::ParenExpr(); o->preferVariadicCount=n->preferVariadicCount; o->operand = cloneExprForMatch(*n->operand); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::UnaryExpr *>(&expr)) { auto *o = new ast::UnaryExpr(); o->op=n->op; o->operand = cloneExprForMatch(*n->operand); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::BinaryExpr *>(&expr)) { auto *o = new ast::BinaryExpr(); o->op=n->op; o->left = cloneExprForMatch(*n->left); o->right = cloneExprForMatch(*n->right); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::TernaryExpr *>(&expr)) { auto *o = new ast::TernaryExpr(); o->condition=cloneExprForMatch(*n->condition); o->thenExpr=cloneExprForMatch(*n->thenExpr); o->elseExpr=cloneExprForMatch(*n->elseExpr); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::IfExpr *>(&expr)) { auto *o = new ast::IfExpr(); o->condition=cloneExprForMatch(*n->condition); o->thenExpr=cloneExprForMatch(*n->thenExpr); if(n->elseExpr) o->elseExpr=cloneExprForMatch(*n->elseExpr); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::CallExpr *>(&expr)) { auto *o = new ast::CallExpr(); o->callee=n->callee; o->templateArguments=n->templateArguments; for (const auto &a: n->arguments) o->arguments.push_back(cloneExprForMatch(*a)); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::IndexExpr *>(&expr)) { auto *o = new ast::IndexExpr(); o->object=cloneExprForMatch(*n->object); o->index=cloneExprForMatch(*n->index); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::SizeExpr *>(&expr)) { auto *o = new ast::SizeExpr(); o->object=cloneExprForMatch(*n->object); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::MemberExpr *>(&expr)) { auto *o = new ast::MemberExpr(); o->object=cloneExprForMatch(*n->object); o->member=n->member; return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::MethodCallExpr *>(&expr)) { auto *o = new ast::MethodCallExpr(); o->object=cloneExprForMatch(*n->object); o->method=n->method; o->resolvedOverloadKey=n->resolvedOverloadKey; o->returnsSelf=n->returnsSelf; for (const auto &a: n->arguments) o->arguments.push_back(cloneExprForMatch(*a)); return copyLoc(o); }
    if (const auto *n = dynamic_cast<const ast::BuiltinDataExpr *>(&expr)) { auto *o = new ast::BuiltinDataExpr(); o->name=n->name; o->typeArgument=n->typeArgument; for (const auto &a: n->arguments) o->arguments.push_back(cloneExprForMatch(*a)); return copyLoc(o); }

    core::throwDiagnostic(expr.location, "match expression does not support this value form yet");
}

} // namespace


    // Function: Parser::parseExpression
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
    std::unique_ptr<ast::Expr> Parser::parseExpression()
    {
        return parseConditional();
    }

    // Function: Parser::parseConditional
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
    std::unique_ptr<ast::Expr> Parser::parseConditional()
    {
        auto expr = parseLogicalOr();

        if (match(TokenKind::Question))
        {
            auto ternary = std::make_unique<ast::TernaryExpr>();
            ternary->location = expr->location;
            ternary->condition = std::move(expr);
            ternary->thenExpr = parseExpression();
            (void)expect(TokenKind::Colon, "expected ':' in ternary expression");
            ternary->elseExpr = parseConditional();
            return ternary;
        }

        return expr;
    }

    // Function: Parser::parseLogicalOr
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
    std::unique_ptr<ast::Expr> Parser::parseLogicalOr()
    {
        auto expr = parseLogicalAnd();

        while (match(TokenKind::PipePipe))
        {
            const auto op = previous();
            auto right = parseLogicalAnd();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseLogicalAnd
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
    std::unique_ptr<ast::Expr> Parser::parseLogicalAnd()
    {
        auto expr = parseBitwiseOr();

        while (match(TokenKind::AmpAmp))
        {
            const auto op = previous();
            auto right = parseBitwiseOr();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseBitwiseOr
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
    std::unique_ptr<ast::Expr> Parser::parseBitwiseOr()
    {
        auto expr = parseBitwiseXor();

        while (match(TokenKind::Pipe))
        {
            const auto op = previous();
            auto right = parseBitwiseXor();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseBitwiseXor
    std::unique_ptr<ast::Expr> Parser::parseBitwiseXor()
    {
        auto expr = parseBitwiseAnd();

        while (match(TokenKind::Caret))
        {
            const auto op = previous();
            auto right = parseBitwiseAnd();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseBitwiseAnd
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
    std::unique_ptr<ast::Expr> Parser::parseBitwiseAnd()
    {
        auto expr = parseEquality();

        while (match(TokenKind::Ampersand))
        {
            const auto op = previous();
            auto right = parseEquality();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseEquality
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
    std::unique_ptr<ast::Expr> Parser::parseEquality()
    {
        auto expr = parseComparison();

        while (match(TokenKind::EqualEqual) || match(TokenKind::BangEqual) || match(TokenKind::StarEqual))
        {
            const auto op = previous();
            auto right = parseComparison();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseComparison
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
    std::unique_ptr<ast::Expr> Parser::parseComparison()
    {
        auto expr = parseShift();

        while (true)
        {
            if (match(TokenKind::Less) || match(TokenKind::LessEqual))
            {
                const auto op = previous();
                auto right = parseShift();
                auto binary = std::make_unique<ast::BinaryExpr>();
                binary->location = op.location;
                binary->op = op.lexeme;
                binary->left = std::move(expr);
                binary->right = std::move(right);
                expr = std::move(binary);
                continue;
            }

            if (templateArgumentDepth_ != 0)
                break;

            if (match(TokenKind::Greater) || match(TokenKind::GreaterEqual))
            {
                const auto op = previous();
                auto right = parseShift();
                auto binary = std::make_unique<ast::BinaryExpr>();
                binary->location = op.location;
                binary->op = op.lexeme;
                binary->left = std::move(expr);
                binary->right = std::move(right);
                expr = std::move(binary);
                continue;
            }

            break;
        }

        return expr;
    }

    // Function: Parser::parseShift
    std::unique_ptr<ast::Expr> Parser::parseShift()
    {
        auto expr = parseAdditive();

        while (match(TokenKind::ShiftLeft) || match(TokenKind::ShiftRight))
        {
            const auto op = previous();
            auto right = parseAdditive();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseAdditive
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
    std::unique_ptr<ast::Expr> Parser::parseAdditive()
    {
        auto expr = parseMultiplicative();

        while (match(TokenKind::Plus) || match(TokenKind::Minus))
        {
            const auto op = previous();
            auto right = parseMultiplicative();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

    // Function: Parser::parseMultiplicative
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
    std::unique_ptr<ast::Expr> Parser::parseMultiplicative()
    {
        auto expr = parseUnary();

        while (match(TokenKind::Star) || match(TokenKind::Slash) || match(TokenKind::Percent))
        {
            const auto op = previous();
            auto right = parseUnary();
            auto binary = std::make_unique<ast::BinaryExpr>();
            binary->location = op.location;
            binary->op = op.lexeme;
            binary->left = std::move(expr);
            binary->right = std::move(right);
            expr = std::move(binary);
        }

        return expr;
    }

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
    // Function: Parser::parseUnary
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
    std::unique_ptr<ast::Expr> Parser::parseUnary()
    {
        if (match(TokenKind::Minus) || match(TokenKind::Ampersand) || match(TokenKind::Bang) || match(TokenKind::Star))
        {
            const auto op = previous();
            auto expr = std::make_unique<ast::UnaryExpr>();
            expr->location = op.location;
            expr->op = op.lexeme[0];
            expr->operand = parseUnary();
            return expr;
        }
        return parsePrimary();
    }

    // Function: parseBuiltinDataExpr
    // Area: frontend parsing and source loading.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
    [[nodiscard]] std::unique_ptr<ast::Expr> parseBuiltinDataExpr();
    // Function: Parser::parseBuiltinDataExpr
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
    std::unique_ptr<ast::Expr> Parser::parseBuiltinDataExpr()
    {
        const auto hashLoc = previous().location;
        const auto &nameTok = expect(TokenKind::Identifier, "expected builtin data name after '@'");
        (void)expect(TokenKind::LParen, "expected '(' after builtin data name");

        auto node = std::make_unique<ast::BuiltinDataExpr>();
        node->location = hashLoc;
        node->name = nameTok.lexeme;

        if (!check(TokenKind::RParen))
        {
            if (node->name == "sizeof" && isBuiltinDataTypeArgumentStart())
            {
                const auto savedIndex = index_;
                try
                {
                    auto parsedType = parseType();
                    if (check(TokenKind::RParen))
                    {
                        node->typeArgument = std::move(parsedType);
                    }
                    else
                    {
                        index_ = savedIndex;
                    }
                }
                catch (const core::DiagnosticError &)
                {
                    index_ = savedIndex;
                }
            }

            if (!node->typeArgument.has_value())
            {
                do
                {
                    node->arguments.push_back(parseExpression());
                } while (match(TokenKind::Comma));
            }
        }

        (void)expect(TokenKind::RParen, "expected ')' after builtin data arguments");
        return node;
    }

    // Function: Parser::promoteToInterpolatedConcat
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
    std::unique_ptr<ast::InterpolatedStringExpr> Parser::promoteToInterpolatedConcat(std::unique_ptr<ast::Expr> expr)
    {
        auto node = std::make_unique<ast::InterpolatedStringExpr>();
        node->location = expr->location;
        node->textSegments.push_back("");
        appendInterpolatedConcatPart(*node, std::move(expr));
        return node;
    }

    // Function: Parser::appendInterpolatedConcatPart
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
    void Parser::appendInterpolatedConcatPart(ast::InterpolatedStringExpr &target, std::unique_ptr<ast::Expr> part)
    {
        if (auto *literal = dynamic_cast<ast::StringLiteralExpr *>(part.get()))
        {
            if (target.textSegments.empty())
                target.textSegments.push_back("");
            target.textSegments.back() += literal->value;
            return;
        }

        if (dynamic_cast<ast::InterpolatedStringExpr *>(part.get()) != nullptr)
        {
            auto nested = std::unique_ptr<ast::InterpolatedStringExpr>(
                static_cast<ast::InterpolatedStringExpr *>(part.release()));

            if (target.textSegments.empty())
                target.textSegments.push_back("");

            if (!nested->textSegments.empty())
                target.textSegments.back() += nested->textSegments.front();

            for (std::size_t i = 0; i < nested->expressions.size(); ++i)
            {
                target.expressions.push_back(std::move(nested->expressions[i]));
                target.textSegments.push_back(std::move(nested->textSegments[i + 1]));
            }
            return;
        }

        if (target.textSegments.empty())
            target.textSegments.push_back("");

        target.expressions.push_back(std::move(part));
        target.textSegments.push_back("");
    }


    // Function: Parser::parseMapEntryLiteral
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
    std::unique_ptr<ast::MapEntryLiteralExpr> Parser::parseMapEntryLiteral()
    {
        const auto &open = expect(TokenKind::LBracket, "expected '[' to start map entry");
        auto entry = std::make_unique<ast::MapEntryLiteralExpr>();
        entry->location = open.location;
        entry->key = parseExpression();
        if (match(TokenKind::Colon) || match(TokenKind::Comma))
        {
            entry->value = parseExpression();
        }
        (void)expect(TokenKind::RBracket, "expected ']' after map entry");
        return entry;
    }

    // Function: Parser::parseIfExpressionArm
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
    std::unique_ptr<ast::Expr> Parser::parseIfExpressionArm()
    {
        if (match(TokenKind::LBrace))
        {
            auto value = parseExpression();
            (void)match(TokenKind::Semicolon);
            (void)expect(TokenKind::RBrace, "expected '}' after if-expression arm");
            return value;
        }

        return parseExpression();
    }

    // Function: Parser::parseIfExpression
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
    std::unique_ptr<ast::Expr> Parser::parseIfExpression()
    {
        auto expr = std::make_unique<ast::IfExpr>();
        expr->location = previous().location;

        ++controlHeaderExpressionDepth_;
        expr->condition = parseExpression();
        --controlHeaderExpressionDepth_;
        expr->thenExpr = parseIfExpressionArm();

        if (match(TokenKind::KwElse))
        {
            if (match(TokenKind::KwIf))
                expr->elseExpr = parseIfExpression();
            else
                expr->elseExpr = parseIfExpressionArm();
        }

        return expr;
    }

    std::unique_ptr<ast::Expr> Parser::parseMatchExpression()
    {
        const auto loc = previous().location;
        std::unique_ptr<ast::Expr> valueExpr;
        ++controlHeaderExpressionDepth_;
        valueExpr = parseExpression();
        --controlHeaderExpressionDepth_;
        (void)expect(TokenKind::LBrace, "expected '{' after match expression");

        std::unique_ptr<ast::Expr> defaultExpr;
        struct Arm { std::unique_ptr<ast::Expr> cond; std::unique_ptr<ast::Expr> value; };
        std::vector<Arm> arms;

        while (!check(TokenKind::RBrace) && !atEnd())
        {
            bool wildcard = false;
            bool isRange = false;
            std::unique_ptr<ast::Expr> pattern;
            std::unique_ptr<ast::Expr> rangeEnd;

            if (check(TokenKind::Identifier) && current().lexeme == "_")
            {
                wildcard = true;
                (void)advance();
            }
            else
            {
                pattern = parseExpression();
                if (match(TokenKind::DotDot))
                {
                    rangeEnd = parseExpression();
                    isRange = true;
                }
            }

            (void)expect(TokenKind::Arrow, "expected '->' in match arm");

            std::unique_ptr<ast::Expr> armValue;
            if (match(TokenKind::LBrace))
            {
                armValue = parseExpression();
                (void)match(TokenKind::Semicolon);
                (void)expect(TokenKind::RBrace, "expected '}' after match arm");
            }
            else
            {
                armValue = parseExpression();
            }
            (void)match(TokenKind::Comma);

            if (wildcard)
            {
                defaultExpr = std::move(armValue);
                continue;
            }

            auto cond = std::make_unique<ast::BinaryExpr>();
            cond->location = loc;
            if (isRange)
            {
                auto lower = std::make_unique<ast::BinaryExpr>();
                lower->location = loc;
                lower->op = ">=";
                lower->left = cloneExprForMatch(*valueExpr);
                lower->right = std::move(pattern);

                auto upper = std::make_unique<ast::BinaryExpr>();
                upper->location = loc;
                upper->op = "<=";
                upper->left = cloneExprForMatch(*valueExpr);
                upper->right = std::move(rangeEnd);

                cond->op = "&&";
                cond->left = std::move(lower);
                cond->right = std::move(upper);
            }
            else
            {
                cond->op = "==";
                cond->left = cloneExprForMatch(*valueExpr);
                cond->right = std::move(pattern);
            }
            arms.push_back({std::move(cond), std::move(armValue)});
        }

        (void)expect(TokenKind::RBrace, "expected '}' after match body");

        if (!defaultExpr)
            core::throwDiagnostic(loc, "match expression requires a wildcard arm", "Add `_ -> ...` as the final arm.");

        std::unique_ptr<ast::Expr> out = std::move(defaultExpr);
        for (auto it = arms.rbegin(); it != arms.rend(); ++it)
        {
            auto ifExpr = std::make_unique<ast::IfExpr>();
            ifExpr->location = loc;
            ifExpr->condition = std::move(it->cond);
            ifExpr->thenExpr = std::move(it->value);
            ifExpr->elseExpr = std::move(out);
            out = std::move(ifExpr);
        }

        return out;
    }

    // Function: Parser::parsePrimary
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
    std::unique_ptr<ast::Expr> Parser::parsePrimary()
    {
        std::unique_ptr<ast::Expr> expr;

        if (match(TokenKind::Hash))
        {
            core::throwDiagnostic(previous().location,
                                  "builtins use '@'; '#[...]' is reserved for attributes");
        }

        if (match(TokenKind::KwIf))
        {
            return parseIfExpression();
        }

        if (match(TokenKind::KwMatch))
        {
            return parseMatchExpression();
        }

        if (match(TokenKind::At))
        {
            const auto sigilLocation = previous().location;
            if (check(TokenKind::Identifier) && current().lexeme == "sizeOF")
            {
                (void)advance();
                (void)expect(TokenKind::LParen, "expected '(' after @sizeOF");

                auto node = std::make_unique<ast::BuiltinDataExpr>();
                node->location = sigilLocation;
                node->name = "sizeOF";

                if (!check(TokenKind::RParen))
                {
                    if (isBuiltinDataTypeArgumentStart())
                    {
                        const auto savedIndex = index_;
                        try
                        {
                            auto parsedType = parseType();
                            if (check(TokenKind::RParen))
                            {
                                node->typeArgument = std::move(parsedType);
                            }
                            else
                            {
                                index_ = savedIndex;
                            }
                        }
                        catch (const core::DiagnosticError &)
                        {
                            index_ = savedIndex;
                        }
                    }

                    if (!node->typeArgument.has_value())
                    {
                        do
                        {
                            node->arguments.push_back(parseExpression());
                        } while (match(TokenKind::Comma));
                    }
                }

                (void)expect(TokenKind::RParen, "expected ')' after @sizeOF arguments");
                expr = std::move(node);
            }
            else
            {
                const auto castLocation = sigilLocation;
                auto node = std::make_unique<ast::CastExpr>();
                node->location = castLocation;
                node->targetType = parseType(false);
                (void)expect(TokenKind::LParen, "expected '(' after cast type; use @type(expr)");
                node->operand = parseExpression();
                (void)expect(TokenKind::RParen, "expected ')' after cast expression");
                expr = std::move(node);
            }
        }
        else if (match(TokenKind::IntegerLiteral))
        {
            auto node = std::make_unique<ast::IntegerLiteralExpr>();
            node->location = previous().location;
            node->value = parseUnsignedIntegerLiteral(previous());
            node->forceUnsigned = previous().lexeme.rfind("0x", 0) == 0 || previous().lexeme.rfind("0X", 0) == 0 || previous().lexeme.rfind("F0x", 0) == 0 || previous().lexeme.rfind("f0x", 0) == 0;
            expr = std::move(node);
        }
        else if (match(TokenKind::FloatingLiteral))
        {
            auto node = std::make_unique<ast::DoubleLiteralExpr>();
            node->location = previous().location;
            std::string text = previous().lexeme;
            if (!text.empty() && (text.back() == 'f' || text.back() == 'F'))
            {
                text.pop_back();
            }
            node->value = std::strtod(text.c_str(), nullptr);
            expr = std::move(node);
        }
        else if (match(TokenKind::StringLiteral) || match(TokenKind::InterpolatedStringLiteral))
        {
            expr = parseStringLiteralToken(previous());

            while (check(TokenKind::StringLiteral) || check(TokenKind::InterpolatedStringLiteral))
            {
                auto combined = promoteToInterpolatedConcat(std::move(expr));
                appendInterpolatedConcatPart(*combined, parseStringLiteralToken(advance()));
                expr = std::move(combined);
            }
        }
        else if (match(TokenKind::CharLiteral))
        {
            auto node = std::make_unique<ast::CharLiteralExpr>();
            node->location = previous().location;
            node->value = previous().lexeme.empty() ? static_cast<std::uint8_t>(0) : static_cast<std::uint8_t>(previous().lexeme[0]);
            expr = std::move(node);
        }
        else if (match(TokenKind::KwTrue) || match(TokenKind::KwFalse))
        {
            auto node = std::make_unique<ast::BoolLiteralExpr>();
            node->location = previous().location;
            node->value = previous().kind == TokenKind::KwTrue;
            expr = std::move(node);
        }
        else if (match(TokenKind::KwNull))
        {
            auto node = std::make_unique<ast::NullLiteralExpr>();
            node->location = previous().location;
            expr = std::move(node);
        }
        else if (isCastTypeStart())
        {
            const auto savedIndex = index_;
            const auto savedToken = current();
            auto targetType = parseType(false);

            if (check(TokenKind::LBracket) || check(TokenKind::Less))
            {
                core::throwDiagnostic(current().location,
                                      "invalid cast syntax for target type @" + core::toString(targetType));
            }
            else if (targetType.kind == core::BuiltinTypeKind::Class && check(TokenKind::LBrace))
            {
                expr = parseObjectInitializer(targetType, savedToken.location);
            }
            else if (check(TokenKind::Colon) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Colon)
            {
                auto node = std::make_unique<ast::VariableExpr>();
                node->location = savedToken.location;
                node->name = core::toString(targetType);
                expr = std::move(node);
            }
            else
            {
                index_ = savedIndex;
                auto node = std::make_unique<ast::VariableExpr>();
                node->location = savedToken.location;
                node->name = current().lexeme;
                (void)advance();
                expr = std::move(node);
            }
        }
        else if (check(TokenKind::Identifier) || check(TokenKind::KwSelf))
        {
            const auto startToken = current();
            auto node = std::make_unique<ast::VariableExpr>();
            node->location = startToken.location;
            node->name = startToken.lexeme;
            (void)advance();
            expr = std::move(node);
        }
        else if (check(TokenKind::LBracket))
        {
            expr = parseMapEntryLiteral();
        }
        else if (match(TokenKind::LParen))
        {
            expr = parseExpression();
            (void)expect(TokenKind::RParen, "expected ')' after parenthesized expression");
        }
        else if (match(TokenKind::LBrace))
        {
            const auto openLocation = previous().location;
            if (check(TokenKind::LBracket))
            {
                auto map = std::make_unique<ast::MapLiteralExpr>();
                map->location = openLocation;
                if (!check(TokenKind::RBrace))
                {
                    do
                    {
                        map->entries.push_back(parseMapEntryLiteral());
                    } while (match(TokenKind::Comma));
                }
                (void)expect(TokenKind::RBrace, "expected '}' after map literal");
                expr = std::move(map);
            }
            else
            {
                auto array = std::make_unique<ast::ArrayLiteralExpr>();
                array->location = openLocation;
                if (!check(TokenKind::RBrace))
                {
                    do
                    {
                        array->elements.push_back(parseExpression());
                    } while (match(TokenKind::Comma));
                }
                (void)expect(TokenKind::RBrace, "expected '}' after array literal");
                expr = std::move(array);
            }
        }
        else
        {
            // Function: core::throwDiagnostic
            // Area: frontend parsing and source loading.
            // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
            // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
            // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
            // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
            // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
            // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
            // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
            // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
            // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
            // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
            // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
            // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
            // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
            // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
            core::throwDiagnostic(current().location, "expected expression", "Expressions can start with an identifier, literal, unary operator, parenthesized expression, array literal, or builtin @name(...).");
        }

        while (true)
        {
            if (check(TokenKind::Colon) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Colon)
            {
                (void)advance();
                (void)expect(TokenKind::Colon, "expected second ':'");
                Token field;
                if (check(TokenKind::Identifier) || check(TokenKind::KwVoid) || check(TokenKind::KwBool) || check(TokenKind::KwInt) ||
                    check(TokenKind::KwShort) || check(TokenKind::KwLong) || check(TokenKind::KwUInt) || check(TokenKind::KwDouble) ||
                    check(TokenKind::KwFloat) || check(TokenKind::KwChar) || check(TokenKind::KwByte) || check(TokenKind::KwString))
                {
                    field = advance();
                }
                else
                {
                    core::throwDiagnostic(current().location, "expected identifier after '::'", "A qualified path segment after '::' can be a normal identifier or a primitive-name segment such as string, int, float, or bool.");
                }
                if (field.lexeme == "size")
                {
                    auto sizeExpr = std::make_unique<ast::SizeExpr>();
                    sizeExpr->location = field.location;
                    sizeExpr->object = std::move(expr);
                    expr = std::move(sizeExpr);
                    continue;
                }
                if (field.lexeme == "push")
                {
                    (void)expect(TokenKind::LParen, "expected '(' after ::push");
                    auto pushExpr = std::make_unique<ast::ArrayPushExpr>();
                    pushExpr->location = field.location;
                    pushExpr->array = std::move(expr);
                    pushExpr->value = parseExpression();
                    if (match(TokenKind::Comma))
                    {
                        pushExpr->index = parseExpression();
                    }
                    (void)expect(TokenKind::RParen, "expected ')' after ::push arguments");
                    expr = std::move(pushExpr);
                    continue;
                }
                if (field.lexeme == "insert")
                {
                    (void)expect(TokenKind::LParen, "expected '(' after ::insert");
                    auto insertExpr = std::make_unique<ast::ArrayInsertExpr>();
                    insertExpr->location = field.location;
                    insertExpr->array = std::move(expr);
                    insertExpr->index = parseExpression();
                    (void)expect(TokenKind::Comma, "expected ',' after ::insert index");
                    insertExpr->value = parseExpression();
                    (void)expect(TokenKind::RParen, "expected ')' after ::insert arguments");
                    expr = std::move(insertExpr);
                    continue;
                }
                if (field.lexeme == "set")
                {
                    (void)expect(TokenKind::LParen, "expected '(' after ::set");
                    auto setExpr = std::make_unique<ast::ArraySetExpr>();
                    setExpr->location = field.location;
                    setExpr->array = std::move(expr);
                    setExpr->index = parseExpression();
                    (void)expect(TokenKind::Comma, "expected ',' after ::set index");
                    setExpr->value = parseExpression();
                    (void)expect(TokenKind::RParen, "expected ')' after ::set arguments");
                    expr = std::move(setExpr);
                    continue;
                }
                if (field.lexeme == "rem")
                {
                    (void)expect(TokenKind::LParen, "expected '(' after ::rem");
                    auto remExpr = std::make_unique<ast::ArrayRemoveExpr>();
                    remExpr->location = field.location;
                    remExpr->array = std::move(expr);
                    remExpr->index = parseExpression();
                    (void)expect(TokenKind::RParen, "expected ')' after ::rem arguments");
                    expr = std::move(remExpr);
                    continue;
                }
                if (field.lexeme == "pop")
                {
                    (void)expect(TokenKind::LParen, "expected '(' after ::pop");
                    auto popExpr = std::make_unique<ast::ArrayPopExpr>();
                    popExpr->location = field.location;
                    popExpr->array = std::move(expr);
                    (void)expect(TokenKind::RParen, "expected ')' after ::pop arguments");
                    expr = std::move(popExpr);
                    continue;
                }
                if (auto *var = dynamic_cast<ast::VariableExpr *>(expr.get()))
                {
                    const std::string qualified = var->name + "::" + field.lexeme;

                    std::vector<core::TypeRef> templateArguments;
                    bool haveTemplateArguments = false;
                    if (check(TokenKind::Less))
                    {
                        const auto savedIndex = index_;
                        try
                        {
                            templateArguments = parseTemplateArgumentList();
                            haveTemplateArguments = true;
                        }
                        catch (const core::DiagnosticError &)
                        {
                            index_ = savedIndex;
                        }
                    }

                    if (match(TokenKind::LParen))
                    {
                        auto call = std::make_unique<ast::CallExpr>();
                        call->location = field.location;
                        call->callee = qualified;
                        if (haveTemplateArguments)
                            call->templateArguments = std::move(templateArguments);
                        if (!check(TokenKind::RParen))
                            call->arguments = parseArgumentList();
                        (void)expect(TokenKind::RParen, "expected ')' after call arguments");
                        expr = std::move(call);
                        continue;
                    }

                    auto namespaced = std::make_unique<ast::VariableExpr>();
                    namespaced->location = field.location;
                    namespaced->name = qualified;
                    expr = std::move(namespaced);
                    continue;
                }
                core::throwDiagnostic(field.location, "unknown '::' property or method");
            }
            if (match(TokenKind::LBracket))
            {
                auto indexExpr = parseExpression();
                (void)expect(TokenKind::RBracket, "expected ']' after index expression");
                auto indexed = std::make_unique<ast::IndexExpr>();
                indexed->location = expr->location;
                indexed->object = std::move(expr);
                indexed->index = std::move(indexExpr);
                expr = std::move(indexed);
                continue;
            }
            if (auto *var = dynamic_cast<ast::VariableExpr *>(expr.get()); var != nullptr && check(TokenKind::Less))
            {
                const auto savedIndex = index_;
                try
                {
                    auto templateArguments = parseTemplateArgumentList();
                    if (check(TokenKind::LParen))
                    {
                        (void)advance();
                        auto call = std::make_unique<ast::CallExpr>();
                        call->location = var->location;
                        call->callee = var->name;
                        call->templateArguments = std::move(templateArguments);
                        if (!check(TokenKind::RParen))
                            call->arguments = parseArgumentList();
                        (void)expect(TokenKind::RParen, "expected ')' after call arguments");
                        expr = std::move(call);
                        continue;
                    }

                    if (check(TokenKind::Colon) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Colon)
                    {
                        core::TypeRef specializedOwner{};
                        specializedOwner.kind = core::BuiltinTypeKind::Class;
                        specializedOwner.name = var->name;
                        specializedOwner.genericArguments = std::move(templateArguments);
                        var->name = core::toString(specializedOwner);
                        continue;
                    }

                    index_ = savedIndex;
                }
                catch (const core::DiagnosticError &)
                {
                    index_ = savedIndex;
                }
            }
            if (match(TokenKind::LParen))
            {
                auto *var = dynamic_cast<ast::VariableExpr *>(expr.get());
                if (var == nullptr)
                    core::throwDiagnostic(previous().location, "invalid call target");
                auto call = std::make_unique<ast::CallExpr>();
                call->location = var->location;
                call->callee = var->name;
                if (!check(TokenKind::RParen))
                    call->arguments = parseArgumentList();
                (void)expect(TokenKind::RParen, "expected ')' after call arguments");
                expr = std::move(call);
                continue;
            }
            if (match(TokenKind::Dot))
            {
                const auto &member = expect(TokenKind::Identifier, "expected member name after '.'");
                if (match(TokenKind::LParen))
                {
                    auto call = std::make_unique<ast::MethodCallExpr>();
                    call->location = member.location;
                    call->object = std::move(expr);
                    call->method = member.lexeme;
                    if (!check(TokenKind::RParen))
                        call->arguments = parseArgumentList();
                    (void)expect(TokenKind::RParen, "expected ')' after call arguments");
                    expr = std::move(call);
                }
                else
                {
                    auto access = std::make_unique<ast::MemberExpr>();
                    access->location = member.location;
                    access->object = std::move(expr);
                    access->member = member.lexeme;
                    expr = std::move(access);
                }
                continue;
            }
            if (auto *memberInit = dynamic_cast<ast::MemberExpr *>(expr.get()); memberInit != nullptr && controlHeaderExpressionDepth_ == 0 && check(TokenKind::LBrace))
            {
                (void)advance();
                auto aggregate = std::make_unique<ast::AggregateMemberInitExpr>();
                aggregate->location = memberInit->location;
                aggregate->object = std::move(memberInit->object);
                aggregate->member = memberInit->member;
                aggregate->value = parseExpression();
                (void)expect(TokenKind::RBrace, "expected '}' after aggregate member initializer");
                expr = std::move(aggregate);
                continue;
            }
            break;
        }

        return expr;
    }

    // Function: Parser::parseStringLiteralToken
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
    std::unique_ptr<ast::Expr> Parser::parseStringLiteralToken(const Token &token)
    {
        if (token.kind == TokenKind::StringLiteral)
        {
            auto node = std::make_unique<ast::StringLiteralExpr>();
            node->location = token.location;
            node->value = decodeStringEscapes(token.lexeme, token.location);
            return node;
        }

        auto node = std::make_unique<ast::InterpolatedStringExpr>();
        node->location = token.location;

        std::string currentText;
        const auto &text = token.lexeme;

        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '{')
            {
                currentText.push_back(text[i]);
                continue;
            }

            node->textSegments.push_back(decodeStringEscapes(currentText, token.location));
            currentText.clear();

            const auto exprStart = i + 1;
            std::size_t j = exprStart;
            int depth = 1;
            bool inString = false;
            bool inChar = false;
            bool escaped = false;

            for (; j < text.size(); ++j)
            {
                const char c = text[j];
                if (escaped)
                {
                    escaped = false;
                    continue;
                }
                if ((inString || inChar) && c == '\\')
                {
                    escaped = true;
                    continue;
                }
                if (inString)
                {
                    if (c == '"')
                        inString = false;
                    continue;
                }
                if (inChar)
                {
                    if (c == '\'')
                        inChar = false;
                    continue;
                }
                if (c == '"')
                {
                    inString = true;
                    continue;
                }
                if (c == '\'')
                {
                    inChar = true;
                    continue;
                }
                if (c == '{')
                {
                    ++depth;
                    continue;
                }
                if (c == '}')
                {
                    --depth;
                    if (depth == 0)
                        break;
                }
            }

            if (j >= text.size() || depth != 0)
                core::throwDiagnostic(token.location, "unterminated interpolation in string literal");

            const auto exprText = text.substr(exprStart, j - exprStart);
            Lexer lexer(filePath_, exprText);
            auto exprTokens = lexer.tokenize();
            Parser exprParser(std::move(exprTokens), filePath_);
            exprParser.knownTypeNames_ = knownTypeNames_;
            auto embeddedExpr = exprParser.parseExpression();
            if (!exprParser.atEnd())
                core::throwDiagnostic(token.location, "invalid expression inside interpolated string");
            node->expressions.push_back(std::move(embeddedExpr));

            i = j;
        }

        node->textSegments.push_back(decodeStringEscapes(currentText, token.location));

        if (node->expressions.empty())
        {
            auto plain = std::make_unique<ast::StringLiteralExpr>();
            plain->location = token.location;
            plain->value = decodeStringEscapes(token.lexeme, token.location);
            return plain;
        }

        return node;
    }

}
