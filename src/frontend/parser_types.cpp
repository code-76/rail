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

    std::optional<std::uint64_t> Parser::evaluateConstUIntExpr(const ast::Expr &expr) const
    {
        if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
            return integer->value;

        if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
            return paren->operand ? evaluateConstUIntExpr(*paren->operand) : std::nullopt;

        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
        {
            if (const auto it = constIntegerValues_.find(variable->name); it != constIntegerValues_.end())
                return it->second;

            std::optional<std::uint64_t> suffixValue;
            const std::string suffix = "::" + variable->name;
            for (const auto &[key, value] : constIntegerValues_)
            {
                if (key.size() <= suffix.size() || key.rfind(suffix) != (key.size() - suffix.size()))
                    continue;
                if (suffixValue.has_value() && *suffixValue != value)
                    return std::nullopt;
                suffixValue = value;
            }
            return suffixValue;
        }

        if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
        {
            if (unary->operand == nullptr)
                return std::nullopt;
            const auto value = evaluateConstUIntExpr(*unary->operand);
            if (!value.has_value())
                return std::nullopt;
            if (unary->op == '+')
                return value;
            if (unary->op == '-')
                core::throwDiagnostic(unary->location, "array extents must be non-negative integer constant expressions");
            return std::nullopt;
        }

        if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
        {
            if (binary->left == nullptr || binary->right == nullptr)
                return std::nullopt;
            const auto lhs = evaluateConstUIntExpr(*binary->left);
            const auto rhs = evaluateConstUIntExpr(*binary->right);
            if (!lhs.has_value() || !rhs.has_value())
                return std::nullopt;

            if (binary->op == "+")
                return *lhs + *rhs;
            if (binary->op == "-")
            {
                if (*lhs < *rhs)
                    core::throwDiagnostic(binary->location, "array extents must be non-negative integer constant expressions");
                return *lhs - *rhs;
            }
            if (binary->op == "*")
                return (*lhs) * (*rhs);
            if (binary->op == "/")
            {
                if (*rhs == 0)
                    core::throwDiagnostic(binary->location, "array extent division by zero");
                return (*lhs) / (*rhs);
            }
            if (binary->op == "%")
            {
                if (*rhs == 0)
                    core::throwDiagnostic(binary->location, "array extent modulo by zero");
                return (*lhs) % (*rhs);
            }
            if (binary->op == "<<")
                return (*lhs) << (*rhs);
            if (binary->op == ">>")
                return (*lhs) >> (*rhs);
            if (binary->op == "&")
                return (*lhs) & (*rhs);
            if (binary->op == "|")
                return (*lhs) | (*rhs);
            if (binary->op == "^")
                return (*lhs) ^ (*rhs);
            return std::nullopt;
        }

        return std::nullopt;
    }

    std::size_t Parser::parseFixedArrayExtent(const std::string &diagnosticContext)
    {
        auto extentExpr = parseExpression();
        const auto extentValue = extentExpr ? evaluateConstUIntExpr(*extentExpr) : std::nullopt;
        if (!extentValue.has_value())
            core::throwDiagnostic(current().location, diagnosticContext + " requires an integer constant expression, for example [32]");
        (void)expect(TokenKind::RBracket, "expected ']' after array extent");
        return static_cast<std::size_t>(*extentValue);
    }

    void Parser::recordConstIntegerBinding(const std::string &name, const ast::Expr *initializer)
    {
        if (initializer == nullptr)
            return;
        const auto value = evaluateConstUIntExpr(*initializer);
        if (!value.has_value())
            return;
        constIntegerValues_[name] = *value;
        if (!namespaceStack_.empty())
            constIntegerValues_[currentNamespacePrefix() + "::" + name] = *value;
    }

    // Function: Parser::parseType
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
    core::TypeRef Parser::parseType(bool allowTypeChaining)
    {
        if (match(TokenKind::Ellipsis))
        {
            return core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
        }

        core::TypeRef base{};

        if (match(TokenKind::At))
        {
            if (check(TokenKind::Identifier) && current().lexeme == "map")
                core::throwDiagnostic(current().location, "invalid type syntax: use Map<K, V>");
            core::throwDiagnostic(previous().location, "unknown builtin type syntax");
        }
        else if (match(TokenKind::Bang))
        {
            core::throwDiagnostic(previous().location, "unknown builtin type syntax");
        }
        else if (match(TokenKind::Hash))
        {
            core::throwDiagnostic(previous().location,
                                  "builtins use '@'; '#[...]' is reserved for attributes");
        }
        else
        {
            if (match(TokenKind::Question))
            {
                core::throwDiagnostic(previous().location, "invalid type syntax");
            }
            else
            {
                const TokenKind kind = current().kind;
                const auto builtin = typeFromToken(kind);
                if (builtin.kind != core::BuiltinTypeKind::Unknown)
                {
                    (void)advance();
                    base = builtin;
                }
                else if (match(TokenKind::KwStruct))
                {
                    base.kind = core::BuiltinTypeKind::Class;
                    base.name = "Struct";
                    base.structRef = true;
                }
                else if (check(TokenKind::Identifier) || check(TokenKind::KwSelf))
                {
                    const auto rawName = parseQualifiedIdentifier(true);
                    const auto lowered = loweredTypeFromName(rawName);
                    if (lowered.kind != core::BuiltinTypeKind::Unknown || rawName == "undef" || rawName == "any")
                    {
                        base = lowered;
                    }
                    else
                    {
                        bool isTemplateParameter = false;
                        for (auto it = typeTemplateParameterScopes_.rbegin(); it != typeTemplateParameterScopes_.rend(); ++it)
                        {
                            if (it->contains(rawName))
                            {
                                isTemplateParameter = true;
                                break;
                            }
                        }

                        base.kind = core::BuiltinTypeKind::Class;
                        base.name = isTemplateParameter ? rawName : resolveTypeName(rawName);
                        if (match(TokenKind::Less))
                        {
                            do
                            {
                                base.genericArguments.push_back(parseType());
                            }
                            while (match(TokenKind::Comma));
                            (void)expect(TokenKind::Greater, "expected '>' after type arguments");
                        }
                    }
                }
                else
                {
                    core::throwDiagnostic(current().location, "expected builtin type name");
                }
            }
        }

        if (allowTypeChaining && base.kind == core::BuiltinTypeKind::Class && !base.name.empty() && base.genericArguments.empty() && check(TokenKind::Dot))
        {
            std::vector<std::string> chainedMethods;
            while (match(TokenKind::Dot))
            {
                const auto &memberTok = expect(TokenKind::Identifier, "expected method name after '.' in type chaining");
                (void)expect(TokenKind::LParen, "expected '(' after chained type method name");
                if (!check(TokenKind::RParen))
                    core::throwDiagnostic(current().location, "type chaining only supports zero-argument methods");
                (void)expect(TokenKind::RParen, "expected ')' after chained type method call");
                chainedMethods.push_back(memberTok.lexeme);
            }
            base.kind = core::BuiltinTypeKind::TypeQuery;
            base.name = encodeTypeChainingQuery(base.name, chainedMethods);
            base.genericArguments.clear();
            base.structRef = false;
        }

        if (check(TokenKind::LBracket))
        {
            (void)advance();
            core::TypeRef arrayType{};
            arrayType.kind = core::BuiltinTypeKind::Array;
            arrayType.elementKind = base.kind;
            arrayType.elementName = base.name;
            arrayType.elementType = std::make_shared<core::TypeRef>(base);
            arrayType.hasArraySize = true;
            arrayType.arraySize = parseFixedArrayExtent("array types");
            base = arrayType;
        }

        if (check(TokenKind::Arrow) &&
            (index_ + 1) < tokens_.size() &&
            tokens_[index_ + 1].kind == TokenKind::KwStruct)
        {
            (void)advance();
            (void)expect(TokenKind::KwStruct, "expected struct after '->' in type properties");
            if (base.kind != core::BuiltinTypeKind::Class)
                core::throwDiagnostic(previous().location, "type property '->struct' requires a struct/type");
            base.structRef = true;
        }

        while (match(TokenKind::Star))
        {
            ++base.pointerDepth;
        }

        return base;
    }

    // Function: Parser::parseQualifiedIdentifier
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
    std::string Parser::parseQualifiedIdentifier(bool allowSelf)
    {
        const auto parseQualifiedSegment = [&](const char *message) -> std::string
        {
            if (check(TokenKind::Identifier))
                return advance().lexeme;
            if (check(TokenKind::KwVoid) || check(TokenKind::KwBool) || check(TokenKind::KwInt) || check(TokenKind::KwShort) || check(TokenKind::KwLong) ||
                check(TokenKind::KwUInt) || check(TokenKind::KwDouble) || check(TokenKind::KwFloat) || check(TokenKind::KwChar) ||
                check(TokenKind::KwByte) || check(TokenKind::KwString))
                return advance().lexeme;
            core::throwDiagnostic(current().location, message);
        };

        std::string name;

        if (allowSelf && match(TokenKind::KwSelf))
        {
            name = "self";
        }
        else
        {
            name = parseQualifiedSegment("expected identifier");
        }

        while (check(TokenKind::Colon) &&
               (index_ + 1) < tokens_.size() &&
               tokens_[index_ + 1].kind == TokenKind::Colon)
        {
            (void)advance();
            (void)expect(TokenKind::Colon, "expected second ':'");
            name += "::" + parseQualifiedSegment("expected identifier after '::'");
        }

        return name;
    }

    // Function: Parser::parseConstructorInitializer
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
    std::unique_ptr<ast::Expr> Parser::parseConstructorInitializer(const core::TypeRef &type, const core::SourceLocation &location)
    {
        auto ctor = std::make_unique<ast::ConstructorCallExpr>();
        ctor->location = location;
        ctor->targetType = type;

        (void)expect(TokenKind::LParen, "expected '(' after struct type in constructor initialization");
        if (!check(TokenKind::RParen))
            ctor->arguments = parseArgumentList();
        (void)expect(TokenKind::RParen, "expected ')' after constructor arguments");

        return ctor;
    }

    // Function: Parser::parseTypeInitializerMethod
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
    std::unique_ptr<ast::Expr> Parser::parseTypeInitializerMethod(const core::TypeRef &type, const core::SourceLocation &location)
    {
        auto ctor = std::make_unique<ast::ConstructorCallExpr>();
        ctor->location = location;
        ctor->targetType = type;

        (void)expect(TokenKind::Colon, "expected first ':' in type initializer method");
        (void)expect(TokenKind::Colon, "expected second ':' in type initializer method");
        ctor->initializerMethod = expect(TokenKind::Identifier, "expected initializer method name after '::'").lexeme;
        (void)expect(TokenKind::LParen, "expected '(' after type initializer method name");
        if (!check(TokenKind::RParen))
            ctor->arguments = parseArgumentList();
        (void)expect(TokenKind::RParen, "expected ')' after initializer method arguments");

        return ctor;
    }

    // Function: Parser::parseObjectInitializer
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
    std::unique_ptr<ast::Expr> Parser::parseObjectInitializer(const core::TypeRef &declaredType, const core::SourceLocation &location)
    {
        auto initializer = std::make_unique<ast::ObjectInitExpr>();
        initializer->location = location;
        initializer->targetType = declaredType;

        (void)expect(TokenKind::LBrace, "expected '{' after type in inline initializer");
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            const auto &fieldTok = expect(TokenKind::Identifier, "expected field name inside inline initializer");
            (void)expect(TokenKind::Colon, "expected ':' after field name in inline initializer");
            initializer->fieldNames.push_back(fieldTok.lexeme);
            initializer->fieldValues.push_back(parseExpression());

            if (match(TokenKind::Semicolon) || match(TokenKind::Comma))
            {
                while (match(TokenKind::Semicolon) || match(TokenKind::Comma))
                {
                }
                continue;
            }

            if (!check(TokenKind::RBrace))
                core::throwDiagnostic(current().location, "expected ';', ',' or '}' after inline initializer field");
        }
        (void)expect(TokenKind::RBrace, "expected '}' after inline initializer");
        return initializer;
    }

    // Function: Parser::parseDeclarationInitializer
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
    std::unique_ptr<ast::Expr> Parser::parseDeclarationInitializer(const core::TypeRef &declaredType)
    {
        (void)declaredType;
        return parseExpression();
    }

    // Function: Parser::commaStartsSiblingDeclaration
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
    bool Parser::commaStartsSiblingDeclaration() const noexcept
    {
        if (!check(TokenKind::Comma))
            return false;

        if ((index_ + 2) >= tokens_.size())
            return false;

        return tokens_[index_ + 1].kind == TokenKind::Identifier &&
               tokens_[index_ + 2].kind == TokenKind::Colon;
    }

    // Function: Parser::isQualifiedTypeStart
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
    bool Parser::isQualifiedTypeStart() const noexcept
    {
        if (check(TokenKind::At) || check(TokenKind::Hash) || check(TokenKind::Ellipsis) || check(TokenKind::KwStruct))
            return true;
        const auto builtin = typeFromToken(current().kind);
        if (builtin.kind != core::BuiltinTypeKind::Unknown)
            return true;

        if (!check(TokenKind::Identifier) && !check(TokenKind::KwSelf))
            return false;

        std::size_t look = index_;
        std::string name = tokens_[look].lexeme;
        ++look;

        while ((look + 1) < tokens_.size() &&
               tokens_[look].kind == TokenKind::Colon &&
               tokens_[look + 1].kind == TokenKind::Colon)
        {
            look += 2;
            if (look >= tokens_.size() || tokens_[look].kind != TokenKind::Identifier)
                return false;
            name += "::" + tokens_[look].lexeme;
            ++look;
        }

        const auto builtinByName = loweredTypeFromName(name);
        return builtinByName.kind != core::BuiltinTypeKind::Unknown || name == "any" || knownTypeNames_.contains(name) ||
               (!namespaceStack_.empty() && knownTypeNames_.contains(currentNamespacePrefix() + "::" + name));
    }

    // Function: Parser::isCastTypeStart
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
    bool Parser::isCastTypeStart() const noexcept
    {
        return isQualifiedTypeStart();
    }

    // Function: Parser::isBuiltinDataTypeArgumentStart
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
    bool Parser::isBuiltinDataTypeArgumentStart() const noexcept
    {
        if (check(TokenKind::Question))
            return false;
        if (check(TokenKind::At) || check(TokenKind::Hash) || check(TokenKind::Ellipsis) || check(TokenKind::KwStruct))
            return true;

        const auto builtin = typeFromToken(current().kind);
        if (builtin.kind != core::BuiltinTypeKind::Unknown)
            return true;

        if (check(TokenKind::KwSelf))
            return true;

        if (!check(TokenKind::Identifier))
            return false;

        const auto &name = current().lexeme;
        for (auto it = typeTemplateParameterScopes_.rbegin(); it != typeTemplateParameterScopes_.rend(); ++it)
        {
            if (it->contains(name))
                return true;
        }

        return isQualifiedTypeStart();
    }

    // Function: Parser::parseArgumentList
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
    std::vector<std::unique_ptr<ast::Expr>> Parser::parseArgumentList()
    {
        std::vector<std::unique_ptr<ast::Expr>> args;
        do
        {
            if ((check(TokenKind::Identifier) || check(TokenKind::KwSelf)) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Ellipsis)
            {
                const auto nameTok = advance();
                (void)expect(TokenKind::Ellipsis, "expected '...' after variadic forward name");
                auto forward = std::make_unique<ast::VariadicForwardExpr>(nameTok.lexeme);
                forward->location = nameTok.location;
                args.push_back(std::move(forward));
            }
            else
            {
                args.push_back(parseExpression());
            }
        } while (match(TokenKind::Comma));
        return args;
    }

}
