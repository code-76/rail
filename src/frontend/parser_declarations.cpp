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

#include <algorithm>
#include <utility>

#include "rail/core/diagnostic.hpp"

namespace rail::frontend
{

using namespace detail;


    // Function: Parser::parseTopLevel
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
    std::unique_ptr<ast::Decl> Parser::parseTopLevel()
    {
        auto annotations = parseAnnotations();

        const bool isPublic = match(TokenKind::KwPub);
        const bool isModuleVisible = !isPublic && match(TokenKind::KwMod);
        if (match(TokenKind::KwPrivate))
            core::throwDiagnostic(previous().location, "invalid keyword 'private'");
        const bool isPrivateDecl = !isPublic;
        (void)isModuleVisible;

        if (match(TokenKind::KwExtern))
        {
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, fields, and variables");
            return parseExternDecl(isPrivateDecl);
        }
        if (match(TokenKind::KwNamespace))
        {
            if (isPublic)
                core::throwDiagnostic(previous().location, "'pub' cannot be applied to namespace blocks");
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties cannot be applied to namespace blocks");
            parseNamespaceBlock();
            if (pendingDeclarations_.empty())
                core::throwDiagnostic(previous().location, "namespace block cannot be empty");
            auto out = std::move(pendingDeclarations_.front());
            pendingDeclarations_.pop_front();
            return out;
        }
        if (match(TokenKind::KwModule))
        {
            if (isPublic)
                core::throwDiagnostic(previous().location, "'pub' cannot be applied to module blocks");
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties cannot be applied to module blocks");
            parseModuleBlock();
            if (pendingDeclarations_.empty())
            {
                core::emitWarning(previous().location, "module block is empty");
                return nullptr;
            }
            auto out = std::move(pendingDeclarations_.front());
            pendingDeclarations_.pop_front();
            return out;
        }
        if (match(TokenKind::KwFn))
        {
            return parseFunctionDecl(false, std::move(annotations), isPrivateDecl);
        }
        if (match(TokenKind::KwExport))
        {
            if (match(TokenKind::KwFn))
                return parseFunctionDecl(true, std::move(annotations), isPrivateDecl);
            if (match(TokenKind::KwLet))
                return parseGlobalVarDecl(true, true, isPrivateDecl, std::move(annotations));
            if (match(TokenKind::KwConst))
                return parseGlobalVarDecl(false, true, isPrivateDecl, std::move(annotations));
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties in export context can only be applied to fn, let, or const");
            core::throwDiagnostic(current().location, "expected fn, let or const after export");
        }
        if (match(TokenKind::KwClass))
        {
            core::throwDiagnostic(previous().location, "unexpected token 'class'; hint: use 'struct' with impl methods");
        }
        if (match(TokenKind::KwGroup))
        {
            core::throwDiagnostic(previous().location, "unexpected token 'group'; hint: use 'struct'");
        }
        if (match(TokenKind::KwEnum))
        {
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, fields, and variables");
            return parseEnumDecl(isPrivateDecl);
        }
        if (match(TokenKind::KwLet))
        {
            return parseGlobalVarDecl(true, false, isPrivateDecl, std::move(annotations));
        }
        if (match(TokenKind::KwConst))
        {
            return parseGlobalVarDecl(false, false, isPrivateDecl, std::move(annotations));
        }
        if (match(TokenKind::KwType))
        {
            if (!annotations.empty())
                core::throwDiagnostic(previous().location, "properties cannot be applied to type aliases");
            return parseTypeDecl(isPrivateDecl);
        }
        if (match(TokenKind::KwStruct))
        {
            return parseStructDecl(isPrivateDecl, std::move(annotations));
        }
        core::throwDiagnostic(current().location, "expected top-level declaration", "A source file can contain declarations such as fn, enum, namespace, type, struct, extern, let, const, or export.");
    }

