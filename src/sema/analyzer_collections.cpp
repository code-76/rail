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
 *   Semantic analyzer implementation partition.
 */

#include "rail/sema/analyzer.hpp"
#include "analyzer_detail.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"

namespace rail::sema
{

using namespace detail;

namespace
{
    // Function: parseAnnotationAliasType
    // Area: semantic analysis and symbol resolution.
    // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
    // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
    // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
    // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
    // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
    // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
    // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
    // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
    // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
    // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
    [[nodiscard]] core::TypeRef parseAnnotationAliasType(const std::string &encoded)
    {
        auto trim = [](std::string value) -> std::string
        {
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                value.erase(value.begin());
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
                value.pop_back();
            return value;
        };

        std::function<core::TypeRef(std::string)> parseOne = [&](std::string text) -> core::TypeRef
        {
            text = trim(std::move(text));
            core::TypeRef out{};
            while (!text.empty() && text.back() == '*')
            {
                ++out.pointerDepth;
                text.pop_back();
                text = trim(std::move(text));
            }

            if (!text.empty() && text.back() == ']')
            {
                const auto open = text.rfind('[');
                if (open != std::string::npos)
                {
                    std::string sizeText = text.substr(open + 1, text.size() - open - 2);
                    std::string elemText = text.substr(0, open);
                    auto elem = parseOne(elemText);
                    out.kind = core::BuiltinTypeKind::Array;
                    out.elementType = std::make_shared<core::TypeRef>(elem);
                    out.elementKind = elem.kind;
                    out.elementName = elem.name;
                    if (!sizeText.empty())
                    {
                        out.hasArraySize = true;
                        out.arraySize = static_cast<std::size_t>(std::stoull(sizeText));
                    }
                    return out;
                }
            }

            auto builtin = core::parseBuiltinType(text);
            if (builtin.kind != core::BuiltinTypeKind::Unknown)
            {
                out.kind = builtin.kind;
                out.name = builtin.name;
                return out;
            }

            out.kind = core::BuiltinTypeKind::Class;
            out.name = text;
            return out;
        };

        return parseOne(encoded);
    }

    [[nodiscard]] std::string trimEncodedTypeLikeText(std::string value)
    {
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
            value.erase(value.begin());
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
            value.pop_back();
        return value;
    }

    void splitTopLevelTypeArguments(const std::string &text, std::vector<std::string> &out)
    {
        int angleDepth = 0;
        int bracketDepth = 0;
        int parenDepth = 0;
        std::size_t start = 0;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            const char ch = text[i];
            if (ch == '<')
            {
                ++angleDepth;
                continue;
            }
            if (ch == '>')
            {
                if (angleDepth > 0)
                    --angleDepth;
                continue;
            }
            if (ch == '[')
            {
                ++bracketDepth;
                continue;
            }
            if (ch == ']')
            {
                if (bracketDepth > 0)
                    --bracketDepth;
                continue;
            }
            if (ch == '(')
            {
                ++parenDepth;
                continue;
            }
            if (ch == ')')
            {
                if (parenDepth > 0)
                    --parenDepth;
                continue;
            }
            if (angleDepth == 0 && bracketDepth == 0 && parenDepth == 0 && ch == ',')
            {
                out.push_back(trimEncodedTypeLikeText(text.substr(start, i - start)));
                start = i + 1;
            }
        }
        out.push_back(trimEncodedTypeLikeText(text.substr(start)));
    }

