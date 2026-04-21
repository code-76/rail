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

namespace rail::frontend
{

using namespace detail;


    // Function: Parser::parseBlock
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
    std::unique_ptr<ast::BlockStmt> Parser::parseBlock()
    {
        const auto &open = expect(TokenKind::LBrace, "expected '{' to start block");
        auto block = std::make_unique<ast::BlockStmt>();
        block->location = open.location;

        while (!check(TokenKind::RBrace) && !atEnd())
        {
            block->statements.push_back(parseStatement());
        }

        (void)expect(TokenKind::RBrace, "expected '}' to close block");
        return block;
    }

    // Function: Parser::parseStatement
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
    std::unique_ptr<ast::Stmt> Parser::parseStatement()
    {
        auto annotations = parseAnnotations();
        if (!annotations.empty())
        {
            if (looksLikeLocalFunctionDecl())
                return parseLocalFunctionDecl(std::move(annotations));
            if (functionDepth_ > 0 && check(TokenKind::KwStruct))
            {
                (void)advance();
                return parseLocalStructDecl(std::move(annotations));
            }
            if (functionDepth_ > 0 && check(TokenKind::KwModule))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(annotations.front().location, "properties cannot be applied to local module blocks");
                (void)advance();
                return parseLocalModuleBlock();
            }
            if (check(TokenKind::KwLet))
            {
                (void)advance();
                return parseVariableDecl(true, true, std::move(annotations));
            }
            if (check(TokenKind::KwConst))
            {
                (void)advance();
                return parseVariableDecl(false, true, std::move(annotations));
            }
            core::throwDiagnostic(annotations.front().location, "properties in statement context can only be applied to local functions, local types, and variables");
        }
        if (match(TokenKind::Semicolon))
        {
            auto empty = std::make_unique<ast::BlockStmt>();
            empty->location = previous().location;
            return empty;
        }
        if (match(TokenKind::KwConst))
        {
            return parseVariableDecl(false);
        }
        if (match(TokenKind::KwLet))
        {
            return parseVariableDecl(true);
        }
        if (match(TokenKind::KwReturn))
        {
            return parseReturnStmt();
        }
        if (match(TokenKind::KwContinue))
        {
            return parseContinueStmt();
        }
        if (match(TokenKind::KwBreak))
        {
            return parseBreakStmt();
        }
        if (match(TokenKind::KwIf))
        {
            return parseIfStmt();
        }
        if (match(TokenKind::KwWhile))
        {
            return parseWhileStmt();
        }
        if (match(TokenKind::KwFor))
        {
            return parseForStmt();
        }
        if (match(TokenKind::KwDo))
        {
            return parseDoWhileStmt();
        }
        if (match(TokenKind::KwSwitch))
        {
            return parseSwitchStmt();
        }
        if (match(TokenKind::KwMatch))
        {
            return parseMatchStmt();
        }
        if (functionDepth_ > 0 && match(TokenKind::KwStruct))
        {
            return parseLocalStructDecl({});
        }
        if (functionDepth_ > 0 && match(TokenKind::KwModule))
        {
            return parseLocalModuleBlock();
        }
        if (functionDepth_ > 0 && match(TokenKind::KwClass))
        {
            core::throwDiagnostic(previous().location, "unexpected token 'class'; hint: use a local struct if needed");
        }
        if (functionDepth_ > 0 && match(TokenKind::KwGroup))
        {
            core::throwDiagnostic(previous().location, "unexpected token 'group'; hint: use a local struct if needed");
        }
        if (check(TokenKind::LBrace))
        {
            return parseBlock();
        }
        if (functionDepth_ > 0 && looksLikeLocalFunctionDecl())
        {
            return parseLocalFunctionDecl({});
        }
        if (functionDepth_ > 0 && (check(TokenKind::KwPub) || check(TokenKind::KwMod) || check(TokenKind::KwPrivate)))
        {
            core::throwDiagnostic(current().location, "unexpected visibility modifier in local statement");
        }
        if (check(TokenKind::Identifier))
        {
            if (current().lexeme == "asm")
                return parseAsmStmt();
            return parseIdentifierLedStatement();
        }
        if (check(TokenKind::KwSelf))
        {
            return parseIdentifierLedStatement();
        }
        return parseExpressionStatement();
    }

    // Function: Parser::parseIfStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseIfStmt()
    {
        auto wrapStatementAsBlock = [&](std::unique_ptr<ast::Stmt> bodyStmt)
        {
            auto block = std::make_unique<ast::BlockStmt>();
            block->location = bodyStmt->location;
            block->statements.push_back(std::move(bodyStmt));
            return block;
        };

        auto stmt = std::make_unique<ast::IfStmt>();
        stmt->location = previous().location;
        ++controlHeaderExpressionDepth_;
        stmt->condition = parseExpression();
        --controlHeaderExpressionDepth_;
        if (check(TokenKind::LBrace))
            stmt->thenBlock = parseBlock();
        else
            stmt->thenBlock = wrapStatementAsBlock(parseStatement());

        if (match(TokenKind::KwElse))
        {
            if (match(TokenKind::KwIf))
            {
                stmt->elseBranch = parseIfStmt();
            }
            else if (check(TokenKind::LBrace))
            {
                stmt->elseBranch = parseBlock();
            }
            else
            {
                stmt->elseBranch = wrapStatementAsBlock(parseStatement());
            }
        }

        return stmt;
    }

    // Function: Parser::parseWhileStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseWhileStmt()
    {
        auto stmt = std::make_unique<ast::WhileStmt>();
        stmt->location = previous().location;
        ++controlHeaderExpressionDepth_;
        stmt->condition = parseExpression();
        --controlHeaderExpressionDepth_;
        if (check(TokenKind::LBrace))
            stmt->body = parseBlock();
        else
        {
            auto block = std::make_unique<ast::BlockStmt>();
            block->location = stmt->location;
            block->statements.push_back(parseStatement());
            stmt->body = std::move(block);
        }
        return stmt;
    }

    // Function: Parser::parseForStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseForStmt()
    {
        const auto location = previous().location;
        const bool hasParens = match(TokenKind::LParen);

        if ((check(TokenKind::Identifier) || check(TokenKind::KwSelf)) &&
            (index_ + 1) < tokens_.size())
        {
            if (tokens_[index_ + 1].kind == TokenKind::KwIn)
                return parseForInStmt(location, hasParens);
            if (tokens_[index_ + 1].kind == TokenKind::Colon)
                core::throwDiagnostic(tokens_[index_ + 1].location,
                                      "expected 'in' after loop variable in for loop",
                                      "Valid forms include for x in y, for (x in y), and for (x in a..b).");
        }

        auto stmt = std::make_unique<ast::ForStmt>();
        stmt->location = location;

        if (!check(TokenKind::Semicolon))
        {
            stmt->initializer = parseForInitializer();
        }
        (void)expect(TokenKind::Semicolon, "expected ';' after for initializer");

        if (!check(TokenKind::Semicolon))
        {
            if (!hasParens)
                ++controlHeaderExpressionDepth_;
            stmt->condition = parseExpression();
            if (!hasParens)
                --controlHeaderExpressionDepth_;
        }
        (void)expect(TokenKind::Semicolon, "expected ';' after for condition");

        if (!(hasParens ? check(TokenKind::RParen) : check(TokenKind::LBrace)))
        {
            stmt->increment = parseForIncrement();
        }
        if (hasParens)
            (void)expect(TokenKind::RParen, "expected ')' after for clauses");
        if (check(TokenKind::LBrace))
            stmt->body = parseBlock();
        else
        {
            auto block = std::make_unique<ast::BlockStmt>();
            block->location = location;
            block->statements.push_back(parseStatement());
            stmt->body = std::move(block);
        }
        return stmt;
    }

    // Function: Parser::parseForInStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseForInStmt(const core::SourceLocation &location, bool hasParens)
    {
        static std::size_t forInCounter = 0;

        const auto &nameTok = (match(TokenKind::KwSelf) ? previous() : expect(TokenKind::Identifier, "expected loop variable name before 'in'"));
        if (check(TokenKind::KwIn))
        {
            (void)advance();
        }
        else if (check(TokenKind::Colon))
        {
            core::throwDiagnostic(current().location,
                                  "expected 'in' after loop variable in for loop",
                                  "Valid forms include for x in y, for (x in y), and for (x in a..b).");
        }
        else
        {
            core::throwDiagnostic(current().location,
                                  "expected 'in' in for loop",
                                  "Valid forms include for x in y, for (x in y), and for (x in a..b).");
        }

        std::unique_ptr<ast::Expr> startExpr;
        std::unique_ptr<ast::Expr> endExpr;

        auto firstExpr = parseExpression();
        if (match(TokenKind::DotDot))
        {
            startExpr = std::move(firstExpr);
            endExpr = parseExpression();
        }
        else
        {
            auto zero = std::make_unique<ast::IntegerLiteralExpr>();
            zero->location = nameTok.location;
            zero->value = 0;
            zero->forceUnsigned = false;
            startExpr = std::move(zero);
            endExpr = std::move(firstExpr);
        }

        if (hasParens)
            (void)expect(TokenKind::RParen, "expected ')' after for-in clause");
        std::unique_ptr<ast::BlockStmt> body;
        if (check(TokenKind::LBrace))
            body = parseBlock();
        else
        {
            body = std::make_unique<ast::BlockStmt>();
            body->location = location;
            body->statements.push_back(parseStatement());
        }

        auto loopVarDecl = std::make_unique<ast::VariableDeclStmt>();
        loopVarDecl->location = nameTok.location;
        loopVarDecl->isMutable = true;
        loopVarDecl->hasExplicitType = false;
        loopVarDecl->name = nameTok.lexeme;
        loopVarDecl->initializer = std::move(startExpr);

        auto stmt = std::make_unique<ast::ForStmt>();
        stmt->location = location;
        stmt->initializer = std::move(loopVarDecl);

        auto condition = std::make_unique<ast::BinaryExpr>();
        condition->location = location;
        condition->op = "<";
        auto lhs = std::make_unique<ast::VariableExpr>();
        lhs->location = nameTok.location;
        lhs->name = nameTok.lexeme;
        condition->left = std::move(lhs);

        const bool simpleBound = dynamic_cast<ast::IntegerLiteralExpr *>(endExpr.get()) != nullptr ||
                                 dynamic_cast<ast::VariableExpr *>(endExpr.get()) != nullptr ||
                                 dynamic_cast<ast::SizeExpr *>(endExpr.get()) != nullptr ||
                                 dynamic_cast<ast::BuiltinDataExpr *>(endExpr.get()) != nullptr;

        if (simpleBound)
        {
            condition->right = std::move(endExpr);
        }
        else
        {
            const std::string suffix = std::to_string(forInCounter++);
            const std::string endName = "__rail_for_in_end_" + suffix;

            auto group = std::make_unique<ast::DeclGroupStmt>();
            group->location = location;

            auto endDecl = std::make_unique<ast::VariableDeclStmt>();
            endDecl->location = location;
            endDecl->isMutable = false;
            endDecl->hasExplicitType = false;
            endDecl->name = endName;
            endDecl->initializer = std::move(endExpr);
            group->statements.push_back(std::move(endDecl));
            group->statements.push_back(std::move(stmt->initializer));
            stmt->initializer = std::move(group);

            auto rhs = std::make_unique<ast::VariableExpr>();
            rhs->location = location;
            rhs->name = endName;
            condition->right = std::move(rhs);
        }
        stmt->condition = std::move(condition);

        auto increment = std::make_unique<ast::AssignmentStmt>();
        increment->location = nameTok.location;
        increment->name = nameTok.lexeme;
        auto add = std::make_unique<ast::BinaryExpr>();
        add->location = nameTok.location;
        add->op = "+";
        auto addLhs = std::make_unique<ast::VariableExpr>();
        addLhs->location = nameTok.location;
        addLhs->name = nameTok.lexeme;
        auto addRhs = std::make_unique<ast::IntegerLiteralExpr>();
        addRhs->location = nameTok.location;
        addRhs->value = 1;
        addRhs->forceUnsigned = false;
        add->left = std::move(addLhs);
        add->right = std::move(addRhs);
        increment->value = std::move(add);
        stmt->increment = std::move(increment);
        stmt->body = std::move(body);
        return stmt;
    }

    // Function: Parser::parseDoWhileStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseDoWhileStmt()
    {
        auto stmt = std::make_unique<ast::DoWhileStmt>();
        stmt->location = previous().location;
        stmt->body = parseBlock();
        (void)expect(TokenKind::KwWhile, "expected while after do block");
        const bool hasParens = match(TokenKind::LParen);
        if (!hasParens)
            ++controlHeaderExpressionDepth_;
        stmt->condition = parseExpression();
        if (!hasParens)
            --controlHeaderExpressionDepth_;
        if (hasParens)
            (void)expect(TokenKind::RParen, "expected ')' after do-while condition");
        (void)expect(TokenKind::Semicolon, "expected ';' after do-while statement");
        return stmt;
    }

    // Function: Parser::parseSwitchStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseSwitchStmt()
    {
        const auto loc = previous().location;
        (void)expect(TokenKind::LParen, "expected '(' after switch");
        auto valueExpr = parseExpression();
        (void)expect(TokenKind::RParen, "expected ')' after switch expression");
        (void)expect(TokenKind::LBrace, "expected '{' after switch");

        static std::size_t switchCounter = 0;
        const std::string tempName = "__switch_value_" + std::to_string(switchCounter++);

        auto root = std::make_unique<ast::BlockStmt>();
        root->location = loc;
        auto tempDecl = std::make_unique<ast::VariableDeclStmt>();
        tempDecl->location = valueExpr->location;
        tempDecl->isMutable = false;
        tempDecl->name = tempName;
        tempDecl->initializer = std::move(valueExpr);
        root->statements.push_back(std::move(tempDecl));

        std::vector<std::pair<std::unique_ptr<ast::Expr>, std::unique_ptr<ast::BlockStmt>>> cases;
        std::unique_ptr<ast::BlockStmt> defaultBlock;
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            if (match(TokenKind::KwCase))
            {
                auto caseExpr = parseExpression();
                (void)expect(TokenKind::Colon, "expected ':' after case value");
                auto block = std::make_unique<ast::BlockStmt>();
                block->location = previous().location;
                while (!check(TokenKind::KwCase) && !check(TokenKind::KwDefault) && !check(TokenKind::RBrace) && !atEnd())
                    block->statements.push_back(parseStatement());
                cases.push_back({std::move(caseExpr), std::move(block)});
                continue;
            }
            if (match(TokenKind::KwDefault))
            {
                (void)expect(TokenKind::Colon, "expected ':' after default");
                defaultBlock = std::make_unique<ast::BlockStmt>();
                defaultBlock->location = previous().location;
                while (!check(TokenKind::RBrace) && !atEnd())
                    defaultBlock->statements.push_back(parseStatement());
                break;
            }
            core::throwDiagnostic(current().location, "expected case or default in switch", "Each switch arm must start with case <expr>: or default:.");
        }
        (void)expect(TokenKind::RBrace, "expected '}' after switch body");

        std::unique_ptr<ast::Stmt> tail = std::move(defaultBlock);
        for (auto it = cases.rbegin(); it != cases.rend(); ++it)
        {
            auto cond = std::make_unique<ast::BinaryExpr>();
            cond->location = it->first->location;
            cond->op = "==";
            auto lhs = std::make_unique<ast::VariableExpr>();
            lhs->location = loc;
            lhs->name = tempName;
            cond->left = std::move(lhs);
            cond->right = std::move(it->first);
            auto ifStmt = std::make_unique<ast::IfStmt>();
            ifStmt->location = cond->location;
            ifStmt->condition = std::move(cond);
            ifStmt->thenBlock = std::move(it->second);
            ifStmt->elseBranch = std::move(tail);
            tail = std::move(ifStmt);
        }
        if (tail)
            root->statements.push_back(std::move(tail));

        auto stmt = std::make_unique<ast::SwitchStmt>();
        stmt->location = loc;
        stmt->lowered = std::move(root);
        return stmt;
    }

    // Function: Parser::parseMatchStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseMatchStmt()
    {
        const auto loc = previous().location;
        auto valueExpr = parseExpression();
        (void)expect(TokenKind::LBrace, "expected '{' after match expression");

        static std::size_t matchCounter = 0;
        const std::string tempName = "__match_value_" + std::to_string(matchCounter);
        const std::string doneName = "__match_done_" + std::to_string(matchCounter++);

        auto root = std::make_unique<ast::BlockStmt>();
        root->location = loc;

        auto tempDecl = std::make_unique<ast::VariableDeclStmt>();
        tempDecl->location = valueExpr->location;
        tempDecl->isMutable = false;
        tempDecl->name = tempName;
        tempDecl->initializer = std::move(valueExpr);
        root->statements.push_back(std::move(tempDecl));

        auto doneDecl = std::make_unique<ast::VariableDeclStmt>();
        doneDecl->location = loc;
        doneDecl->isMutable = true;
        doneDecl->name = doneName;
        doneDecl->type = core::TypeRef{core::BuiltinTypeKind::Bool, ""};
        auto falseExpr = std::make_unique<ast::BoolLiteralExpr>();
        falseExpr->location = loc;
        falseExpr->value = false;
        doneDecl->initializer = std::move(falseExpr);
        root->statements.push_back(std::move(doneDecl));

        std::unique_ptr<ast::BlockStmt> defaultBlock;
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

            auto armBody = std::make_unique<ast::BlockStmt>();
            armBody->location = previous().location;
            if (check(TokenKind::LBrace))
            {
                armBody = parseBlock();
            }
            else if (check(TokenKind::Identifier) || check(TokenKind::KwSelf))
            {
                armBody->statements.push_back(parseIdentifierLedStatement(false));
            }
            else
            {
                armBody->statements.push_back(parseExpressionStatement(false));
            }
            (void)match(TokenKind::Comma);

            if (wildcard)
            {
                defaultBlock = std::move(armBody);
                continue;
            }

            auto notDoneCond = std::make_unique<ast::BinaryExpr>();
            notDoneCond->location = loc;
            notDoneCond->op = "==";
            auto doneVarLhs = std::make_unique<ast::VariableExpr>();
            doneVarLhs->location = loc;
            doneVarLhs->name = doneName;
            auto doneFalse = std::make_unique<ast::BoolLiteralExpr>();
            doneFalse->location = loc;
            doneFalse->value = false;
            notDoneCond->left = std::move(doneVarLhs);
            notDoneCond->right = std::move(doneFalse);

            auto outerIf = std::make_unique<ast::IfStmt>();
            outerIf->location = loc;
            outerIf->condition = std::move(notDoneCond);
            outerIf->thenBlock = std::make_unique<ast::BlockStmt>();
            outerIf->thenBlock->location = loc;

            auto tempRefA = std::make_unique<ast::VariableExpr>();
            tempRefA->location = loc;
            tempRefA->name = tempName;

            auto cond = std::make_unique<ast::BinaryExpr>();
            cond->location = pattern->location;
            cond->op = isRange ? ">=" : "==";
            cond->left = std::move(tempRefA);
            cond->right = std::move(pattern);

            if (isRange)
            {
                auto lowerIf = std::make_unique<ast::IfStmt>();
                lowerIf->location = cond->location;
                lowerIf->condition = std::move(cond);
                lowerIf->thenBlock = std::make_unique<ast::BlockStmt>();
                lowerIf->thenBlock->location = loc;

                auto upperCond = std::make_unique<ast::BinaryExpr>();
                upperCond->location = rangeEnd->location;
                upperCond->op = "<=";
                auto tempRefB = std::make_unique<ast::VariableExpr>();
                tempRefB->location = loc;
                tempRefB->name = tempName;
                upperCond->left = std::move(tempRefB);
                upperCond->right = std::move(rangeEnd);

                auto upperIf = std::make_unique<ast::IfStmt>();
                upperIf->location = upperCond->location;
                upperIf->condition = std::move(upperCond);
                upperIf->thenBlock = std::move(armBody);

                auto doneAssign = std::make_unique<ast::AssignmentStmt>();
                doneAssign->location = loc;
                doneAssign->name = doneName;
                auto doneTrue = std::make_unique<ast::BoolLiteralExpr>();
                doneTrue->location = loc;
                doneTrue->value = true;
                doneAssign->value = std::move(doneTrue);
                upperIf->thenBlock->statements.push_back(std::move(doneAssign));

                lowerIf->thenBlock->statements.push_back(std::move(upperIf));
                outerIf->thenBlock->statements.push_back(std::move(lowerIf));
            }
            else
            {
                auto valueIf = std::make_unique<ast::IfStmt>();
                valueIf->location = cond->location;
                valueIf->condition = std::move(cond);
                valueIf->thenBlock = std::move(armBody);

                auto doneAssign = std::make_unique<ast::AssignmentStmt>();
                doneAssign->location = loc;
                doneAssign->name = doneName;
                auto doneTrue = std::make_unique<ast::BoolLiteralExpr>();
                doneTrue->location = loc;
                doneTrue->value = true;
                doneAssign->value = std::move(doneTrue);
                valueIf->thenBlock->statements.push_back(std::move(doneAssign));

                outerIf->thenBlock->statements.push_back(std::move(valueIf));
            }

            root->statements.push_back(std::move(outerIf));
        }
        (void)expect(TokenKind::RBrace, "expected '}' after match body");

        if (defaultBlock != nullptr)
        {
            auto notDoneCond = std::make_unique<ast::BinaryExpr>();
            notDoneCond->location = loc;
            notDoneCond->op = "==";
            auto doneVarLhs = std::make_unique<ast::VariableExpr>();
            doneVarLhs->location = loc;
            doneVarLhs->name = doneName;
            auto doneFalse = std::make_unique<ast::BoolLiteralExpr>();
            doneFalse->location = loc;
            doneFalse->value = false;
            notDoneCond->left = std::move(doneVarLhs);
            notDoneCond->right = std::move(doneFalse);

            auto defaultIf = std::make_unique<ast::IfStmt>();
            defaultIf->location = loc;
            defaultIf->condition = std::move(notDoneCond);
            defaultIf->thenBlock = std::move(defaultBlock);
            root->statements.push_back(std::move(defaultIf));
        }

        auto stmt = std::make_unique<ast::MatchStmt>();
        stmt->location = loc;
        stmt->lowered = std::move(root);
        return stmt;
    }

    // Function: Parser::parseVariableDecl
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
    std::unique_ptr<ast::Stmt> Parser::parseVariableDecl(bool isMutable, bool expectSemicolon, std::vector<ast::Annotation> annotations)
    {
        std::vector<std::unique_ptr<ast::Stmt>> decls;

        const auto makeSizedArrayType = [](const core::TypeRef &elementType, std::size_t size)
        {
            core::TypeRef arrayType{};
            arrayType.kind = core::BuiltinTypeKind::Array;
            arrayType.elementKind = elementType.kind;
            arrayType.elementName = elementType.name;
            arrayType.elementType = std::make_shared<core::TypeRef>(elementType);
            arrayType.hasArraySize = true;
            arrayType.arraySize = size;
            return arrayType;
        };

        const auto makeUnsizedArrayType = [](const core::TypeRef &elementType)
        {
            core::TypeRef arrayType{};
            arrayType.kind = core::BuiltinTypeKind::Array;
            arrayType.elementKind = elementType.kind;
            arrayType.elementName = elementType.name;
            arrayType.elementType = std::make_shared<core::TypeRef>(elementType);
            arrayType.hasArraySize = false;
            arrayType.arraySize = 0;
            return arrayType;
        };

        while (true)
        {
            const auto &name = expect(TokenKind::Identifier, "expected variable name");

            core::TypeRef type{core::BuiltinTypeKind::Unknown, ""};
            bool hasExplicitType = false;
            bool hasArraySuffix = false;
            bool hasFixedArraySize = false;
            std::size_t arraySize = 0;
            std::unique_ptr<ast::Expr> arrayExtentExpr;
            std::unique_ptr<ast::Expr> initializer;

            if (match(TokenKind::LBracket))
            {
                hasArraySuffix = true;
                arrayExtentExpr = parseExpression();
                const auto extentValue = arrayExtentExpr ? evaluateConstUIntExpr(*arrayExtentExpr) : std::nullopt;
                if (extentValue.has_value())
                {
                    hasFixedArraySize = true;
                    arraySize = static_cast<std::size_t>(*extentValue);
                    arrayExtentExpr.reset();
                }
                (void)expect(TokenKind::RBracket, "expected ']' after array extent");
            }

            if (match(TokenKind::Colon))
            {
                hasExplicitType = true;
                type = parseType(false);
                if (type.isArray())
                    core::throwDiagnostic(name.location, "array declarations must place the element type after ':'");
                if (hasArraySuffix)
                    type = hasFixedArraySize ? makeSizedArrayType(type, arraySize) : makeUnsizedArrayType(type);
            }
            else if (hasArraySuffix && hasFixedArraySize)
            {
                hasExplicitType = true;
                type = makeSizedArrayType(core::TypeRef{core::BuiltinTypeKind::Unknown, ""}, arraySize);
            }

            if (hasArraySuffix && !match(TokenKind::Assign) && !hasExplicitType)
                core::throwDiagnostic(name.location, "array declaration requires an initializer or an explicit element type");
            if (hasArraySuffix && !hasFixedArraySize && !hasExplicitType)
                core::throwDiagnostic(name.location, "runtime-sized array declarations require an explicit element type after ':'");

            if (hasArraySuffix)
            {
                const bool sawAssign = match(TokenKind::Assign);
                if (sawAssign || check(TokenKind::LBrace))
                {
                    if (!check(TokenKind::LBrace))
                        core::throwDiagnostic(current().location, "array declarations use brace initializers, for example let values[3]: int = {1, 2, 3};");
                    initializer = parseExpression();
                    auto *arrayLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(initializer.get());
                    if (arrayLiteral == nullptr)
                        core::throwDiagnostic(name.location, "array declarations use brace initializers, for example let values[3]: int = {1, 2, 3};");
                    if (!hasExplicitType && arrayLiteral->elements.empty())
                        core::throwDiagnostic(name.location, "inferred array declarations require at least one value inside '{...}'");
                }
                else if (!hasExplicitType)
                {
                    core::throwDiagnostic(name.location, "array declaration without element type requires a brace initializer");
                }
            }
            else if (!hasArraySuffix)
            {
                const bool inferredAssignInit = !hasExplicitType && check(TokenKind::Assign);
                if (inferredAssignInit)
                {
                    (void)advance();
                    initializer = parseExpression();
                    if (dynamic_cast<ast::NullLiteralExpr *>(initializer.get()) != nullptr)
                        initializer.reset();
                }

                if (hasExplicitType && type.kind == core::BuiltinTypeKind::Class && check(TokenKind::Dot) &&
                    (index_ + 2) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Identifier && tokens_[index_ + 2].kind == TokenKind::LParen)
                {
                    core::throwDiagnostic(current().location, "declaration type calls require static method syntax '::'; type chaining is not allowed here");
                }
                if (hasExplicitType && type.kind == core::BuiltinTypeKind::Class && check(TokenKind::LParen))
                {
                    if (initializer == nullptr && type.name.find("::") != std::string::npos)
                    {
                        const auto split = type.name.rfind("::");
                        const auto baseName = type.name.substr(0, split);
                        const auto methodName = type.name.substr(split + 2);
                        const auto resolvedBaseName = resolveTypeName(baseName);
                        const bool knownBaseType = knownTypeNames_.contains(baseName) || knownTypeNames_.contains(resolvedBaseName);
                        const bool knownFullType = knownTypeNames_.contains(type.name);
                        if (knownBaseType && !knownFullType)
                        {
                            auto ctor = std::make_unique<ast::ConstructorCallExpr>();
                            ctor->location = name.location;
                            type.name = resolvedBaseName;
                            ctor->targetType = type;
                            ctor->initializerMethod = methodName;
                            (void)expect(TokenKind::LParen, "expected '(' after type initializer method name");
                            if (!check(TokenKind::RParen))
                                ctor->arguments = parseArgumentList();
                            (void)expect(TokenKind::RParen, "expected ')' after initializer method arguments");
                            initializer = std::move(ctor);
                        }
                    }
                    if (initializer == nullptr)
                        initializer = parseConstructorInitializer(type, name.location);
                }
                else if (hasExplicitType && type.kind == core::BuiltinTypeKind::Class && check(TokenKind::Colon) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Colon)
                {
                    initializer = parseTypeInitializerMethod(type, name.location);
                }
                else if (hasExplicitType && type.kind == core::BuiltinTypeKind::Class && check(TokenKind::LBrace))
                {
                    initializer = parseObjectInitializer(type, name.location);
                }
                else if (match(TokenKind::Assign))
                {
                    initializer = hasExplicitType ? parseDeclarationInitializer(type) : parseExpression();
                    if (dynamic_cast<ast::NullLiteralExpr *>(initializer.get()) != nullptr)
                        initializer.reset();
                }
                else if (!inferredAssignInit && !hasExplicitType)
                {
                    core::throwDiagnostic(name.location, "variable declaration without type requires an initializer");
                }
            }

            auto stmt = std::make_unique<ast::VariableDeclStmt>();
            stmt->location = name.location;
            stmt->isMutable = isMutable;
            stmt->hasExplicitType = hasExplicitType;
            stmt->name = name.lexeme;
            stmt->type = type;
            stmt->arrayExtentExpr = std::move(arrayExtentExpr);
            stmt->initializer = std::move(initializer);
            stmt->annotations = annotations;
            for (const auto &property : stmt->annotations)
            {
                if (property.name == "const")
                    stmt->isMutable = false;
            }
            decls.push_back(std::move(stmt));

            if (!match(TokenKind::Comma))
                break;
        }

        if (expectSemicolon)
            (void)expect(TokenKind::Semicolon, "expected ';' after variable declaration");

        if (decls.size() == 1)
            return std::move(decls.front());
        auto group = std::make_unique<ast::DeclGroupStmt>();
        group->location = decls.front()->location;
        group->statements = std::move(decls);
        return group;
    }

    // Function: Parser::parseReturnStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseReturnStmt()
    {
        auto stmt = std::make_unique<ast::ReturnStmt>();
        stmt->location = previous().location;

        if (!check(TokenKind::Semicolon))
        {
            const bool aggregateReturnInit =
                check(TokenKind::Identifier) && current().lexeme == "this" &&
                (index_ + 4) < tokens_.size() &&
                tokens_[index_ + 1].kind == TokenKind::Dot &&
                tokens_[index_ + 2].kind == TokenKind::Identifier &&
                tokens_[index_ + 3].kind == TokenKind::LBrace;

            if (aggregateReturnInit)
            {
                const auto thisTok = advance();
                (void)expect(TokenKind::Dot, "expected '.' after this in aggregate return initializer");
                const auto &memberTok = expect(TokenKind::Identifier, "expected member name after 'this.'");
                (void)expect(TokenKind::LBrace, "expected '{' after aggregate member name");

                auto value = parseExpression();
                (void)expect(TokenKind::RBrace, "expected '}' after aggregate return member value");

                auto object = std::make_unique<ast::VariableExpr>();
                object->location = thisTok.location;
                object->name = thisTok.lexeme;

                auto init = std::make_unique<ast::AggregateMemberInitExpr>();
                init->location = memberTok.location;
                init->object = std::move(object);
                init->member = memberTok.lexeme;
                init->value = std::move(value);
                stmt->value = std::move(init);
            }
            else
            {
                stmt->value = parseExpression();
            }
        }

        (void)expect(TokenKind::Semicolon, "expected ';' after return statement");
        return stmt;
    }

    // Function: Parser::parseBreakStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseBreakStmt()
    {
        auto stmt = std::make_unique<ast::BreakStmt>();
        stmt->location = previous().location;
        (void)expect(TokenKind::Semicolon, "expected ';' after break");
        return stmt;
    }

    // Function: Parser::parseContinueStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseContinueStmt()
    {
        auto stmt = std::make_unique<ast::ContinueStmt>();
        stmt->location = previous().location;
        (void)expect(TokenKind::Semicolon, "expected ';' after continue");
        return stmt;
    }

    // Function: Parser::parseAsmStmt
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
    std::unique_ptr<ast::Stmt> Parser::parseAsmStmt()
    {
        const auto &asmTok = expect(TokenKind::Identifier, "expected 'asm'");
        if (asmTok.lexeme != "asm")
            core::throwDiagnostic(asmTok.location, "expected 'asm'");

        auto stmt = std::make_unique<ast::AsmStmt>();
        stmt->location = asmTok.location;

        if (match(TokenKind::LParen))
        {
            auto isAsmClauseToken = [](TokenKind kind) -> bool
            {
                return kind == TokenKind::Identifier || kind == TokenKind::KwIn;
            };

            auto consumeAsmClauseToken = [&](const std::string &message) -> const Token &
            {
                if (!isAsmClauseToken(current().kind))
                    core::throwDiagnostic(current().location, message, "Write one of: out, in, clobber.");
                return advance();
            };

            auto isAsmClauseBoundary = [&](const Token &token) -> bool
            {
                return (token.kind == TokenKind::Identifier &&
                        (token.lexeme == "out" || token.lexeme == "in" || token.lexeme == "clobber")) ||
                       token.kind == TokenKind::KwIn;
            };

            while (!check(TokenKind::RParen) && !atEnd())
            {
                const auto &kindTok = consumeAsmClauseToken("expected asm clause kind");
                if (kindTok.lexeme == "out")
                {
                    ast::AsmOperand operand;
                    operand.location = current().location;
                    operand.targetName = expect(TokenKind::Identifier, "expected output variable name in asm out clause").lexeme;
                    (void)expect(TokenKind::Colon, "expected ':' after asm out target");
                    operand.constraint = expect(TokenKind::StringLiteral, "expected asm output constraint string").lexeme;
                    stmt->outputs.push_back(std::move(operand));
                }
                else if (kindTok.lexeme == "in")
                {
                    ast::AsmOperand operand;
                    operand.location = current().location;
                    operand.value = parseExpression();
                    (void)expect(TokenKind::Colon, "expected ':' after asm input expression");
                    operand.constraint = expect(TokenKind::StringLiteral, "expected asm input constraint string").lexeme;
                    stmt->inputs.push_back(std::move(operand));
                }
                else if (kindTok.lexeme == "clobber")
                {
                    (void)expect(TokenKind::Colon, "expected ':' after asm clobber");
                    stmt->clobbers.push_back(expect(TokenKind::StringLiteral, "expected asm clobber string").lexeme);
                    while (match(TokenKind::Comma))
                    {
                        if (check(TokenKind::RParen))
                            break;
                        if (isAsmClauseBoundary(current()))
                            break;
                        stmt->clobbers.push_back(expect(TokenKind::StringLiteral, "expected asm clobber string").lexeme);
                    }
                    continue;
                }
                else
                {
                    core::throwDiagnostic(kindTok.location, "unknown asm clause '" + kindTok.lexeme + "'");
                }

                if (!match(TokenKind::Comma))
                    break;
            }
            (void)expect(TokenKind::RParen, "expected ')' after asm operand clauses");
        }

        (void)expect(TokenKind::LBrace, "expected '{' after asm");
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            const auto &line = expect(TokenKind::StringLiteral, "expected string literal inside asm block");
            stmt->lines.push_back(line.lexeme);
            if (!match(TokenKind::Comma))
                break;
        }
        (void)expect(TokenKind::RBrace, "expected '}' after asm block");
        if (check(TokenKind::Identifier) && current().lexeme == "volatile")
        {
            stmt->isVolatile = true;
            (void)advance();
        }
        (void)expect(TokenKind::Semicolon, "expected ';' after asm block");
        return stmt;
    }

    // Function: Parser::looksLikeLocalFunctionDecl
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
    bool Parser::looksLikeLocalFunctionDecl() const noexcept
    {
        if (functionDepth_ == 0)
            return false;

        std::size_t cursor = index_;
        while (cursor < tokens_.size() &&
               (tokens_[cursor].kind == TokenKind::KwPub ||
                tokens_[cursor].kind == TokenKind::KwMod ||
                tokens_[cursor].kind == TokenKind::KwPrivate))
        {
            ++cursor;
        }

        if (cursor < tokens_.size() && tokens_[cursor].kind == TokenKind::KwFn)
            ++cursor;

        if (cursor >= tokens_.size() ||
            (tokens_[cursor].kind != TokenKind::Identifier && tokens_[cursor].kind != TokenKind::KwSelf))
            return false;
        ++cursor;
        while ((cursor + 1) < tokens_.size() &&
               tokens_[cursor].kind == TokenKind::Colon &&
               tokens_[cursor + 1].kind == TokenKind::Colon)
        {
            cursor += 2;
            if (cursor >= tokens_.size() || tokens_[cursor].kind != TokenKind::Identifier)
                return false;
            ++cursor;
        }

        if (cursor >= tokens_.size() || tokens_[cursor].kind != TokenKind::LParen)
            return false;
        ++cursor;
        int depth = 1;
        while (cursor < tokens_.size())
        {
            if (tokens_[cursor].kind == TokenKind::LParen)
                ++depth;
            else if (tokens_[cursor].kind == TokenKind::RParen)
            {
                --depth;
                if (depth == 0)
                {
                    ++cursor;
                    break;
                }
            }
            ++cursor;
        }
        if (depth != 0 || cursor >= tokens_.size() ||
            (tokens_[cursor].kind != TokenKind::Arrow && tokens_[cursor].kind != TokenKind::Colon))
            return false;
        ++cursor;
        int angleDepth = 0;
        while (cursor < tokens_.size())
        {
            const auto kind = tokens_[cursor].kind;
            if (kind == TokenKind::Less)
                ++angleDepth;
            else if (kind == TokenKind::Greater && angleDepth > 0)
                --angleDepth;
            else if (kind == TokenKind::LBrace && angleDepth == 0)
                return true;
            else if (kind == TokenKind::Semicolon)
                return false;
            ++cursor;
        }
        return false;
    }

    // Function: Parser::parseLocalFunctionDecl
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
    std::unique_ptr<ast::Stmt> Parser::parseLocalFunctionDecl(std::vector<ast::Annotation> annotations)
    {
        auto stmt = std::make_unique<ast::LocalFunctionDeclStmt>();
        stmt->annotations = std::move(annotations);
        for (const auto &ann : stmt->annotations)
            validateNonGlobalFunctionAnnotation(ann);

        const bool hasPub = match(TokenKind::KwPub);
        const bool hasMod = !hasPub && match(TokenKind::KwMod);
        if (match(TokenKind::KwPrivate))
            core::throwDiagnostic(previous().location, "invalid keyword 'private'");
        (void)hasPub;
        (void)hasMod;

        const bool hasFnKeyword = match(TokenKind::KwFn);
        const auto location = current().location;
        const std::string parsedName = parseQualifiedIdentifier(false);
        stmt->location = location;
        if (parsedName.find("::") != std::string::npos)
            stmt->name = parsedName;
        else
            stmt->name = !namespaceStack_.empty() ? currentNamespacePrefix() + "::" + parsedName : parsedName;
        (void)hasFnKeyword;
        (void)expect(TokenKind::LParen, "expected '(' after local function name");
        if (!check(TokenKind::RParen))
            stmt->parameters = parseParameterList();
        (void)expect(TokenKind::RParen, "expected ')' after parameter list");
        if (!(match(TokenKind::Arrow) || match(TokenKind::Colon)))
            core::throwDiagnostic(current().location, "expected ':' before local function return type");
        stmt->returnType = parseType();
        ++functionDepth_;
        stmt->body = parseBlock();
        --functionDepth_;
        return stmt;
    }

    // Function: Parser::parseLocalStructDecl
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
    std::unique_ptr<ast::Stmt> Parser::parseLocalStructDecl(std::vector<ast::Annotation> annotations)
    {
        auto stmt = std::make_unique<ast::LocalTypeDeclStmt>();
        stmt->location = previous().location;
        stmt->decl = parseStructDecl(false, std::move(annotations));
        return stmt;
    }


    std::unique_ptr<ast::Stmt> Parser::parseLocalModuleBlock()
    {
        const auto &nameToken = expect(TokenKind::Identifier, "expected module name");
        namespaceStack_.push_back(nameToken.lexeme);
        const auto &open = expect(TokenKind::LBrace, "expected '{' to start local module body");

        std::vector<std::unique_ptr<ast::Stmt>> statements;
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            auto annotations = parseAnnotations();
            if (match(TokenKind::KwModule))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(annotations.front().location, "properties cannot be applied to local module blocks");
                statements.push_back(parseLocalModuleBlock());
                continue;
            }

            const bool isPublic = match(TokenKind::KwPub);
            const bool isModuleVisible = !isPublic && match(TokenKind::KwMod);
            if (match(TokenKind::KwPrivate))
                core::throwDiagnostic(previous().location, "invalid keyword 'private'");
            (void)isModuleVisible;

            if (!annotations.empty())
            {
                if (looksLikeLocalFunctionDecl())
                {
                    auto stmt = parseLocalFunctionDecl(std::move(annotations));
                    statements.push_back(std::move(stmt));
                    continue;
                }
                if (check(TokenKind::KwStruct))
                {
                    (void)advance();
                    auto stmt = parseLocalStructDecl(std::move(annotations));
                    statements.push_back(std::move(stmt));
                    continue;
                }
                if (check(TokenKind::KwLet))
                {
                    (void)advance();
                    auto stmt = parseVariableDecl(true, true, std::move(annotations));
                    statements.push_back(std::move(stmt));
                    continue;
                }
                if (check(TokenKind::KwConst))
                {
                    (void)advance();
                    auto stmt = parseVariableDecl(false, true, std::move(annotations));
                    statements.push_back(std::move(stmt));
                    continue;
                }
                core::throwDiagnostic(annotations.front().location, "properties in local module context can only be applied to local functions, local types, and variables");
            }

            if (match(TokenKind::KwLet))
            {
                statements.push_back(parseVariableDecl(true));
                continue;
            }
            if (match(TokenKind::KwConst))
            {
                statements.push_back(parseVariableDecl(false));
                continue;
            }
            if (match(TokenKind::KwStruct))
            {
                statements.push_back(parseLocalStructDecl({}));
                continue;
            }
            if (looksLikeLocalFunctionDecl())
            {
                statements.push_back(parseLocalFunctionDecl({}));
                continue;
            }

            core::throwDiagnostic(current().location, "expected local module member declaration");
        }

        (void)expect(TokenKind::RBrace, "expected '}' to close local module body");
        namespaceStack_.pop_back();

        auto group = std::make_unique<ast::DeclGroupStmt>();
        group->location = open.location;
        group->statements = std::move(statements);
        return group;
    }

    // Function: Parser::parseIdentifierLedStatement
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
    std::unique_ptr<ast::Stmt> Parser::parseIdentifierLedStatement(bool expectSemicolon)
    {
        const auto start = index_;
        auto expr = parseExpression();
        if (match(TokenKind::Assign) || match(TokenKind::PlusAssign) || match(TokenKind::MinusAssign))
        {
            const auto assignKind = previous().kind;
            auto rhs = parseExpression();
            if (auto *var = dynamic_cast<ast::VariableExpr *>(expr.get()))
            {
                auto stmt = std::make_unique<ast::AssignmentStmt>();
                stmt->location = var->location;
                stmt->name = var->name;
                if (assignKind == TokenKind::Assign)
                {
                    stmt->value = std::move(rhs);
                }
                else
                {
                    auto bin = std::make_unique<ast::BinaryExpr>();
                    bin->location = var->location;
                    bin->op = assignKind == TokenKind::PlusAssign ? "+" : "-";
                    bin->left = cloneExprForCompoundAssignment(*expr);
                    bin->right = std::move(rhs);
                    stmt->value = std::move(bin);
                }
                if (expectSemicolon)
                    (void)expect(TokenKind::Semicolon, "expected ';' after assignment");
                return stmt;
            }
            if (auto *member = dynamic_cast<ast::MemberExpr *>(expr.get()))
            {
                auto stmt = std::make_unique<ast::MemberAssignmentStmt>();
                stmt->location = member->location;
                stmt->object = std::move(member->object);
                stmt->member = member->member;
                if (assignKind == TokenKind::Assign)
                {
                    stmt->value = std::move(rhs);
                }
                else
                {
                    auto bin = std::make_unique<ast::BinaryExpr>();
                    bin->location = stmt->location;
                    bin->op = assignKind == TokenKind::PlusAssign ? "+" : "-";
                    auto lhs = std::make_unique<ast::MemberExpr>();
                    lhs->location = stmt->location;
                    lhs->object = cloneExprForCompoundAssignment(*stmt->object);
                    lhs->member = stmt->member;
                    bin->left = std::move(lhs);
                    bin->right = std::move(rhs);
                    stmt->value = std::move(bin);
                }
                if (expectSemicolon)
                    (void)expect(TokenKind::Semicolon, "expected ';' after assignment");
                return stmt;
            }
            if (auto *index = dynamic_cast<ast::IndexExpr *>(expr.get()))
            {
                if (assignKind != TokenKind::Assign)
                    core::throwDiagnostic(index->location, "compound assignment is not supported on indexed targets yet");

                auto stmt = std::make_unique<ast::ExprStmt>();
                stmt->location = index->location;

                auto setExpr = std::make_unique<ast::ArraySetExpr>();
                setExpr->location = index->location;
                setExpr->array = std::move(index->object);
                setExpr->index = std::move(index->index);
                setExpr->value = std::move(rhs);

                stmt->expr = std::move(setExpr);

                if (expectSemicolon)
                    (void)expect(TokenKind::Semicolon, "expected ';' after assignment");

                return stmt;
            }
            core::throwDiagnostic(previous().location, "invalid assignment target");
        }
        if (auto *var = dynamic_cast<ast::VariableExpr *>(expr.get()))
        {
            if (match(TokenKind::PlusPlus) || match(TokenKind::MinusMinus))
            {
                auto stmt = std::make_unique<ast::AssignmentStmt>();
                stmt->location = var->location;
                stmt->name = var->name;
                auto one = std::make_unique<ast::IntegerLiteralExpr>();
                one->location = var->location;
                one->value = 1;
                auto lhs = std::make_unique<ast::VariableExpr>();
                lhs->location = var->location;
                lhs->name = var->name;
                auto bin = std::make_unique<ast::BinaryExpr>();
                bin->location = var->location;
                bin->op = previous().kind == TokenKind::PlusPlus ? "+" : "-";
                bin->left = std::move(lhs);
                bin->right = std::move(one);
                stmt->value = std::move(bin);
                if (expectSemicolon)
                    (void)expect(TokenKind::Semicolon, "expected ';' after increment/decrement");
                return stmt;
            }
        }
        if (expectSemicolon)
            (void)expect(TokenKind::Semicolon, "expected ';' after expression");
        auto stmt = std::make_unique<ast::ExprStmt>();
        stmt->location = tokens_[start].location;
        stmt->expr = std::move(expr);
        return stmt;
    }

    // Function: Parser::parseExpressionStatement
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
    std::unique_ptr<ast::Stmt> Parser::parseExpressionStatement(bool expectSemicolon)
    {
        const auto start = index_;
        auto expr = parseExpression();
        if (match(TokenKind::Assign) || match(TokenKind::PlusAssign) || match(TokenKind::MinusAssign))
        {
            const auto assignKind = previous().kind;
            if (auto *unary = dynamic_cast<ast::UnaryExpr *>(expr.get()))
            {
                if (unary->op == '*')
                {
                    auto stmt = std::make_unique<ast::DerefAssignmentStmt>();
                    stmt->location = unary->location;
                    stmt->pointer = std::move(unary->operand);
                    auto rhs = parseExpression();
                    if (assignKind == TokenKind::Assign)
                    {
                        stmt->value = std::move(rhs);
                    }
                    else
                    {
                        auto bin = std::make_unique<ast::BinaryExpr>();
                        bin->location = stmt->location;
                        bin->op = assignKind == TokenKind::PlusAssign ? "+" : "-";
                        auto lhs = std::make_unique<ast::UnaryExpr>();
                        lhs->location = stmt->location;
                        lhs->op = '*';
                        lhs->operand = cloneExprForCompoundAssignment(*stmt->pointer);
                        bin->left = std::move(lhs);
                        bin->right = std::move(rhs);
                        stmt->value = std::move(bin);
                    }
                    if (expectSemicolon)
                    {
                        (void)expect(TokenKind::Semicolon, "expected ';' after assignment");
                    }
                    return stmt;
                }
            }
            core::throwDiagnostic(previous().location, "invalid assignment target");
        }
        auto stmt = std::make_unique<ast::ExprStmt>();
        stmt->location = tokens_[start].location;
        stmt->expr = std::move(expr);
        if (expectSemicolon)
        {
            (void)expect(TokenKind::Semicolon, "expected ';' after expression");
        }
        return stmt;
    }

    // Function: Parser::parseForInitializer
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
    std::unique_ptr<ast::Stmt> Parser::parseForInitializer()
    {
        if (match(TokenKind::KwConst))
        {
            return parseVariableDecl(false, false);
        }
        if (match(TokenKind::KwLet))
        {
            return parseVariableDecl(true, false);
        }
        if (check(TokenKind::Identifier) || check(TokenKind::KwSelf))
        {
            return parseIdentifierLedStatement(false);
        }
        return parseExpressionStatement(false);
    }

    // Function: Parser::parseForIncrement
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
    std::unique_ptr<ast::Stmt> Parser::parseForIncrement()
    {
        if (check(TokenKind::Identifier) || check(TokenKind::KwSelf))
        {
            return parseIdentifierLedStatement(false);
        }
        return parseExpressionStatement(false);
    }

}