    // Function: Parser::parseExternDecl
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
    std::unique_ptr<ast::Decl> Parser::parseExternDecl(bool isPrivate)
    {
        const auto location = previous().location;

        std::string abiName = "rail";
        if (check(TokenKind::StringLiteral))
        {
            abiName = advance().lexeme;
        }
        else if (check(TokenKind::LParen))
        {
            core::throwDiagnostic(current().location,
                                  "invalid extern ABI syntax; hint: use extern \"C\"");
        }
        if (abiName == "C")
            abiName = "c";

        if (match(TokenKind::Colon))
        {
            auto decl = std::make_unique<ast::GlobalVarDecl>();
            decl->location = location;
            decl->isExtern = true;
            decl->isPrivate = isPrivate;
            decl->abi = abiName;
            decl->type = parseType();

            bool sawCollectionLet = false;
            if (match(TokenKind::Arrow))
            {
                (void)expect(TokenKind::KwLet, "expected let after '->' in extern variable declaration");
                if (decl->type.isArray())
                    core::throwDiagnostic(current().location, "arrays are mutable by default; extern array declarations must not use '->let'");
                if (!decl->type.isMap())
                    core::throwDiagnostic(current().location, "extern variable property '->let' requires a map type");
                sawCollectionLet = true;
            }

            decl->name = expect(TokenKind::Identifier, "expected extern variable name").lexeme;

            if (!sawCollectionLet && match(TokenKind::Arrow))
            {
                (void)expect(TokenKind::KwLet, "expected let after '->' in extern variable declaration");
                if (decl->type.isArray())
                    core::throwDiagnostic(current().location, "arrays are mutable by default; extern array declarations must not use '->let'");
                if (!decl->type.isMap())
                    core::throwDiagnostic(current().location, "extern variable property '->let' requires a map type");
                sawCollectionLet = true;
            }

            decl->isMutable = decl->type.isMap() ? sawCollectionLet : true;
            (void)expect(TokenKind::Semicolon, "expected ';' after extern variable declaration");
            return decl;
        }

        auto decl = std::make_unique<ast::ExternDecl>();
        decl->location = location;
        decl->isPrivate = isPrivate;
        decl->abi = abiName;

        (void)match(TokenKind::KwFn);
        decl->name = parseQualifiedIdentifier();
        while (match(TokenKind::Star))
            decl->name += "*";
        if (check(TokenKind::Colon) &&
            (index_ + 1) < tokens_.size() &&
            tokens_[index_ + 1].kind == TokenKind::Colon)
        {
            (void)advance();
            (void)expect(TokenKind::Colon, "expected second ':'");
            decl->name += "::" + parseQualifiedIdentifier();
        }
        if (const auto methodSep = decl->name.rfind("::"); methodSep != std::string::npos)
        {
            std::string owner = decl->name.substr(0, methodSep);
            const std::string member = decl->name.substr(methodSep + 2);
            std::size_t pointerDepth = 0;
            while (!owner.empty() && owner.back() == '*')
            {
                owner.pop_back();
                ++pointerDepth;
            }
            const std::string resolvedBaseOwner = resolveTypeName(owner);
            if (resolvedBaseOwner != owner || pointerDepth != 0)
                decl->name = resolvedBaseOwner + std::string(pointerDepth, '*') + "::" + member;
        }
        if (check(TokenKind::Less))
            decl->templateArguments = parseTemplateArgumentList();

        const bool shorthandTemplateExtern = !decl->templateArguments.empty() && abiName == "rail";

        (void)expect(TokenKind::LParen, "expected '(' after extern function name");
        if (!check(TokenKind::RParen))
        {
            if (shorthandTemplateExtern)
            {
                do
                {
                    ast::Parameter parameter;
                    parameter.location = current().location;
                    if (match(TokenKind::Ellipsis))
                    {
                        parameter.isVariadic = true;
                        parameter.name.clear();
                        parameter.type = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
                    }
                    else
                    {
                        const auto &paramName = expect(TokenKind::Identifier, "expected parameter name in extern template specialization");
                        parameter.location = paramName.location;
                        parameter.name = paramName.lexeme;
                        parameter.type = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
                        if (match(TokenKind::Colon))
                            parameter.type = parseType();
                    }
                    decl->parameters.push_back(std::move(parameter));
                } while (match(TokenKind::Comma));
            }
            else
            {
                decl->parameters = parseParameterList();
            }
        }
        (void)expect(TokenKind::RParen, "expected ')' after parameter list");
        if (match(TokenKind::Colon))
            decl->returnType = parseType();
        else if (shorthandTemplateExtern)
            decl->returnType = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
        else
            core::throwDiagnostic(current().location, "expected ':' before return type");
        (void)expect(TokenKind::Semicolon, "expected ';' after extern declaration");

        return decl;
    }

    // Function: Parser::parseFunctionDecl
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
    std::unique_ptr<ast::FunctionDecl> Parser::parseFunctionDecl(bool isExport, std::vector<ast::Annotation> annotations, bool isPrivate)
    {
        auto decl = std::make_unique<ast::FunctionDecl>();
        decl->location = previous().location;
        decl->isExport = isExport;
        decl->isPrivate = isPrivate;
        decl->annotations = std::move(annotations);

        decl->name = parseQualifiedIdentifier();
        while (match(TokenKind::Star))
            decl->name += "*";
        if (check(TokenKind::Colon) &&
            (index_ + 1) < tokens_.size() &&
            tokens_[index_ + 1].kind == TokenKind::Colon)
        {
            (void)advance();
            (void)expect(TokenKind::Colon, "expected second ':'");
            decl->name += "::" + parseQualifiedIdentifier();
        }
        if (const auto methodSep = decl->name.rfind("::"); methodSep != std::string::npos)
        {
            std::string owner = decl->name.substr(0, methodSep);
            const std::string member = decl->name.substr(methodSep + 2);
            std::size_t pointerDepth = 0;
            while (!owner.empty() && owner.back() == '*')
            {
                owner.pop_back();
                ++pointerDepth;
            }
            const std::string resolvedBaseOwner = resolveTypeName(owner);
            if (resolvedBaseOwner != owner || pointerDepth != 0)
                decl->name = resolvedBaseOwner + std::string(pointerDepth, '*') + "::" + member;
        }
        if (check(TokenKind::Less))
            decl->templateParameters = parseTemplateParameterList();
        for (const auto &ann : decl->annotations)
            validateGlobalFunctionAnnotation(ann);
        const bool isEntry = hasAnnotationNamed(decl->annotations, "entry");
        if (isEntry && !decl->templateParameters.empty())
            core::throwDiagnostic(decl->location, "#[entry] cannot be applied to template functions");

        typeTemplateParameterScopes_.push_back({});
        for (const auto &param : decl->templateParameters)
            typeTemplateParameterScopes_.back().insert(param);

        (void)expect(TokenKind::LParen, "expected '(' after function name");
        if (!check(TokenKind::RParen))
        {
            decl->parameters = parseParameterList();
        }
        (void)expect(TokenKind::RParen, "expected ')' after parameter list");
        if (!decl->parameters.empty())
        {
            auto &selfParam = decl->parameters.front();
            if ((selfParam.name == "self" || selfParam.name == "this") && decl->name.find("::") == std::string::npos)
                core::throwDiagnostic(selfParam.location, "'self' cannot be declared as a normal function parameter; it only exists implicitly inside impl methods");
            if (decl->name.find("::") != std::string::npos &&
                (selfParam.name == "self" || selfParam.name == "this") &&
                selfParam.type.kind == core::BuiltinTypeKind::Class &&
                selfParam.type.pointerDepth == 0)
            {
                selfParam.type.structRef = true;
            }
        }
        if (match(TokenKind::Colon))
        {
            decl->returnType = parseType();
            decl->returnsSelf = decl->returnType.kind == core::BuiltinTypeKind::Class && decl->returnType.name == "self";
        }
        else if (decl->name == "main")
        {
            decl->returnType = core::TypeRef{core::BuiltinTypeKind::Int, ""};
        }
        else
        {
            core::throwDiagnostic(current().location, "expected ':' before return type");
        }

        const bool allowsDeclarationOnly =
            hasAnnotationNamed(decl->annotations, "Intrinsic") ||
            hasAnnotationNamed(decl->annotations, "Builtin");

        if (match(TokenKind::Semicolon))
        {
            if (!allowsDeclarationOnly)
                core::throwDiagnostic(previous().location, "declaration-only functions require #[intrinsic(...)] or #[builtin(...)]");
        }
        else
        {
            ++functionDepth_;
            decl->body = parseBlock();
            --functionDepth_;
        }

        typeTemplateParameterScopes_.pop_back();
        return decl;
    }