    [[nodiscard]] std::optional<core::TypeRef> parseEncodedTypeLikeText(std::string text)
    {
        text = trimEncodedTypeLikeText(std::move(text));
        if (text.empty())
            return std::nullopt;

        core::TypeRef out{};
        while (!text.empty() && text.back() == '*')
        {
            ++out.pointerDepth;
            text.pop_back();
            text = trimEncodedTypeLikeText(std::move(text));
        }

        if (auto builtin = core::parseBuiltinType(text); builtin.kind != core::BuiltinTypeKind::Unknown)
        {
            builtin.pointerDepth += out.pointerDepth;
            return builtin;
        }

        if (!text.empty() && text.back() == '>')
        {
            int angleDepth = 0;
            int bracketDepth = 0;
            int parenDepth = 0;
            std::size_t genericStart = std::string::npos;
            for (std::size_t i = 0; i < text.size(); ++i)
            {
                const char ch = text[i];
                if (ch == '<')
                {
                    if (angleDepth == 0 && bracketDepth == 0 && parenDepth == 0 && genericStart == std::string::npos)
                        genericStart = i;
                    ++angleDepth;
                    continue;
                }
                if (ch == '>')
                {
                    if (angleDepth > 0)
                        --angleDepth;
                    continue;
                }
                if (ch == '[')
                {
                    ++bracketDepth;
                    continue;
                }
                if (ch == ']')
                {
                    if (bracketDepth > 0)
                        --bracketDepth;
                    continue;
                }
                if (ch == '(')
                {
                    ++parenDepth;
                    continue;
                }
                if (ch == ')')
                {
                    if (parenDepth > 0)
                        --parenDepth;
                    continue;
                }
            }

            if (genericStart != std::string::npos && angleDepth == 0 && bracketDepth == 0 && parenDepth == 0)
            {
                const std::string family = trimEncodedTypeLikeText(text.substr(0, genericStart));
                const std::string argumentsText = text.substr(genericStart + 1, text.size() - genericStart - 2);
                if (!family.empty())
                {
                    core::TypeRef classType{core::BuiltinTypeKind::Class, family};
                    classType.pointerDepth = out.pointerDepth;
                    std::vector<std::string> parts;
                    splitTopLevelTypeArguments(argumentsText, parts);
                    for (const auto &part : parts)
                    {
                        if (part.empty())
                            return std::nullopt;
                        auto parsedPart = parseEncodedTypeLikeText(part);
                        if (!parsedPart.has_value())
                            return std::nullopt;
                        classType.genericArguments.push_back(*parsedPart);
                    }
                    if (!classType.genericArguments.empty())
                        classType.name = concretizeClassTypeName(classType);
                    return classType;
                }
            }
        }

        out.kind = core::BuiltinTypeKind::Class;
        out.name = text;
        return out;
    }
}


    // Function: Analyzer::collectTypeTemplates
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectTypeTemplates(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            auto *typeTemplate = dynamic_cast<ast::TypeTemplateDecl *>(decl.get());
            if (typeTemplate == nullptr)
                continue;

            if (typeTemplate->isPrivate)
            {
                const std::string privateKey = typeTemplate->location.file + "::" + typeTemplate->name;
                if (privateTypeTemplates_.contains(privateKey))
                    core::throwDiagnostic(typeTemplate->location, "duplicate private type template declaration in same file: " + typeTemplate->name);
                privateTypeTemplates_.emplace(privateKey, TypeTemplateSymbol{typeTemplate->name, typeTemplate, true, typeTemplate->location.file});
                continue;
            }

            if (typeTemplates_.contains(typeTemplate->name))
                core::throwDiagnostic(typeTemplate->location, "duplicate type template declaration: " + typeTemplate->name);
            typeTemplates_.emplace(typeTemplate->name, TypeTemplateSymbol{typeTemplate->name, typeTemplate, false, typeTemplate->location.file});
        }
    }

    // Function: Analyzer::instantiateTypeTemplates
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::instantiateTypeTemplates(ast::Program &program)
    {
        std::unordered_set<std::string> emitted;
        std::unordered_set<std::string> active;
        std::vector<std::unique_ptr<ast::Decl>> generated;

        TemplateInstantiationState templateState;
        seedTemplateStateFromProgram(program, templateState);
        std::unordered_set<std::string> generatedClassNames;

        auto lookupTemplate = [&](const std::string &name, const std::string &file) -> const ast::TypeTemplateDecl *
        {
            const core::SourceLocation lookupLocation{file, 1, 1};
            const std::string familyName = canonicalClassFamilyName(name);

            auto templateLeaf = [](const std::string &qualified) -> std::string
            {
                const auto split = findLastTopLevelNamespaceSeparator(qualified);
                const std::string leaf = split == std::string::npos ? qualified : qualified.substr(split + 2);
                const auto generic = leaf.find('<');
                return generic == std::string::npos ? leaf : leaf.substr(0, generic);
            };

            auto probeOne = [&](const std::string &candidate) -> const ast::TypeTemplateDecl *
            {
                if (candidate.empty())
                    return nullptr;
                if (const auto it = typeTemplates_.find(candidate); it != typeTemplates_.end())
                    return it->second.decl;
                const std::string privateKey = file + "::" + candidate;
                if (const auto it = privateTypeTemplates_.find(privateKey); it != privateTypeTemplates_.end())
                    return it->second.decl;
                for (const auto &[storedKey, symbol] : privateTypeTemplates_)
                {
                    (void)storedKey;
                    if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, lookupLocation))
                        return symbol.decl;
                }
                return nullptr;
            };

            auto probeSameFileLeaf = [&](const std::string &leaf) -> const ast::TypeTemplateDecl *
            {
                if (leaf.empty() || hasTopLevelNamespaceSeparator(leaf))
                    return nullptr;

                const ast::TypeTemplateDecl *resolved = nullptr;
                for (const auto &[storedKey, symbol] : privateTypeTemplates_)
                {
                    (void)storedKey;
                    if (symbol.sourceFile != file)
                        continue;
                    if (templateLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, lookupLocation))
                        continue;
                    if (resolved != nullptr && resolved != symbol.decl)
                        core::throwDiagnostic(lookupLocation, "ambiguous template type in file: " + leaf);
                    resolved = symbol.decl;
                }
                for (const auto &[storedKey, symbol] : typeTemplates_)
                {
                    (void)storedKey;
                    if (symbol.sourceFile != file)
                        continue;
                    if (templateLeaf(symbol.name) != leaf)
                        continue;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, lookupLocation))
                        continue;
                    if (resolved != nullptr && resolved != symbol.decl)
                        core::throwDiagnostic(lookupLocation, "ambiguous template type in file: " + leaf);
                    resolved = symbol.decl;
                }
                return resolved;
            };

            if (const auto *direct = probeOne(name))
                return direct;
            if (familyName != name)
            {
                if (const auto *directFamily = probeOne(familyName))
                    return directFamily;
            }

            const auto split = findLastTopLevelNamespaceSeparator(familyName);
            if (split != std::string::npos)
            {
                const std::string leaf = familyName.substr(split + 2);
                if (const auto *nested = probeOne(familyName + "::" + leaf))
                    return nested;
            }
            else
            {
                if (const auto *sameFile = probeSameFileLeaf(familyName))
                    return sameFile;
                if (const auto resolved = resolveUsingClassName(familyName, lookupLocation); resolved)
                {
                    if (const auto *qualified = probeOne(*resolved))
                        return qualified;
                    const auto resolvedSplit = findLastTopLevelNamespaceSeparator(*resolved);
                    if (resolvedSplit != std::string::npos)
                    {
                        const std::string leaf = resolved->substr(resolvedSplit + 2);
                        if (const auto *nested = probeOne(*resolved + "::" + leaf))
                            return nested;
                    }
                }
            }

            return nullptr;
        };

        std::function<void(core::TypeRef &, const core::SourceLocation &, const std::string &)> instantiateTypeRef;
        std::function<void(ast::Expr *, const std::string &)> visitExprNode;
        std::function<void(std::unique_ptr<ast::Expr> &, const std::string &)> visitExpr;
        std::function<void(std::unique_ptr<ast::Stmt> &, const std::string &)> visitStmt;
        std::function<void(std::unique_ptr<ast::BlockStmt> &, const std::string &)> visitBlock;

        visitBlock = [&](std::unique_ptr<ast::BlockStmt> &block, const std::string &file)
        {
            if (!block)
                return;
            for (auto &stmt : block->statements)
                visitStmt(stmt, file);
        };

        visitExprNode = [&](ast::Expr *expr, const std::string &file)
        {
            if (expr == nullptr)
                return;
            if (auto *cast = dynamic_cast<ast::CastExpr *>(expr))
            {
                instantiateTypeRef(cast->targetType, cast->location, file);
                visitExprNode(cast->operand.get(), file);
                return;
            }
            if (auto *array = dynamic_cast<ast::ArrayLiteralExpr *>(expr))
            {
                for (auto &element : array->elements)
                    visitExprNode(element.get(), file);
                return;
            }
            if (auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(expr))
            {
                visitExprNode(entry->key.get(), file);
                if (entry->value)
                    visitExprNode(entry->value.get(), file);
                return;
            }
            if (auto *map = dynamic_cast<ast::MapLiteralExpr *>(expr))
            {
                for (auto &entry : map->entries)
                {
                    visitExprNode(entry->key.get(), file);
                    if (entry->value)
                        visitExprNode(entry->value.get(), file);
                }
                return;
            }
            if (auto *interpolated = dynamic_cast<ast::InterpolatedStringExpr *>(expr))
            {
                for (auto &item : interpolated->expressions)
                    visitExprNode(item.get(), file);
                return;
            }
            if (auto *unary = dynamic_cast<ast::UnaryExpr *>(expr))
            {
                visitExprNode(unary->operand.get(), file);
                return;
            }
            if (auto *binary = dynamic_cast<ast::BinaryExpr *>(expr))
            {
                visitExprNode(binary->left.get(), file);
                visitExprNode(binary->right.get(), file);
                return;
            }
            if (auto *ternary = dynamic_cast<ast::TernaryExpr *>(expr))
            {
                visitExprNode(ternary->condition.get(), file);
                visitExprNode(ternary->thenExpr.get(), file);
                visitExprNode(ternary->elseExpr.get(), file);
                return;
            }
            if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(expr))
            {
                visitExprNode(ifExpr->condition.get(), file);
                visitExprNode(ifExpr->thenExpr.get(), file);
                if (ifExpr->elseExpr)
                    visitExprNode(ifExpr->elseExpr.get(), file);
                return;
            }
            if (auto *call = dynamic_cast<ast::CallExpr *>(expr))
            {
                for (auto &arg : call->templateArguments)
                    instantiateTypeRef(arg, call->location, file);

                if (const auto split = findLastTopLevelNamespaceSeparator(call->callee); split != std::string::npos)
                {
                    const std::string owner = call->callee.substr(0, split);
                    if (!owner.empty() && owner.find('<') != std::string::npos)
                    {
                        if (auto ownerType = parseEncodedTypeLikeText(owner); ownerType.has_value())
                            instantiateTypeRef(*ownerType, call->location, file);
                    }
                }

                for (auto &arg : call->arguments)
                    visitExprNode(arg.get(), file);
                return;
            }
            if (auto *index = dynamic_cast<ast::IndexExpr *>(expr))
            {
                visitExprNode(index->object.get(), file);
                visitExprNode(index->index.get(), file);
                return;
            }
            if (auto *sizeExpr = dynamic_cast<ast::SizeExpr *>(expr))
            {
                visitExprNode(sizeExpr->object.get(), file);
                return;
            }
            if (auto *push = dynamic_cast<ast::ArrayPushExpr *>(expr))
            {
                visitExprNode(push->array.get(), file);
                visitExprNode(push->value.get(), file);
                if (push->index)
                    visitExprNode(push->index.get(), file);
                return;
            }
            if (auto *insert = dynamic_cast<ast::ArrayInsertExpr *>(expr))
            {
                visitExprNode(insert->array.get(), file);
                visitExprNode(insert->index.get(), file);
                visitExprNode(insert->value.get(), file);
                return;
            }
            if (auto *setExpr = dynamic_cast<ast::ArraySetExpr *>(expr))
            {
                visitExprNode(setExpr->array.get(), file);
                visitExprNode(setExpr->index.get(), file);
                visitExprNode(setExpr->value.get(), file);
                return;
            }
            if (auto *remove = dynamic_cast<ast::ArrayRemoveExpr *>(expr))
            {
                visitExprNode(remove->array.get(), file);
                visitExprNode(remove->index.get(), file);
                return;
            }
            if (auto *pop = dynamic_cast<ast::ArrayPopExpr *>(expr))
            {
                visitExprNode(pop->array.get(), file);
                return;
            }
            if (auto *paren = dynamic_cast<ast::ParenExpr *>(expr))
            {
                visitExprNode(paren->operand.get(), file);
                return;
            }
            if (auto *variadicIndex = dynamic_cast<ast::VariadicIndexExpr *>(expr))
            {
                visitExprNode(variadicIndex->index.get(), file);
                return;
            }
            if (auto *member = dynamic_cast<ast::MemberExpr *>(expr))
            {
                visitExprNode(member->object.get(), file);
                return;
            }
            if (auto *method = dynamic_cast<ast::MethodCallExpr *>(expr))
            {
                visitExprNode(method->object.get(), file);
                for (auto &arg : method->arguments)
                    visitExprNode(arg.get(), file);
                return;
            }
            if (auto *builtin = dynamic_cast<ast::BuiltinDataExpr *>(expr))
            {
                if (builtin->typeArgument)
                    instantiateTypeRef(*builtin->typeArgument, builtin->location, file);
                for (auto &arg : builtin->arguments)
                    visitExprNode(arg.get(), file);
                return;
            }
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(expr))
            {
                instantiateTypeRef(ctor->targetType, ctor->location, file);
                for (auto &arg : ctor->arguments)
                    visitExprNode(arg.get(), file);
                return;
            }
            if (auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(expr))
            {
                instantiateTypeRef(objectInit->targetType, objectInit->location, file);
                for (auto &value : objectInit->fieldValues)
                    visitExprNode(value.get(), file);
                return;
            }
            if (auto *aggregate = dynamic_cast<ast::AggregateMemberInitExpr *>(expr))
            {
                instantiateTypeRef(aggregate->targetType, aggregate->location, file);
                visitExprNode(aggregate->object.get(), file);
                visitExprNode(aggregate->value.get(), file);
                return;
            }
        };

        visitExpr = [&](std::unique_ptr<ast::Expr> &expr, const std::string &file)
        {
            visitExprNode(expr.get(), file);
        };

        visitStmt = [&](std::unique_ptr<ast::Stmt> &stmt, const std::string &file)
        {
            if (!stmt)
                return;
            if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(stmt.get()))
            {
                instantiateTypeRef(variable->type, variable->location, file);
                if (variable->initializer)
                    visitExpr(variable->initializer, file);
                return;
            }
            if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(stmt.get()))
            {
                for (auto &item : group->statements)
                    visitStmt(item, file);
                return;
            }
            if (auto *localType = dynamic_cast<ast::LocalTypeDeclStmt *>(stmt.get()))
            {
                if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(localType->decl.get()))
                {
                    for (auto &field : tmpl->fields)
                    {
                        instantiateTypeRef(field.type, field.location, file);
                        if (field.initializer != nullptr)
                            visitExprNode(const_cast<ast::Expr *>(field.initializer), file);
                    }
                    for (auto &method : tmpl->methods)
                    {
                        instantiateTypeRef(method.returnType, method.location, file);
                        for (auto &param : method.parameters)
                            instantiateTypeRef(param.type, param.location, file);
                        if (method.body)
                            visitBlock(method.body, file);
                    }
                }
                return;
            }
            if (auto *assignment = dynamic_cast<ast::AssignmentStmt *>(stmt.get()))
            {
                visitExpr(assignment->value, file);
                return;
            }
            if (auto *deref = dynamic_cast<ast::DerefAssignmentStmt *>(stmt.get()))
            {
                visitExpr(deref->pointer, file);
                visitExpr(deref->value, file);
                return;
            }
            if (auto *ret = dynamic_cast<ast::ReturnStmt *>(stmt.get()))
            {
                if (ret->value)
                    visitExpr(ret->value, file);
                return;
            }
            if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(stmt.get()))
            {
                visitExpr(exprStmt->expr, file);
                return;
            }
            if (auto *block = dynamic_cast<ast::BlockStmt *>(stmt.get()))
            {
                for (auto &item : block->statements)
                    visitStmt(item, file);
                return;
            }
            if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(stmt.get()))
            {
                visitExpr(ifStmt->condition, file);
                visitBlock(ifStmt->thenBlock, file);
                if (ifStmt->elseBranch)
                    visitStmt(ifStmt->elseBranch, file);
                return;
            }
            if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(stmt.get()))
            {
                visitExpr(whileStmt->condition, file);
                visitBlock(whileStmt->body, file);
                return;
            }
            if (auto *doWhile = dynamic_cast<ast::DoWhileStmt *>(stmt.get()))
            {
                visitBlock(doWhile->body, file);
                visitExpr(doWhile->condition, file);
                return;
            }
            if (auto *forStmt = dynamic_cast<ast::ForStmt *>(stmt.get()))
            {
                if (forStmt->initializer)
                    visitStmt(forStmt->initializer, file);
                if (forStmt->condition)
                    visitExpr(forStmt->condition, file);
                if (forStmt->increment)
                    visitStmt(forStmt->increment, file);
                visitBlock(forStmt->body, file);
                return;
            }
            if (auto *switchStmt = dynamic_cast<ast::SwitchStmt *>(stmt.get()))
            {
                visitStmt(switchStmt->lowered, file);
                return;
            }
            if (auto *matchStmt = dynamic_cast<ast::MatchStmt *>(stmt.get()))
            {
                visitStmt(matchStmt->lowered, file);
                return;
            }
            if (auto *memberAssign = dynamic_cast<ast::MemberAssignmentStmt *>(stmt.get()))
            {
                visitExpr(memberAssign->object, file);
                visitExpr(memberAssign->value, file);
                return;
            }
            if (auto *asmStmt = dynamic_cast<ast::AsmStmt *>(stmt.get()))
            {
                for (auto &input : asmStmt->inputs)
                {
                    if (input.value)
                        visitExpr(input.value, file);
                }
                return;
            }
        };

        const auto materializeTypeTemplateSpecialization = [&](const ast::TypeTemplateDecl &tmpl,
                                                              const std::string &specializedName,
                                                              const std::unordered_map<std::string, core::TypeRef> &replacements)
        {
            auto klass = std::make_unique<ast::ClassDecl>();
            klass->location = tmpl.location;
            klass->name = specializedName;
            klass->isGroup = false;
            klass->isStatic = false;
            klass->isPrivate = tmpl.isPrivate;
            klass->requiresInitializer = tmpl.requiresInitializer;
            klass->noInlineInitializer = tmpl.noInlineInitializer;
            klass->annotations = tmpl.annotations;
            klass->indexField = tmpl.indexField;

            const std::unordered_set<std::string> templateParameterNames(tmpl.templateParameters.begin(), tmpl.templateParameters.end());

            const auto countOriginalTemplateUses = [&](const auto &self, const core::TypeRef &type) -> std::size_t
            {
                std::size_t count = 0;
                if (type.kind == core::BuiltinTypeKind::Class && templateParameterNames.contains(type.name))
                    ++count;
                if (type.elementType)
                    count += self(self, *type.elementType);
                if (type.keyType)
                    count += self(self, *type.keyType);
                if (type.valueType)
                    count += self(self, *type.valueType);
                for (const auto &arg : type.genericArguments)
                    count += self(self, arg);
                return count;
            };

            const auto originalMethodSpecificityPenalty = [&](const ast::MemberFunctionDecl &method) -> std::size_t
            {
                std::size_t penalty = 0;
                for (const auto &param : method.parameters)
                    penalty += countOriginalTemplateUses(countOriginalTemplateUses, param.type);
                return penalty;
            };

            const auto canonicalizeSpecializedMethodType = [&](core::TypeRef type) -> core::TypeRef
            {
                resolveUsingQualifiedType(type, tmpl.location.file);
                type = resolveAliasType(type, tmpl.location);
                type = lowerEnumType(type, tmpl.location);
                if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                    type.name = concretizeClassTypeName(type);
                return type;
            };

            std::unordered_map<std::string, std::size_t> specializedMethodIndexBySignature;
            std::unordered_map<std::string, std::size_t> specializedMethodPenaltyBySignature;
            std::unordered_map<std::string, std::string> specializedMethodRawKeyBySignature;

            for (const auto &field : tmpl.fields)
            {
                ast::FieldDecl cloned = field;
                cloned.type = cloneTypeWithTypeSubst(field.type, replacements);
                if (field.initializer != nullptr)
                    cloned.initializer = cloneExprWithTypeSubst(*field.initializer, replacements).release();
                instantiateTypeRef(cloned.type, cloned.location, tmpl.location.file);
                klass->fields.push_back(std::move(cloned));
            }
            for (const auto &method : tmpl.methods)
            {
                ast::MemberFunctionDecl cloned;
                cloned.name = method.name;
                cloned.location = method.location;
                cloned.isStatic = method.isStatic;
                cloned.isPrivate = method.isPrivate;
                cloned.isExtern = method.isExtern;
                cloned.abi = method.abi;
                cloned.annotations = method.annotations;
                cloned.returnType = cloneTypeWithTypeSubst(method.returnType, replacements);
                instantiateTypeRef(cloned.returnType, cloned.location, tmpl.location.file);
                for (const auto &param : method.parameters)
                {
                    auto clonedParam = param;
                    clonedParam.type = cloneTypeWithTypeSubst(param.type, replacements);
                    instantiateTypeRef(clonedParam.type, clonedParam.location, tmpl.location.file);
                    cloned.parameters.push_back(std::move(clonedParam));
                }
                if (method.body)
                {
                    cloned.body = cloneBlockWithTypeSubst(*method.body, replacements);
                    visitBlock(cloned.body, tmpl.location.file);
                }

                std::string specializedOverloadKey = cloned.name;
                specializedOverloadKey += "(";
                for (std::size_t i = 0; i < cloned.parameters.size(); ++i)
                {
                    if (i != 0)
                        specializedOverloadKey += ",";
                    if (cloned.parameters[i].isVariadic)
                    {
                        specializedOverloadKey += "...";
                        continue;
                    }
                    specializedOverloadKey += core::toString(canonicalizeSpecializedMethodType(cloned.parameters[i].type));
                }
                specializedOverloadKey += ")";

                const std::size_t specificityPenalty = originalMethodSpecificityPenalty(method);
                const std::string rawOverloadKey = functionOverloadKey(method.name, method.parameters);
                if (const auto existingIt = specializedMethodIndexBySignature.find(specializedOverloadKey);
                    existingIt != specializedMethodIndexBySignature.end())
                {
                    const auto previousPenalty = specializedMethodPenaltyBySignature.contains(specializedOverloadKey)
                                                     ? specializedMethodPenaltyBySignature.at(specializedOverloadKey)
                                                     : std::numeric_limits<std::size_t>::max();
                    const auto previousRawKey = specializedMethodRawKeyBySignature.contains(specializedOverloadKey)
                                                    ? specializedMethodRawKeyBySignature.at(specializedOverloadKey)
                                                    : std::string{};

                    if (specificityPenalty == previousPenalty && rawOverloadKey != previousRawKey)
                    {
                        core::throwDiagnostic(method.location,
                                              "specialized method overload collision after template substitution: " + specializedOverloadKey);
                    }
                    if (specificityPenalty < previousPenalty)
                    {
                        klass->methods[existingIt->second] = std::move(cloned);
                        specializedMethodPenaltyBySignature[specializedOverloadKey] = specificityPenalty;
                        specializedMethodRawKeyBySignature[specializedOverloadKey] = rawOverloadKey;
                    }
                    continue;
                }

                specializedMethodIndexBySignature[specializedOverloadKey] = klass->methods.size();
                specializedMethodPenaltyBySignature[specializedOverloadKey] = specificityPenalty;
                specializedMethodRawKeyBySignature[specializedOverloadKey] = rawOverloadKey;
                klass->methods.push_back(std::move(cloned));
            }
            generatedClassNames.insert(specializedName);
            generated.push_back(std::move(klass));
        };

        instantiateTypeRef = [&](core::TypeRef &type, const core::SourceLocation &location, const std::string &file)
        {
            resolveUsingQualifiedType(type, file);
            if (type.elementType)
            {
                auto elem = *type.elementType;
                instantiateTypeRef(elem, location, file);
                type.elementType = std::make_shared<core::TypeRef>(elem);
                type.elementKind = elem.kind;
                type.elementName = elem.name;
            }
            if (type.keyType)
            {
                auto key = *type.keyType;
                instantiateTypeRef(key, location, file);
                type.keyType = std::make_shared<core::TypeRef>(key);
            }
            if (type.valueType)
            {
                auto value = *type.valueType;
                instantiateTypeRef(value, location, file);
                type.valueType = std::make_shared<core::TypeRef>(value);
            }
            for (auto &arg : type.genericArguments)
                instantiateTypeRef(arg, location, file);

            if (currentProgram_ != nullptr)
                type = canonicalizeTemplateArgumentTypeForFile(type, *currentProgram_, file);

            if (currentProgram_ != nullptr)
                inheritTemplateArgumentVisibility(*currentProgram_, type, file);

            if (type.kind != core::BuiltinTypeKind::Class)
                return;

            const ast::TypeTemplateDecl *tmpl = lookupTemplate(type.name, file);
            if (tmpl == nullptr)
                return;
            if (tmpl->templateParameters.size() != type.genericArguments.size())
                core::throwDiagnostic(location, "wrong number of type arguments for '" + type.name + "'");

            std::string specializedName;
            if (tmpl->templateParameters.empty())
            {
                specializedName = tmpl->name;
            }
            else
            {
                specializedName = tmpl->name + "<";
                for (std::size_t i = 0; i < type.genericArguments.size(); ++i)
                {
                    if (i != 0)
                        specializedName += ", ";
                    specializedName += core::toString(type.genericArguments[i]);
                }
                specializedName += ">";
            }

            if (!emitted.contains(specializedName))
            {
                if (active.contains(specializedName))
                {
                    type.name = specializedName;
                    return;
                }
                active.insert(specializedName);

                std::unordered_map<std::string, core::TypeRef> replacements;
                for (std::size_t i = 0; i < tmpl->templateParameters.size(); ++i)
                    replacements.emplace(tmpl->templateParameters[i], type.genericArguments[i]);

                materializeTypeTemplateSpecialization(*tmpl, specializedName, replacements);

                emitted.insert(specializedName);
                active.erase(specializedName);
            }

            type.name = specializedName;
        };

        for (auto &decl : program.declarations)
        {
            if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get()))
            {
                instantiateTypeRef(global->type, global->location, global->location.file);
                if (global->initializer)
                    visitExpr(global->initializer, global->location.file);
            }
            else if (auto *function = dynamic_cast<ast::FunctionDecl *>(decl.get()))
            {
                instantiateTypeRef(function->returnType, function->location, function->location.file);
                for (auto &param : function->parameters)
                    instantiateTypeRef(param.type, param.location, function->location.file);
                if (function->body)
                    visitBlock(function->body, function->location.file);
            }
            else if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                for (auto &field : klass->fields)
                    instantiateTypeRef(field.type, field.location, klass->location.file);
                for (auto &method : klass->methods)
                {
                    instantiateTypeRef(method.returnType, method.location, klass->location.file);
                    for (auto &param : method.parameters)
                        instantiateTypeRef(param.type, param.location, klass->location.file);
                    if (method.body)
                        visitBlock(method.body, klass->location.file);
                }
            }
            else if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(decl.get()))
            {
                if (tmpl->templateParameters.empty())
                {
                    core::TypeRef selfType{core::BuiltinTypeKind::Class, tmpl->name};
                    instantiateTypeRef(selfType, tmpl->location, tmpl->location.file);
                }

                for (auto &field : tmpl->fields)
                    instantiateTypeRef(field.type, field.location, tmpl->location.file);
                for (auto &method : tmpl->methods)
                {
                    instantiateTypeRef(method.returnType, method.location, tmpl->location.file);
                    for (auto &param : method.parameters)
                        instantiateTypeRef(param.type, param.location, tmpl->location.file);
                    if (method.body)
                        visitBlock(method.body, tmpl->location.file);
                }
            }
            else if (auto *typeAlias = dynamic_cast<ast::TypeAliasDecl *>(decl.get()))
            {
                instantiateTypeRef(typeAlias->targetType, typeAlias->location, typeAlias->location.file);
            }
        }

        std::unordered_set<std::string> existingClassDecls;
        for (const auto &decl : program.declarations)
        {
            if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
                existingClassDecls.insert(klass->name);
        }
        for (const auto &decl : program.declarations)
        {
            const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(decl.get());
            if (tmpl == nullptr || !tmpl->templateParameters.empty())
                continue;
            if (existingClassDecls.contains(tmpl->name) || emitted.contains(tmpl->name))
                continue;
            active.insert(tmpl->name);
            materializeTypeTemplateSpecialization(*tmpl, tmpl->name, {});
            emitted.insert(tmpl->name);
            active.erase(tmpl->name);
        }

        while (!generated.empty())
        {
            auto fresh = std::move(generated);
            generated.clear();
            for (auto &decl : fresh)
                program.declarations.push_back(std::move(decl));
        }

        if (!generatedClassNames.empty())
        {
            for (auto &decl : program.declarations)
            {
                auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get());
                if (klass == nullptr || !generatedClassNames.contains(klass->name))
                    continue;
                for (auto &method : klass->methods)
                {
                    if (!method.body)
                        continue;
                    resolveTemplateCallsInBlock(method.body, program, templateState);
                }
            }

            while (!templateState.generatedDeclarations.empty())
            {
                auto fresh = std::move(templateState.generatedDeclarations);
                templateState.generatedDeclarations.clear();
                for (auto &decl : fresh)
                {
                    if (const auto *function = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                        templateState.templates.emplace(function->name, function);
                    program.declarations.push_back(std::move(decl));
                }
            }
        }
    }

    // Function: Analyzer::collectTypeAliases
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectTypeAliases(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            auto *typeAlias = dynamic_cast<ast::TypeAliasDecl *>(decl.get());
            if (typeAlias == nullptr)
                continue;

            if (typeAlias->isPrivate)
            {
                const std::string privateKey = typeAlias->location.file + "::" + typeAlias->name;
                if (privateTypeAliases_.contains(privateKey))
                    core::throwDiagnostic(typeAlias->location, "duplicate private type alias declaration in same file: " + typeAlias->name);
                privateTypeAliases_.emplace(privateKey, TypeAliasSymbol{typeAlias->name, typeAlias->targetType, true, typeAlias->location.file});
                continue;
            }

            if (typeAliases_.contains(typeAlias->name))
                core::throwDiagnostic(typeAlias->location, "duplicate type alias declaration: " + typeAlias->name);
            typeAliases_.emplace(typeAlias->name, TypeAliasSymbol{typeAlias->name, typeAlias->targetType, false, typeAlias->location.file});
        }
    }

    // Function: Analyzer::resolveTypeAliases
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::resolveTypeAliases(ast::Program &program)
    {
        auto resolveRef = [&](core::TypeRef &type, const core::SourceLocation &location)
        {
            type = resolveAliasType(type, location);
        };

        std::function<void(ast::Expr &)> visitExpr;
        std::function<void(ast::Stmt &)> visitStmt;
        std::function<void(ast::BlockStmt &)> visitBlock;

        visitExpr = [&](ast::Expr &expr)
        {
            if (auto *cast = dynamic_cast<ast::CastExpr *>(&expr))
            {
                resolveRef(cast->targetType, cast->location);
                if (cast->operand)
                    visitExpr(*cast->operand);
                return;
            }
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(&expr))
            {
                resolveRef(ctor->targetType, ctor->location);
                for (auto &arg : ctor->arguments)
                    visitExpr(*arg);
                return;
            }
            if (auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(&expr))
            {
                resolveRef(objectInit->targetType, objectInit->location);
                for (auto &value : objectInit->fieldValues)
                    visitExpr(*value);
                return;
            }
            if (auto *array = dynamic_cast<ast::ArrayLiteralExpr *>(&expr))
            {
                for (auto &item : array->elements)
                    visitExpr(*item);
                return;
            }
            if (auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(&expr))
            {
                visitExpr(*entry->key);
                if (entry->value)
                    visitExpr(*entry->value);
                return;
            }
            if (auto *map = dynamic_cast<ast::MapLiteralExpr *>(&expr))
            {
                for (auto &entry : map->entries)
                {
                    visitExpr(*entry->key);
                    if (entry->value)
                        visitExpr(*entry->value);
                }
                return;
            }
            if (auto *interp = dynamic_cast<ast::InterpolatedStringExpr *>(&expr))
            {
                for (auto &item : interp->expressions)
                    visitExpr(*item);
                return;
            }
            if (auto *paren = dynamic_cast<ast::ParenExpr *>(&expr))
            {
                visitExpr(*paren->operand);
                return;
            }
            if (auto *unary = dynamic_cast<ast::UnaryExpr *>(&expr))
            {
                visitExpr(*unary->operand);
                return;
            }
            if (auto *binary = dynamic_cast<ast::BinaryExpr *>(&expr))
            {
                visitExpr(*binary->left);
                visitExpr(*binary->right);
                return;
            }
            if (auto *ternary = dynamic_cast<ast::TernaryExpr *>(&expr))
            {
                visitExpr(*ternary->condition);
                visitExpr(*ternary->thenExpr);
                visitExpr(*ternary->elseExpr);
                return;
            }
            if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(&expr))
            {
                visitExpr(*ifExpr->condition);
                visitExpr(*ifExpr->thenExpr);
                if (ifExpr->elseExpr)
                    visitExpr(*ifExpr->elseExpr);
                return;
            }
            if (auto *call = dynamic_cast<ast::CallExpr *>(&expr))
            {
                for (auto &arg : call->templateArguments)
                    resolveRef(arg, call->location);
                for (auto &arg : call->arguments)
                    visitExpr(*arg);
                return;
            }
            if (auto *index = dynamic_cast<ast::IndexExpr *>(&expr))
            {
                visitExpr(*index->object);
                visitExpr(*index->index);
                return;
            }
            if (auto *sizeExpr = dynamic_cast<ast::SizeExpr *>(&expr))
            {
                visitExpr(*sizeExpr->object);
                return;
            }
            if (auto *push = dynamic_cast<ast::ArrayPushExpr *>(&expr))
            {
                visitExpr(*push->array);
                visitExpr(*push->value);
                if (push->index)
                    visitExpr(*push->index);
                return;
            }
            if (auto *insert = dynamic_cast<ast::ArrayInsertExpr *>(&expr))
            {
                visitExpr(*insert->array);
                visitExpr(*insert->index);
                visitExpr(*insert->value);
                return;
            }
            if (auto *setExpr = dynamic_cast<ast::ArraySetExpr *>(&expr))
            {
                visitExpr(*setExpr->array);
                visitExpr(*setExpr->index);
                visitExpr(*setExpr->value);
                return;
            }
            if (auto *remove = dynamic_cast<ast::ArrayRemoveExpr *>(&expr))
            {
                visitExpr(*remove->array);
                visitExpr(*remove->index);
                return;
            }
            if (auto *pop = dynamic_cast<ast::ArrayPopExpr *>(&expr))
            {
                visitExpr(*pop->array);
                return;
            }
            if (auto *member = dynamic_cast<ast::MemberExpr *>(&expr))
            {
                visitExpr(*member->object);
                return;
            }
            if (auto *method = dynamic_cast<ast::MethodCallExpr *>(&expr))
            {
                visitExpr(*method->object);
                for (auto &arg : method->arguments)
                    visitExpr(*arg);
                return;
            }
            if (auto *builtin = dynamic_cast<ast::BuiltinDataExpr *>(&expr))
            {
                for (auto &arg : builtin->arguments)
                    visitExpr(*arg);
                return;
            }
        };

        visitBlock = [&](ast::BlockStmt &block)
        {
            for (auto &stmt : block.statements)
                visitStmt(*stmt);
        };

        visitStmt = [&](ast::Stmt &stmt)
        {
            if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(&stmt))
            {
                resolveRef(variable->type, variable->location);
                if (variable->initializer)
                    visitExpr(*variable->initializer);
                return;
            }
            if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(&stmt))
            {
                for (auto &item : group->statements)
                    visitStmt(*item);
                return;
            }
            if (auto *localType = dynamic_cast<ast::LocalTypeDeclStmt *>(&stmt))
            {
                if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(localType->decl.get()))
                {
                    for (auto &field : tmpl->fields)
                        resolveRef(field.type, field.location);
                    for (auto &method : tmpl->methods)
                    {
                        resolveRef(method.returnType, method.location);
                        for (auto &param : method.parameters)
                            resolveRef(param.type, param.location);
                        if (method.body)
                            visitBlock(*method.body);
                    }
                }
                return;
            }
            if (auto *assignment = dynamic_cast<ast::AssignmentStmt *>(&stmt))
            {
                visitExpr(*assignment->value);
                return;
            }
            if (auto *memberAssignment = dynamic_cast<ast::MemberAssignmentStmt *>(&stmt))
            {
                visitExpr(*memberAssignment->object);
                visitExpr(*memberAssignment->value);
                return;
            }
            if (auto *deref = dynamic_cast<ast::DerefAssignmentStmt *>(&stmt))
            {
                visitExpr(*deref->pointer);
                visitExpr(*deref->value);
                return;
            }
            if (auto *ret = dynamic_cast<ast::ReturnStmt *>(&stmt))
            {
                if (ret->value)
                    visitExpr(*ret->value);
                return;
            }
            if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(&stmt))
            {
                visitExpr(*exprStmt->expr);
                return;
            }
            if (auto *block = dynamic_cast<ast::BlockStmt *>(&stmt))
            {
                visitBlock(*block);
                return;
            }
            if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(&stmt))
            {
                visitExpr(*ifStmt->condition);
                visitBlock(*ifStmt->thenBlock);
                if (ifStmt->elseBranch)
                    visitStmt(*ifStmt->elseBranch);
                return;
            }
            if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(&stmt))
            {
                visitExpr(*whileStmt->condition);
                visitBlock(*whileStmt->body);
                return;
            }
            if (auto *doWhile = dynamic_cast<ast::DoWhileStmt *>(&stmt))
            {
                visitBlock(*doWhile->body);
                visitExpr(*doWhile->condition);
                return;
            }
            if (auto *forStmt = dynamic_cast<ast::ForStmt *>(&stmt))
            {
                if (forStmt->initializer)
                    visitStmt(*forStmt->initializer);
                if (forStmt->condition)
                    visitExpr(*forStmt->condition);
                if (forStmt->increment)
                    visitStmt(*forStmt->increment);
                visitBlock(*forStmt->body);
                return;
            }
            if (auto *sw = dynamic_cast<ast::SwitchStmt *>(&stmt))
            {
                if (sw->lowered)
                    visitStmt(*sw->lowered);
                return;
            }
            if (auto *match = dynamic_cast<ast::MatchStmt *>(&stmt))
            {
                if (match->lowered)
                    visitStmt(*match->lowered);
                return;
            }
        };

        for (auto &decl : program.declarations)
        {
            if (auto *ext = dynamic_cast<ast::ExternDecl *>(decl.get()))
            {
                resolveRef(ext->returnType, ext->location);
                for (auto &param : ext->parameters)
                    resolveRef(param.type, param.location);
            }
            else if (auto *fn = dynamic_cast<ast::FunctionDecl *>(decl.get()))
            {
                resolveRef(fn->returnType, fn->location);
                for (auto &param : fn->parameters)
                    resolveRef(param.type, param.location);
                if (fn->body)
                    visitBlock(*fn->body);
            }
            else if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get()))
            {
                resolveRef(global->type, global->location);
                if (global->initializer)
                    visitExpr(*global->initializer);
            }
            else if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                for (auto &field : klass->fields)
                    resolveRef(field.type, field.location);
                for (auto &method : klass->methods)
                {
                    resolveRef(method.returnType, method.location);
                    for (auto &param : method.parameters)
                        resolveRef(param.type, param.location);
                    if (method.body)
                        visitBlock(*method.body);
                }
            }
            else if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(decl.get()))
            {
                for (auto &field : tmpl->fields)
                    resolveRef(field.type, field.location);
                for (auto &method : tmpl->methods)
                {
                    resolveRef(method.returnType, method.location);
                    for (auto &param : method.parameters)
                        resolveRef(param.type, param.location);
                    if (method.body)
                        visitBlock(*method.body);
                }
            }
            else if (auto *typeAlias = dynamic_cast<ast::TypeAliasDecl *>(decl.get()))
            {
                resolveRef(typeAlias->targetType, typeAlias->location);
            }
        }
    }

    // Function: Analyzer::collectClasses
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectClasses(ast::Program &program)
    {
        auto insertClassSymbol = [&](const std::string &name,
                                     bool isPrivate,
                                     const std::string &sourceFile,
                                     bool isStatic,
                                     bool isGroup,
                                     bool requiresInitializer,
                                     bool noInlineInitializer,
                                     const std::vector<ast::Annotation> &annotations,
                                     const std::string &indexField,
                                     const std::vector<ast::FieldDecl> &fields,
                                     const auto &methods,
                                     const core::SourceLocation &location)
        {
            ClassSymbol symbol;
            symbol.name = name;
            symbol.isPrivate = isPrivate;
            symbol.sourceFile = sourceFile;
            symbol.isStatic = isStatic;
            symbol.isGroup = isGroup;
            symbol.requiresInitializer = requiresInitializer;
            symbol.noInlineInitializer = noInlineInitializer;
            symbol.deprecated = hasAnnotation(annotations, "Deprecated");
            symbol.unsafe = hasAnnotation(annotations, "Unsafe");
            symbol.customWarning = annotationWarningMessage(annotations, enabledWarnings_);
            symbol.extraUseWarnings = classAnnotationUseWarnings(name, annotations, enabledWarnings_);
            symbol.annotations = &annotations;
            for (const auto &ann : annotations)
            {
                if (ann.name == "ImplicitAlias" && !ann.argument.empty())
                {
                    symbol.hasImplicitAlias = true;
                    symbol.implicitAliasType = parseAnnotationAliasType(ann.argument);
                    break;
                }
            }
            symbol.indexField = indexField;
            for (const auto &field : fields)
            {
                if (symbol.fields.contains(field.name))
                    core::throwDiagnostic(field.location, "duplicate field declaration: " + field.name);
                symbol.fields.emplace(field.name, field);
                symbol.fieldOrder.push_back(field);
            }
            for (const auto &method : methods)
                registerClassMethodSymbol(symbol, method, method.location);

            if (isPrivate)
            {
                const std::string privateKey = sourceFile + "::" + name;
                if (privateClasses_.contains(privateKey))
                    core::throwDiagnostic(location, "duplicate private type declaration in same file: " + name);
                privateClasses_.emplace(privateKey, std::move(symbol));
            }
            else
            {
                if (classes_.contains(name))
                    core::throwDiagnostic(location, "duplicate type declaration: " + name);
                classes_.emplace(name, std::move(symbol));
            }
        };

        for (auto &decl : program.declarations)
        {
            if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                insertClassSymbol(klass->name,
                                  klass->isPrivate,
                                  klass->location.file,
                                  klass->isStatic,
                                  klass->isGroup,
                                  klass->requiresInitializer,
                                  klass->noInlineInitializer,
                                  klass->annotations,
                                  klass->indexField,
                                  klass->fields,
                                  klass->methods,
                                  klass->location);
                continue;
            }
        }
    }

    // Function: Analyzer::collectEnums
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectEnums(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            auto *enumDecl = dynamic_cast<ast::EnumDecl *>(decl.get());
            if (enumDecl == nullptr)
                continue;
            EnumSymbol symbol;
            symbol.name = enumDecl->name;
            symbol.isPrivate = enumDecl->isPrivate;
            symbol.sourceFile = enumDecl->location.file;
            for (const auto &item : enumDecl->items)
            {
                if (symbol.items.contains(item.name))
                    core::throwDiagnostic(item.location, "duplicate enum item declaration: " + item.name);
                symbol.items.emplace(item.name, item.value);
            }
            if (enumDecl->isPrivate)
            {
                const std::string privateKey = enumDecl->location.file + "::" + enumDecl->name;
                if (privateEnums_.contains(privateKey))
                    core::throwDiagnostic(enumDecl->location, "duplicate private enum declaration in same file: " + enumDecl->name);
                privateEnums_.emplace(privateKey, std::move(symbol));
            }
            else
            {
                if (enums_.contains(enumDecl->name))
                    core::throwDiagnostic(enumDecl->location, "duplicate enum declaration: " + enumDecl->name);
                enums_.emplace(enumDecl->name, std::move(symbol));
            }
        }
    }

    // Function: Analyzer::collectFunctions
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectFunctions(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            if (auto *externDecl = dynamic_cast<ast::ExternDecl *>(decl.get()))
            {
                if (externDecl->abi != "c" && externDecl->abi != "rail")
                    core::throwDiagnostic(externDecl->location, "unsupported extern ABI: " + externDecl->abi);

                if (externDecl->isPrivate)
                {
                    const auto overloadKey = functionOverloadKey(externDecl->name, externDecl->parameters);
                    const std::string privateKey = externDecl->location.file + "::" + overloadKey;
                    if (privateFunctions_.contains(privateKey))
                        core::throwDiagnostic(externDecl->location, "duplicate private function declaration in same file: " + externDecl->name);
                    privateFunctions_.emplace(privateKey, FunctionSymbol{externDecl->name, externDecl->parameters, externDecl->returnType, true, true, externDecl->location.file, false, false, {}, {}, nullptr, overloadKey});
                    continue;
                }

                if (!externDecl->templateArguments.empty())
                    core::throwDiagnostic(externDecl->location,
                                          "template functions are not exportable across ABI boundaries; declare a public non-ABI Rail function for this boundary");
                if (externDecl->returnType.kind == core::BuiltinTypeKind::TypeQuery)
                    core::throwDiagnostic(externDecl->location, "#type(...) is only allowed in variable declarations");
                if (containsUnresolvedAny(externDecl->returnType))
                    core::throwDiagnostic(externDecl->location, exportConcreteTypeHint("extern function '" + externDecl->name + "' return type"));
                for (const auto &arg : externDecl->templateArguments)
                {
                    if (containsUnresolvedAny(arg))
                        core::throwDiagnostic(externDecl->location, exportConcreteTypeHint("extern template specialization '" + externDecl->name + "' template argument"));
                }
                for (const auto &param : externDecl->parameters)
                {
                    if (param.type.kind == core::BuiltinTypeKind::TypeQuery)
                        core::throwDiagnostic(param.location, "#type(...) is only allowed in variable declarations");
                    if (!param.isVariadic && containsUnresolvedAny(param.type))
                        core::throwDiagnostic(param.location, exportConcreteTypeHint("extern function '" + externDecl->name + "' parameter '" + param.name + "'"));
                }

                const auto overloadKey = functionOverloadKey(externDecl->name, externDecl->parameters);
                if (functions_.contains(overloadKey))
                    core::throwDiagnostic(externDecl->location, "duplicate function declaration: " + externDecl->name);
                functions_.emplace(overloadKey, FunctionSymbol{externDecl->name, externDecl->parameters, externDecl->returnType, true, false, externDecl->location.file, false, false, {}, {}, nullptr, overloadKey});
                continue;
            }
            if (auto *function = dynamic_cast<ast::FunctionDecl *>(decl.get()))
            {
                if (hasEntryAnnotation(function->annotations) && !function->templateParameters.empty())
                    core::throwDiagnostic(function->location, "@entry cannot be applied to template functions");
                if (function->isExport && !function->templateParameters.empty())
                    core::throwDiagnostic(function->location,
                                          "template functions are not exportable across ABI boundaries; export a non-template wrapper for this boundary");
                if (function->isExport && containsUnresolvedAny(function->returnType))
                    core::throwDiagnostic(function->location, exportConcreteTypeHint("export function '" + function->name + "' return type"));
                for (const auto &param : function->parameters)
                {
                    if (param.type.kind == core::BuiltinTypeKind::TypeQuery)
                        core::throwDiagnostic(param.location, "#type(...) is only allowed in variable declarations");
                    if (function->isExport && !param.isVariadic && containsUnresolvedAny(param.type))
                        core::throwDiagnostic(param.location, exportConcreteTypeHint("export function '" + function->name + "' parameter '" + param.name + "'"));
                }
                if (!function->templateParameters.empty())
                {
                    const auto overloadKey = functionOverloadKey(function->name, function->parameters);
                    auto hasDuplicateTemplate = [&](const auto &table, const std::string &key, bool sameFileOnly) -> bool
                    {
                        const auto [begin, end] = table.equal_range(key);
                        for (auto it = begin; it != end; ++it)
                        {
                            if (it->second == nullptr)
                                continue;
                            if (sameFileOnly && it->second->location.file != function->location.file)
                                continue;
                            if (functionOverloadKey(it->second->name, it->second->parameters) == overloadKey)
                                return true;
                        }
                        return false;
                    };

                    if (function->isPrivate)
                    {
                        const std::string privateTemplateKey = function->location.file + "::" + function->name;
                        if (hasDuplicateTemplate(privateFunctionTemplates_, privateTemplateKey, true))
                            core::throwDiagnostic(function->location, "duplicate function template declaration in same file: " + function->name);
                        privateFunctionTemplates_.emplace(privateTemplateKey, function);
                    }
                    else
                    {
                        if (hasDuplicateTemplate(functionTemplates_, function->name, false))
                            core::throwDiagnostic(function->location, "duplicate function template declaration: " + function->name);
                        functionTemplates_.emplace(function->name, function);
                    }
                    continue;
                }
                if (function->returnType.kind == core::BuiltinTypeKind::TypeQuery)
                    core::throwDiagnostic(function->location, "#type(...) is only allowed in variable declarations");
                if (function->name == "main" || hasEntryAnnotation(function->annotations))
                    validateMainSignature(*function);
                if (function->isPrivate)
                {
                    const auto overloadKey = functionOverloadKey(function->name, function->parameters);
                    const std::string privateKey = function->location.file + "::" + overloadKey;
                    if (privateFunctions_.contains(privateKey))
                        core::throwDiagnostic(function->location, "duplicate private function declaration in same file: " + function->name);
                    privateFunctions_.emplace(privateKey, FunctionSymbol{function->name, function->parameters, function->returnType, false, true, function->location.file, hasAnnotation(function->annotations, "Deprecated"), hasAnnotation(function->annotations, "Unsafe"), annotationWarningMessage(function->annotations, enabledWarnings_), annotationUseWarnings(function->name, function->annotations, enabledWarnings_), function, overloadKey});
                    continue;
                }
                const auto overloadKey = functionOverloadKey(function->name, function->parameters);
                if (functions_.contains(overloadKey))
                    core::throwDiagnostic(function->location, "duplicate function declaration: " + function->name);
                functions_.emplace(overloadKey, FunctionSymbol{function->name, function->parameters, function->returnType, false, false, function->location.file, hasAnnotation(function->annotations, "Deprecated"), hasAnnotation(function->annotations, "Unsafe"), annotationWarningMessage(function->annotations, enabledWarnings_), annotationUseWarnings(function->name, function->annotations, enabledWarnings_), function, overloadKey});
                continue;
            }
            if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                for (const auto &method : klass->methods)
                {
                    if (!method.isStatic)
                        continue;
                    const std::string name = klass->name + "::" + method.name;
                    if (method.returnType.kind == core::BuiltinTypeKind::TypeQuery)
                        core::throwDiagnostic(method.location, "#type(...) is only allowed in variable declarations");
                    for (const auto &param : method.parameters)
                    {
                        if (param.type.kind == core::BuiltinTypeKind::TypeQuery)
                            core::throwDiagnostic(param.location, "#type(...) is only allowed in variable declarations");
                    }
                    if (method.isPrivate)
                    {
                        const auto overloadKey = functionOverloadKey(name, method.parameters);
                        const std::string privateKey = method.location.file + "::" + overloadKey;
                        if (privateFunctions_.contains(privateKey))
                            core::throwDiagnostic(method.location, "duplicate private function declaration in same file: " + name);
                        privateFunctions_.emplace(privateKey, FunctionSymbol{name, method.parameters, method.returnType, method.isExtern, true, method.location.file, hasAnnotation(method.annotations, "Deprecated"), hasAnnotation(method.annotations, "Unsafe"), annotationWarningMessage(method.annotations, enabledWarnings_), annotationUseWarnings(name, method.annotations, enabledWarnings_), nullptr, overloadKey});
                        continue;
                    }
                    const auto overloadKey = functionOverloadKey(name, method.parameters);
                    if (functions_.contains(overloadKey))
                        core::throwDiagnostic(method.location, "duplicate function declaration: " + name);
                    functions_.emplace(overloadKey, FunctionSymbol{name, method.parameters, method.returnType, method.isExtern, false, method.location.file, hasAnnotation(method.annotations, "Deprecated"), hasAnnotation(method.annotations, "Unsafe"), annotationWarningMessage(method.annotations, enabledWarnings_), annotationUseWarnings(name, method.annotations, enabledWarnings_), nullptr, overloadKey});
                }
            }
        }
    }

    // Function: Analyzer::collectGlobalVariables
    // Area: semantic analysis and symbol resolution.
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
    void Analyzer::collectGlobalVariables(ast::Program &program)
    {
        for (auto &decl : program.declarations)
        {
            auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get());
            if (global == nullptr)
                continue;

            if (global->type.kind == core::BuiltinTypeKind::TypeQuery)
                global->type = resolveTypeQuery(global->type, global->location);
            global->type = resolveAliasType(global->type, global->location);
            global->type = lowerEnumType(global->type, global->location);
            validateKnownType(global->type, global->location);
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(global->initializer.get()))
            {
                if (ctor->targetType.kind == core::BuiltinTypeKind::TypeQuery)
                    ctor->targetType = global->type;
            }

            if (global->isExtern)
            {
                if (global->abi != "c" && global->abi != "rail")
                    core::throwDiagnostic(global->location, "unsupported extern ABI: " + global->abi);
                if (global->type.kind == core::BuiltinTypeKind::Unknown)
                    core::throwDiagnostic(global->location, "extern variable declaration requires an explicit type");
                if (global->initializer != nullptr)
                    core::throwDiagnostic(global->location, "extern variable declaration cannot have an initializer");
                declareVariable(VariableSymbol{global->name, global->type, global->isMutable, global->isPrivate, global->location.file}, global->location);
                continue;
            }

            if (global->type.kind == core::BuiltinTypeKind::Class)
            {
                const auto &klass = requireClass(global->type.name, global->location);
                if (klass.requiresInitializer)
                {
                    const auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(global->initializer.get());
                    const auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(global->initializer.get());
                    if ((ctor == nullptr || ctor->initializerMethod.empty()) && objectInit == nullptr)
                        core::throwDiagnostic(global->location, "struct '" + klass.name + "' requires an explicit initializer method or inline initializer");
                }
            }
            if (global->initializer)
            {
                if (dynamic_cast<ast::ConstructorCallExpr *>(global->initializer.get()) != nullptr)
                    core::throwDiagnostic(global->location, "constructor calls are not allowed in global initializers");
                if (auto *arrayLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(global->initializer.get()); arrayLiteral != nullptr && global->type.isArray())
                {
                    if (!arrayLiteral->elements.empty())
                    {
                        for (auto &element : arrayLiteral->elements)
                            (void)analyzeExpr(*element);
                        auto initializerType = analyzeExpr(*global->initializer);
                        auto expectedType = specializePlaceholderType(global->type, initializerType);
                        initializerType = specializePlaceholderType(initializerType, expectedType);
                        global->type = expectedType;
                        if (!isImplicitlyConvertibleInContext(initializerType, global->type, global->location))
                            core::throwDiagnostic(global->location, "cannot initialize global '" + global->name + "' of type " + core::toString(global->type) + " with value of type " + core::toString(initializerType));
                    }
                    if (global->type.hasArraySize && arrayLiteral->elements.size() > global->type.arraySize)
                        core::throwDiagnostic(global->location, "cannot initialize global '" + global->name + "' of type " + core::toString(global->type) + " with " + std::to_string(arrayLiteral->elements.size()) + " element(s)");
                    applyArrayLiteralExtent(global->type, arrayLiteral->elements.size());
                    global->initializer->inferredType = makeArrayType(global->type.arrayElementType(), arrayLiteral->elements.size(), global->type.hasArraySize);
                }
                else if (auto *mapLiteral = dynamic_cast<ast::MapLiteralExpr *>(global->initializer.get()); mapLiteral != nullptr && global->type.isMap())
                {
                    auto initializerType = analyzeExpr(*global->initializer);
                    auto expectedType = specializePlaceholderType(global->type, initializerType);
                    initializerType = specializePlaceholderType(initializerType, expectedType);
                    global->type = specializeUnknownType(expectedType, initializerType);
                    if (!isImplicitlyConvertibleInContext(initializerType, global->type, global->location))
                        core::throwDiagnostic(global->location, "cannot initialize global '" + global->name + "' of type " + core::toString(global->type) + " with value of type " + core::toString(initializerType));
                    global->initializer->inferredType = global->type;
                }
                else if (auto *groupLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(global->initializer.get()); groupLiteral != nullptr && global->type.kind == core::BuiltinTypeKind::Class)
                {
                    const auto &klass = requireClass(global->type.name, global->location);
                    if (!klass.isGroup)
                        core::throwDiagnostic(global->location, "brace initialization for type requires a struct");
                    if (groupLiteral->elements.size() != klass.fields.size())
                        core::throwDiagnostic(global->location, "struct '" + global->type.name + "' expects " + std::to_string(klass.fields.size()) + " initializer value(s)");
                    for (std::size_t i = 0; i < klass.fieldOrder.size(); ++i)
                    {
                        const auto &field = klass.fieldOrder[i];
                        const auto actual = analyzeExpr(*groupLiteral->elements[i]);
                        if (!isImplicitlyConvertibleInContext(actual, field.type, groupLiteral->elements[i]->location))
                            core::throwDiagnostic(groupLiteral->elements[i]->location, "struct field '" + field.name + "' expects " + core::toString(field.type) + ", got " + core::toString(actual));
                    }
                    global->initializer->inferredType = global->type;
                }
                else
                {
                    auto initializerType = analyzeExpr(*global->initializer);
                    auto expectedType = specializePlaceholderType(global->type, initializerType);
                    initializerType = specializePlaceholderType(initializerType, expectedType);
                    global->type = expectedType;
                    if (global->type.kind == core::BuiltinTypeKind::Unknown)
                    {
                        global->type = initializerType;
                    }
                    else
                    {
                        global->type = specializeUnknownType(global->type, initializerType);
                        if (!isImplicitlyConvertibleInContext(initializerType, global->type, global->location))
                        {
                            core::throwDiagnostic(global->location, "cannot initialize global '" + global->name + "' of type " + core::toString(global->type) + " with value of type " + core::toString(initializerType));
                        }
                    }
                }
            }
            else if (global->type.kind == core::BuiltinTypeKind::Unknown && !global->hasExplicitType)
            {
                core::throwDiagnostic(global->location, "global variable declaration without type requires an initializer");
            }
            else if (containsUnresolvedAny(global->type))
            {
                core::throwDiagnostic(global->location, "unresolved 'any' requires an initializer to infer a concrete type");
            }

            if (global->isExport && containsUnresolvedAny(global->type))
                core::throwDiagnostic(global->location, exportConcreteTypeHint("export variable '" + global->name + "'"));

            if (global->type.isArray())
            {
                // Explicitly typed arrays may be left uninitialized and start empty/null-backed.
            }

            declareVariable(VariableSymbol{global->name, global->type, global->isMutable, global->isPrivate, global->location.file}, global->location);
        }
    }

}