    // Function: Parser::parseClassDecl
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
    std::unique_ptr<ast::ClassDecl> Parser::parseClassDecl(bool isPrivate, std::vector<ast::Annotation> annotations)
    {
        auto decl = std::make_unique<ast::ClassDecl>();
        decl->location = previous().location;
        decl->name = expect(TokenKind::Identifier, "expected type name").lexeme;
        decl->isPrivate = isPrivate;
        decl->annotations = std::move(annotations);
        for (const auto &ann : decl->annotations)
        {
            if (ann.name == "Risky")
                core::throwDiagnostic(ann.location, "unknown property 'Risky'");
            if (ann.name == "Index")
                core::throwDiagnostic(ann.location, "unknown attribute '#[index]'");
            if (ann.name == "Strict" && ann.argument == "Initialize")
            {
                decl->requiresInitializer = true;
                continue;
            }
            if (ann.name == "struct" && ann.argument == "NoInline")
            {
                decl->noInlineInitializer = true;
                continue;
            }
            const bool allowed =
                ann.name == "Todo" || ann.name == "Review" || ann.name == "Audit" || ann.name == "Notice" || ann.name == "Trace" ||
                ann.name == "Experimental" || ann.name == "Unsafe" || ann.name == "Deprecated" || ann.name == "Warning" ||
                ann.name == "Align" || ann.name == "Pack" || ann.name == "Layout" || ann.name == "NoInit" ||
                ann.name == "ThreadLocal" || ann.name == "Pinned" || ann.name == "Default" || ann.name == "Since" || ann.name == "Feature" || ann.name == "ImplicitAlias";
            if (allowed)
                continue;

            core::throwDiagnostic(ann.location, "unsupported property on this type declaration");
        }
        if (!namespaceStack_.empty())
            knownTypeNames_.insert(currentNamespacePrefix() + "::" + decl->name);
        else
            knownTypeNames_.insert(decl->name);

        if (match(TokenKind::Colon))
        {
            (void)expect(TokenKind::KwStatic, "expected static after ':'");
            decl->isStatic = true;
        }

        (void)expect(TokenKind::LBrace, "expected '{' to start type body");
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            auto annotations = parseAnnotations();
            const bool isPublicMember = match(TokenKind::KwPub);
            const bool isModuleMember = !isPublicMember && match(TokenKind::KwMod);
            if (match(TokenKind::KwPrivate))
                core::throwDiagnostic(previous().location, "invalid keyword 'private'");
            const bool isPrivate = !isPublicMember;
            (void)isModuleMember;
            if (match(TokenKind::KwExtern))
            {
                if (!annotations.empty())
                    core::throwDiagnostic(previous().location, "properties can only be applied to functions, methods, fields, and variables");
                parseClassExternMember(*decl, isPrivate);
                continue;
            }
            if (match(TokenKind::KwFn))
            {
                decl->methods.push_back(parseClassMethod(isPrivate, std::move(annotations)));
                continue;
            }
            if (check(TokenKind::Identifier) && looksLikeLogicalMemberMethodDecl())
            {
                decl->methods.push_back(parseLogicalTypeMethod(isPrivate, std::move(annotations)));
                continue;
            }
            if (check(TokenKind::KwNamespace))
                core::throwDiagnostic(current().location, "namespaces are not allowed inside this type body");
            if (!annotations.empty() && !check(TokenKind::KwLet) && !check(TokenKind::KwConst))
                core::throwDiagnostic(current().location, "properties here can only be applied to methods and fields");
            if (match(TokenKind::KwLet) || match(TokenKind::KwConst))
            {
                const bool isMutable = previous().kind == TokenKind::KwLet;
                auto fields = parseClassFields(isPrivate, isMutable, std::move(annotations));
                for (auto &field : fields)
                    decl->fields.push_back(std::move(field));
                continue;
            }
            core::throwDiagnostic(current().location, "expected field, method, or extern member");
        }
        (void)expect(TokenKind::RBrace, "expected '}' to close type body");
        if (!decl->indexField.empty())
        {
            auto it = std::find_if(decl->fields.begin(), decl->fields.end(), [&](const ast::FieldDecl &field) { return field.name == decl->indexField; });
            if (it == decl->fields.end())
                core::throwDiagnostic(decl->location, "indexed storage refers to an unknown field: " + decl->indexField);
        }
        if (decl->fields.empty() && decl->methods.empty())
            emitParserWarning(decl->location, "type '" + decl->name + "' is empty", "Add fields and methods or remove the declaration.");
        return decl;
    }

    // Function: Parser::parseGroupDecl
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
    std::unique_ptr<ast::ClassDecl> Parser::parseGroupDecl(bool isPrivate, std::vector<ast::Annotation> annotations)
    {
        auto decl = std::make_unique<ast::ClassDecl>();
        decl->location = previous().location;
        decl->name = expect(TokenKind::Identifier, "expected type name").lexeme;
        decl->isPrivate = isPrivate;
        decl->annotations = std::move(annotations);
        if (!namespaceStack_.empty())
            knownTypeNames_.insert(currentNamespacePrefix() + "::" + decl->name);
        else
            knownTypeNames_.insert(decl->name);
        decl->isGroup = true;
        for (const auto &ann : decl->annotations)
        {
            if (ann.name == "Index")
                core::throwDiagnostic(ann.location, "unknown attribute '#[index]'");
            if (ann.name == "Strict" && ann.argument == "Initialize")
            {
                decl->requiresInitializer = true;
                continue;
            }
            if (ann.name == "struct" && ann.argument == "NoInline")
            {
                decl->noInlineInitializer = true;
                continue;
            }

            const bool allowed =
                ann.name == "Todo" || ann.name == "Review" || ann.name == "Audit" || ann.name == "Notice" || ann.name == "Trace" ||
                ann.name == "Experimental" || ann.name == "Unsafe" || ann.name == "Deprecated" || ann.name == "Warning" ||
                ann.name == "Align" || ann.name == "Pack" || ann.name == "Layout" || ann.name == "NoInit" || ann.name == "Since" || ann.name == "Feature" || ann.name == "ImplicitAlias";
            if (allowed)
                continue;

            core::throwDiagnostic(ann.location, "unsupported property on this type declaration");
        }

        (void)expect(TokenKind::LBrace, "expected '{' to start type body");
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            decl->fields.push_back(parseGroupField());
            if (match(TokenKind::Comma))
            {
                continue;
            }
            if (!check(TokenKind::RBrace))
            {
                core::throwDiagnostic(current().location, "expected ',' or '}' after field");
            }
        }
        (void)expect(TokenKind::RBrace, "expected '}' to close type body");
        if (decl->fields.empty())
            // Function: emitParserWarning
            // Area: frontend parsing and source loading.
            // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
            // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
            // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
            // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
            // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
            // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
            // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
            // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
            // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
            // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
            // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
            // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
            // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
            emitParserWarning(decl->location, "aggregate '" + decl->name + "' has no fields", "Add fields or remove the declaration.");
        return decl;
    }

    // Function: Parser::parseEnumDecl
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
    std::unique_ptr<ast::EnumDecl> Parser::parseEnumDecl(bool isPrivate)
    {
        auto decl = std::make_unique<ast::EnumDecl>();
        decl->location = previous().location;
        decl->name = expect(TokenKind::Identifier, "expected enum name").lexeme;
        decl->isPrivate = isPrivate;
        if (!namespaceStack_.empty())
            knownTypeNames_.insert(currentNamespacePrefix() + "::" + decl->name);
        else
            knownTypeNames_.insert(decl->name);
        (void)expect(TokenKind::LBrace, "expected '{' to start enum body");
        std::int64_t nextValue = 0;
        while (!check(TokenKind::RBrace) && !atEnd())
        {
            ast::EnumItem item;
            const auto &name = expect(TokenKind::Identifier, "expected enum item name");
            item.location = name.location;
            item.name = name.lexeme;
            item.value = nextValue;
            if (match(TokenKind::Assign))
            {
                bool negative = match(TokenKind::Minus);
                const auto &valueTok = expect(TokenKind::IntegerLiteral, "expected integer literal in enum value");
                item.value = static_cast<std::int64_t>(parseUnsignedIntegerLiteral(valueTok));
                if (negative)
                    item.value = -item.value;
            }
            decl->items.push_back(item);
            nextValue = item.value + 1;
            if (!match(TokenKind::Comma))
                break;
        }
        (void)expect(TokenKind::RBrace, "expected '}' to close enum body");
        if (decl->items.empty())
            // Function: emitParserWarning
            // Area: frontend parsing and source loading.
            // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
            // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
            // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
            // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
            // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
            // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
            // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
            // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
            // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
            // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
            // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
            // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
            // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
            emitParserWarning(decl->location, "enum '" + decl->name + "' has no items", "Add enum items or remove the declaration.");
        return decl;
    }

    // Function: Parser::parseTypeDecl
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
    std::unique_ptr<ast::Decl> Parser::parseTypeDecl(bool isPrivate)
    {
        const auto location = previous().location;
        const auto &nameTok = expect(TokenKind::Identifier, "expected type alias name");
        const std::string rawName = nameTok.lexeme;
        const std::string resolvedName = !namespaceStack_.empty() ? currentNamespacePrefix() + "::" + rawName : rawName;

        if (check(TokenKind::Less))
            // Function: core::throwDiagnostic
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
            core::throwDiagnostic(current().location, "generic logical types now use 'struct', not 'type'");

        auto decl = std::make_unique<ast::TypeAliasDecl>();
        decl->location = location;
        decl->isPrivate = isPrivate;
        decl->name = resolvedName;
        (void)expect(TokenKind::Colon, "expected ':' after type alias name");
        decl->targetType = parseType();
        (void)expect(TokenKind::Semicolon, "expected ';' after type alias declaration");
        knownTypeNames_.insert(resolvedName);
        return decl;
    }

    // Function: Parser::parseStructDecl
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
    std::unique_ptr<ast::Decl> Parser::parseStructDecl(bool isPrivate, std::vector<ast::Annotation> annotations)
    {
        const auto location = previous().location;
        const auto &nameTok = expect(TokenKind::Identifier, "expected struct name");
        const std::string rawName = nameTok.lexeme;
        const std::string resolvedName = !namespaceStack_.empty() ? currentNamespacePrefix() + "::" + rawName : rawName;

        auto decl = std::make_unique<ast::TypeTemplateDecl>();
        decl->location = location;
        decl->isPrivate = isPrivate;
        decl->name = resolvedName;
        decl->annotations = std::move(annotations);
        for (const auto &ann : decl->annotations)
        {
            if (ann.name == "Index")
                core::throwDiagnostic(ann.location, "unknown attribute '#[index]'");
            if (ann.name == "Strict" && ann.argument == "Initialize")
            {
                decl->requiresInitializer = true;
                continue;
            }
            if (ann.name == "struct" && ann.argument == "NoInline")
            {
                decl->noInlineInitializer = true;
                continue;
            }

            const bool allowed =
                ann.name == "Todo" || ann.name == "Review" || ann.name == "Audit" || ann.name == "Notice" || ann.name == "Trace" ||
                ann.name == "Experimental" || ann.name == "Unsafe" || ann.name == "Deprecated" ||
                ann.name == "Warning" || ann.name == "StrictReturn" || ann.name == "Safe" ||
                ann.name == "Align" || ann.name == "Pack" || ann.name == "Layout" || ann.name == "NoInit" || ann.name == "Since" || ann.name == "Feature" || ann.name == "ImplicitAlias";
            if (allowed)
                continue;

            core::throwDiagnostic(ann.location, "unsupported property on struct declaration");
        }
        if (check(TokenKind::Less))
            decl->templateParameters = parseTemplateParameterList();
        knownTypeNames_.insert(resolvedName);
        if (match(TokenKind::Assign))
            core::throwDiagnostic(previous().location, "struct declarations must not use '='; write 'struct Name { ... }'");
        (void)expect(TokenKind::LBrace, "expected '{' to start struct body");

        typeTemplateParameterScopes_.push_back({});
        for (const auto &param : decl->templateParameters)
            typeTemplateParameterScopes_.back().insert(param);

        while (!check(TokenKind::RBrace) && !atEnd())
        {
            auto annotations = parseAnnotations();
            const bool isPublicMember = match(TokenKind::KwPub);
            const bool isModuleMember = !isPublicMember && match(TokenKind::KwMod);
            if (match(TokenKind::KwPrivate))
                core::throwDiagnostic(previous().location, "invalid keyword 'private'");
            const bool memberIsPrivate = !isPublicMember;
            (void)isModuleMember;
            if (match(TokenKind::KwLet) || match(TokenKind::KwConst))
            {
                const bool isMutable = previous().kind == TokenKind::KwLet;
                auto fields = parseClassFields(memberIsPrivate, isMutable, std::move(annotations));
                for (auto &field : fields)
                    decl->fields.push_back(std::move(field));
                continue;
            }
            if (match(TokenKind::KwStatic))
                core::throwDiagnostic(previous().location, "'static' is no longer allowed inside struct methods; use plain method syntax and mark initializer methods with #[CONSTRUCTOR]");
            if (match(TokenKind::KwFn))
                core::throwDiagnostic(previous().location, "'fn' is not allowed inside struct; use plain method syntax");
            if (check(TokenKind::Identifier) && looksLikeLogicalMemberMethodDecl())
            {
                decl->methods.push_back(parseLogicalTypeMethod(memberIsPrivate, std::move(annotations)));
                continue;
            }
            if (check(TokenKind::Identifier) && (index_ + 1) < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::Colon)
            {
                auto fields = parseClassFields(memberIsPrivate, true, std::move(annotations));
                for (auto &field : fields)
                    decl->fields.push_back(std::move(field));
                continue;
            }
            if (!annotations.empty())
                core::throwDiagnostic(current().location, "properties inside structs can only be applied to fields and methods");
            core::throwDiagnostic(current().location, "expected struct field or method declaration");
        }

        typeTemplateParameterScopes_.pop_back();
        (void)expect(TokenKind::RBrace, "expected '}' to close struct body");
        if (!decl->indexField.empty())
        {
            auto it = std::find_if(decl->fields.begin(), decl->fields.end(), [&](const ast::FieldDecl &field) { return field.name == decl->indexField; });
            if (it == decl->fields.end())
                core::throwDiagnostic(location, "indexed storage refers to an unknown struct field: " + decl->indexField);
        }
        (void)match(TokenKind::Semicolon);
        knownTypeNames_.insert(resolvedName);
        return decl;
    }

    // Function: Parser::parseGlobalVarDecl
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
    std::unique_ptr<ast::GlobalVarDecl> Parser::parseGlobalVarDecl(bool isMutable, bool isExport, bool isPrivate, std::vector<ast::Annotation> annotations)
    {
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

        const auto &name = expect(TokenKind::Identifier, "expected global variable name");

        core::TypeRef type{core::BuiltinTypeKind::Unknown, ""};
        bool hasExplicitType = false;
        bool hasArraySuffix = false;
        std::size_t arraySize = 0;
        std::unique_ptr<ast::Expr> initializer;

        if (match(TokenKind::LBracket))
        {
            hasArraySuffix = true;
            if (!check(TokenKind::IntegerLiteral))
                core::throwDiagnostic(current().location, "array declarations require a fixed size literal, for example let x[16]: int;");
            arraySize = static_cast<std::size_t>(parseUnsignedIntegerLiteral(advance()));
            (void)expect(TokenKind::RBracket, "expected ']' after array declaration size");
        }

        if (match(TokenKind::Colon))
        {
            hasExplicitType = true;
            type = parseType(false);
            if (type.isArray())
                core::throwDiagnostic(name.location, "array declarations must place the element type after ':'");
            if (hasArraySuffix)
                type = makeSizedArrayType(type, arraySize);
        }
        else if (hasArraySuffix)
        {
            hasExplicitType = true;
            type = makeSizedArrayType(core::TypeRef{core::BuiltinTypeKind::Unknown, ""}, arraySize);
        }

        if (hasArraySuffix && match(TokenKind::Assign))
        {
            initializer = parseExpression();
            auto *arrayLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(initializer.get());
            if (arrayLiteral == nullptr)
                core::throwDiagnostic(name.location, "array declarations use brace initializers, for example let values[3] = {1, 2, 3};");
            if (!hasExplicitType && arrayLiteral->elements.empty())
                core::throwDiagnostic(name.location, "inferred array declarations require at least one value inside '{...}'");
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
        else if (!hasExplicitType)
        {
            core::throwDiagnostic(name.location, "array declaration without element type requires a brace initializer");
        }

        auto decl = std::make_unique<ast::GlobalVarDecl>();
        decl->location = name.location;
        decl->isMutable = isMutable;
        decl->isExport = isExport;
        decl->isPrivate = isPrivate;
        decl->name = !namespaceStack_.empty() ? currentNamespacePrefix() + "::" + name.lexeme : name.lexeme;
        decl->type = type;
        decl->initializer = std::move(initializer);
        decl->annotations = annotations;
        for (const auto &property : decl->annotations)
        {
            if (property.name == "const")
                decl->isMutable = false;
        }
        (void)expect(TokenKind::Semicolon, "expected ';' after global variable declaration");
        return decl;
    }

    // Function: Parser::parseTemplateParameterList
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
    std::vector<std::string> Parser::parseTemplateParameterList()
    {
        std::vector<std::string> parameters;
        (void)expect(TokenKind::Less, "expected '<' to start template parameter list");
        if (!check(TokenKind::Greater))
        {
            do
            {
                const auto &nameTok = expect(TokenKind::Identifier, "expected template parameter name");
                std::string name = nameTok.lexeme;

                if (match(TokenKind::LBracket))
                    (void)expect(TokenKind::RBracket, "expected ']' after template array qualifier");

                if (match(TokenKind::Arrow))
                {
                    (void)expect(TokenKind::KwLet, "expected let after '->' in template parameter qualifier");
                }

                while (match(TokenKind::Star))
                {
                    // Pointer-qualified template parameters such as X*, X[]*, X[]->let*, X** are
                    // accepted as syntax sugar for pointer/array/list-capable placeholders.
                    // The current template system substitutes by identifier name, so the
                    // logical parameter name remains the base identifier.
                }
                parameters.push_back(std::move(name));
            } while (match(TokenKind::Comma));
        }
        (void)expect(TokenKind::Greater, "expected '>' to close template parameter list");
        return parameters;
    }

    // Function: Parser::parseTemplateArgumentList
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
    std::vector<core::TypeRef> Parser::parseTemplateArgumentList()
    {
        std::vector<core::TypeRef> arguments;
        (void)expect(TokenKind::Less, "expected '<' to start template argument list");

        // Struct: TemplateArgumentDepthGuard
        // Area: frontend parsing and source loading.
        // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
        // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
        // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
        // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
        // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
        // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
        // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
        // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
        // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
        // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
        // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
        struct TemplateArgumentDepthGuard
        {
            std::size_t &depth;
            explicit TemplateArgumentDepthGuard(std::size_t &value) : depth(value) { ++depth; }
            ~TemplateArgumentDepthGuard() { --depth; }
        } guard(templateArgumentDepth_);

        if (!check(TokenKind::Greater))
        {
            do
            {
                arguments.push_back(parseType());
            } while (match(TokenKind::Comma));
        }
        (void)expect(TokenKind::Greater, "expected '>' to close template argument list");
        return arguments;
    }

    // Function: Parser::parseParameterList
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
    std::vector<ast::Parameter> Parser::parseParameterList()
    {
        std::vector<ast::Parameter> parameters;
        do
        {
            parameters.push_back(parseParameter());
        } while (match(TokenKind::Comma));
        return parameters;
    }

    // Function: Parser::parseParameter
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
    ast::Parameter Parser::parseParameter()
    {
        const auto parseAnyParameterSuffix = [&](ast::Parameter &parameter)
        {
            parameter.type = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            if (match(TokenKind::LBracket))
            {
                core::TypeRef arrayType{};
                arrayType.kind = core::BuiltinTypeKind::Array;
                arrayType.elementKind = core::BuiltinTypeKind::Unknown;
                arrayType.elementName.clear();
                arrayType.elementType = std::make_shared<core::TypeRef>(parameter.type);
                if (!check(TokenKind::IntegerLiteral))
                    core::throwDiagnostic(current().location, "parameter arrays require a fixed size literal, for example value?[32]");
                arrayType.hasArraySize = true;
                arrayType.arraySize = static_cast<std::size_t>(parseUnsignedIntegerLiteral(advance()));
                (void)expect(TokenKind::RBracket, "expected ']' after any-array parameter");
                parameter.type = arrayType;
            }
            if (match(TokenKind::Arrow))
            {
                (void)expect(TokenKind::KwLet, "expected let after '->' in any-parameter properties");
                if (parameter.type.isArray())
                    core::throwDiagnostic(parameter.location, "arrays are mutable by default; parameter '->let' is only valid for map parameters");
                if (!parameter.type.isMap())
                    core::throwDiagnostic(parameter.location, "parameter property '->let' requires a map parameter");
                parameter.isCollectionLet = true;
            }
            while (match(TokenKind::Star))
                ++parameter.type.pointerDepth;
        };

        if (match(TokenKind::Ellipsis))
        {
            ast::Parameter parameter;
            parameter.isVariadic = true;
            parameter.location = previous().location;

            if (match(TokenKind::LParen))
            {
                const auto &name = (match(TokenKind::KwSelf) ? previous() : expect(TokenKind::Identifier, "expected parameter name"));
                parameter.location = name.location;
                parameter.name = name.lexeme;

                if (check(TokenKind::LBracket))
                    core::throwDiagnostic(current().location, "parameter arrays require a fixed-size type, for example name: char[32]");

                if (match(TokenKind::Question))
                {
                    parseAnyParameterSuffix(parameter);
                }
                else
                {
                    (void)expect(TokenKind::Colon, "expected ':' or '?' in variadic parameter declaration");
                    parameter.type = parseType();
                    if (match(TokenKind::Arrow))
                    {
                        (void)expect(TokenKind::KwLet, "expected let after '->' in parameter properties");
                        if (parameter.type.isArray())
                            core::throwDiagnostic(parameter.location, "arrays are mutable by default; parameter '->let' is only valid for map parameters");
                        if (!parameter.type.isMap())
                            core::throwDiagnostic(parameter.location, "parameter property '->let' requires a map parameter");
                        parameter.isCollectionLet = true;
                    }
                    while (match(TokenKind::Star))
                        ++parameter.type.pointerDepth;
                }

                (void)expect(TokenKind::RParen, "expected ')' after variadic parameter declaration");
            }
            else
            {
                parameter.type = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            }

            return parameter;
        }

        const auto &name = (match(TokenKind::KwSelf) ? previous() : expect(TokenKind::Identifier, "expected parameter name"));

        ast::Parameter parameter;
        parameter.location = name.location;
        parameter.name = name.lexeme;

        bool hasArraySuffix = false;
        if (match(TokenKind::LBracket))
        {
            hasArraySuffix = true;
            (void)expect(TokenKind::RBracket, "expected ']' after array parameter name");
        }

        if (match(TokenKind::Question))
        {
            parseAnyParameterSuffix(parameter);
            return parameter;
        }

        (void)expect(TokenKind::Colon, "expected ':' after parameter name");

        if (match(TokenKind::Ellipsis))
        {
            parameter.isVariadic = true;
            parameter.type = core::TypeRef{core::BuiltinTypeKind::Unknown, ""};
            return parameter;
        }

        parameter.type = parseType();
        if (parameter.type.isArray())
            core::throwDiagnostic(parameter.location, "parameter array types must place [] after the parameter name");
        if (hasArraySuffix)
        {
            core::TypeRef arrayType{};
            arrayType.kind = core::BuiltinTypeKind::Array;
            arrayType.elementKind = parameter.type.kind;
            arrayType.elementName = parameter.type.name;
            arrayType.elementType = std::make_shared<core::TypeRef>(parameter.type);
            arrayType.hasArraySize = false;
            parameter.type = arrayType;
        }

        if (match(TokenKind::Arrow))
        {
            (void)expect(TokenKind::KwLet, "expected let after '->' in parameter properties");
            if (parameter.type.isArray())
                core::throwDiagnostic(parameter.location, "arrays are mutable by default; parameter '->let' is only valid for map parameters");
            if (!parameter.type.isMap())
                core::throwDiagnostic(parameter.location, "parameter property '->let' requires a map parameter");
            parameter.isCollectionLet = true;
        }

        while (match(TokenKind::Star))
            ++parameter.type.pointerDepth;

        return parameter;
    }

    // Function: Parser::parseClassFields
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
    std::vector<ast::FieldDecl> Parser::parseClassFields(bool isPrivate, bool isMutable, std::vector<ast::Annotation> annotations)
    {
        std::vector<ast::FieldDecl> fields;
        while (true)
        {
            ast::FieldDecl field;
            const auto &name = expect(TokenKind::Identifier, "expected field name");
            (void)expect(TokenKind::Colon, "expected : after field name");
            field.location = name.location;
            field.isPrivate = isPrivate;
            field.isMutable = isMutable;
            field.name = name.lexeme;
            field.annotations = annotations;
            for (const auto &property : field.annotations)
            {
                if (property.name == "const")
                    field.isMutable = false;
            }
            field.type = parseType();
            if (field.type.isArray() && field.type.collectionLet)
                core::throwDiagnostic(field.location, "array fields inside structs must not use '->let'; arrays are mutable by default and still require a fixed size");
            if (match(TokenKind::Arrow))
            {
                auto __tmpInit = parseDeclarationInitializer(field.type);
                if (dynamic_cast<ast::NullLiteralExpr *>(__tmpInit.get()) == nullptr)
                    field.initializer = __tmpInit.release();
            }
            fields.push_back(field);
            if (!match(TokenKind::Comma))
                break;
        }
        (void)expect(TokenKind::Semicolon, "expected ; after field");
        return fields;
    }

    // Function: Parser::parseGroupField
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
    ast::FieldDecl Parser::parseGroupField()
    {
        ast::FieldDecl field;
        const auto &name = expect(TokenKind::Identifier, "expected field name");
        (void)expect(TokenKind::Colon, "expected ':' after field name");
        field.location = name.location;
        field.isPrivate = false;
        field.isMutable = true;
        field.name = name.lexeme;
        field.type = parseType();
        return field;
    }

    // Function: Parser::parseClassMethod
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
    ast::MemberFunctionDecl Parser::parseClassMethod(bool isPrivate, std::vector<ast::Annotation> annotations)
    {
        ast::MemberFunctionDecl method;
        method.isPrivate = isPrivate;
        method.annotations = std::move(annotations);
        for (const auto &ann : method.annotations)
            // Function: validateNonGlobalFunctionAnnotation
            // Area: frontend parsing and source loading.
            // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
            // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
            // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
            // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
            // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
            // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
            // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
            // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
            // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
            // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
            // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
            validateNonGlobalFunctionAnnotation(ann);
        method.location = previous().location;
        method.name = expect(TokenKind::Identifier, "expected method name").lexeme;
        (void)expect(TokenKind::LParen, "expected ( after method name");
        if (!check(TokenKind::RParen))
        {
            method.parameters = parseParameterList();
        }
        (void)expect(TokenKind::RParen, "expected ) after parameter list");

        bool hasSelfParameter = false;
        std::vector<ast::Parameter> explicitParameters;
        explicitParameters.reserve(method.parameters.size());
        for (auto &parameter : method.parameters)
        {
            if (parameter.name == "self" || parameter.name == "this")
            {
                if (hasSelfParameter)
                    core::throwDiagnostic(parameter.location, "methods can only declare one self parameter");
                hasSelfParameter = true;
                continue;
            }
            explicitParameters.push_back(std::move(parameter));
        }
        method.parameters = std::move(explicitParameters);
        method.isStatic = !hasSelfParameter;

        if (!match(TokenKind::Colon))
            // Function: core::throwDiagnostic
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
            core::throwDiagnostic(current().location, "expected ':' before return type");
        method.returnType = parseType();
        method.returnsSelf = method.returnType.kind == core::BuiltinTypeKind::Class && method.returnType.name == "self";
        for (const auto &ann : method.annotations)
        {
            if (ann.name == "Namespace")
                core::throwDiagnostic(ann.location, "invalid namespace attribute syntax");
        }
        ++functionDepth_;
        method.body = parseBlock();
        --functionDepth_;
        return method;
    }

    // Function: Parser::parseClassExternMember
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
    void Parser::parseClassExternMember(ast::ClassDecl &decl, bool isPrivate)
    {
        const auto location = previous().location;

        std::string abiName = "rail";
        if (check(TokenKind::StringLiteral))
        {
            abiName = advance().lexeme;
        }
        else if (check(TokenKind::LParen))
        {
            core::throwDiagnostic(current().location,
                                  "invalid extern ABI syntax; hint: use extern \"C\"");
        }
        if (abiName == "C")
            abiName = "c";

        if (match(TokenKind::Colon))
        {
            ast::FieldDecl field;
            field.location = location;
            field.isPrivate = isPrivate;
            field.isMutable = true;
            field.isExtern = true;
            field.abi = abiName;
            field.type = parseType();

            bool sawCollectionLet = false;
            if (match(TokenKind::Arrow))
            {
                (void)expect(TokenKind::KwLet, "expected let after '->' in extern field declaration");
                if (field.type.isArray())
                    core::throwDiagnostic(current().location, "arrays are mutable by default; extern array fields must not use '->let'");
                if (!field.type.isMap())
                    core::throwDiagnostic(current().location, "extern field property '->let' requires a map type");
                sawCollectionLet = true;
            }

            field.name = expect(TokenKind::Identifier, "expected extern field name").lexeme;

            if (!sawCollectionLet && match(TokenKind::Arrow))
            {
                (void)expect(TokenKind::KwLet, "expected let after '->' in extern field declaration");
                if (field.type.isArray())
                    core::throwDiagnostic(current().location, "arrays are mutable by default; extern array fields must not use '->let'");
                if (!field.type.isMap())
                    core::throwDiagnostic(current().location, "extern field property '->let' requires a map type");
                sawCollectionLet = true;
            }

            field.isMutable = field.type.isMap() ? sawCollectionLet : true;
            (void)expect(TokenKind::Semicolon, "expected ';' after extern field declaration");
            decl.fields.push_back(std::move(field));
            return;
        }

        ast::MemberFunctionDecl method;
        method.location = location;
        method.isPrivate = isPrivate;
        method.isExtern = true;
        method.abi = abiName;
        method.name = expect(TokenKind::Identifier, "expected extern method name").lexeme;
        (void)expect(TokenKind::LParen, "expected '(' after extern method name");
        if (!check(TokenKind::RParen))
            method.parameters = parseParameterList();
        (void)expect(TokenKind::RParen, "expected ')' after parameter list");
        if (!match(TokenKind::Colon))
            // Function: core::throwDiagnostic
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
            core::throwDiagnostic(current().location, "expected ':' before return type");
        method.returnType = parseType();
        (void)expect(TokenKind::Semicolon, "expected ';' after extern method declaration");
        decl.methods.push_back(std::move(method));
    }

    // Function: Parser::parseLogicalTypeMethod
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
    ast::MemberFunctionDecl Parser::parseLogicalTypeMethod(bool isPrivate, std::vector<ast::Annotation> annotations)
    {
        ast::MemberFunctionDecl method;
        method.isPrivate = isPrivate;
        method.annotations = std::move(annotations);
        for (const auto &ann : method.annotations)
            // Function: validateNonGlobalFunctionAnnotation
            // Area: frontend parsing and source loading.
            // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
            // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
            // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
            // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
            // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
            // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
            // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
            // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
            // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
            // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
            // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
            validateNonGlobalFunctionAnnotation(ann);
        method.location = current().location;
        method.name = expect(TokenKind::Identifier, "expected method name").lexeme;

        if (match(TokenKind::LParen))
        {
            if (!check(TokenKind::RParen))
                method.parameters = parseParameterList();
            (void)expect(TokenKind::RParen, "expected ')' after parameter list");
        }
        else
        {
            core::throwDiagnostic(current().location, "expected '(' after method name");
        }

        bool hasSelfParameter = false;
        std::vector<ast::Parameter> explicitParameters;
        explicitParameters.reserve(method.parameters.size());
        for (auto &parameter : method.parameters)
        {
            if (parameter.name == "self" || parameter.name == "this")
            {
                if (hasSelfParameter)
                    core::throwDiagnostic(parameter.location, "methods can only declare one self parameter");
                hasSelfParameter = true;
                continue;
            }
            explicitParameters.push_back(std::move(parameter));
        }
        method.parameters = std::move(explicitParameters);
        method.isStatic = !hasSelfParameter;

        (void)expect(TokenKind::Colon, "expected ':' before return type");
        method.returnType = parseType();
        method.returnsSelf = method.returnType.kind == core::BuiltinTypeKind::Class && method.returnType.name == "self";
        ++functionDepth_;
        method.body = parseBlock();
        --functionDepth_;
        return method;
    }

    // Function: Parser::looksLikeLogicalMemberMethodDecl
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
    bool Parser::looksLikeLogicalMemberMethodDecl() const noexcept
    {
        if (!check(TokenKind::Identifier))
            return false;
        if ((index_ + 1) >= tokens_.size())
            return false;
        return tokens_[index_ + 1].kind == TokenKind::LParen;
    }

}
