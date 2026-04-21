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
#include <optional>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"


namespace
{
    // Struct: ParsedFormatString
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    struct ParsedFormatString
    {
        std::vector<std::string> segments;
        std::vector<std::string> placeholders;
    };

    // Function: parseFormatString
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
    [[nodiscard]] ParsedFormatString parseFormatString(const std::string &text)
    {
        ParsedFormatString parsed;
        std::string current;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '{')
            {
                current.push_back(text[i]);
                continue;
            }

            const auto close = text.find('}', i + 1);
            if (close == std::string::npos)
            {
                current.push_back(text[i]);
                continue;
            }

            parsed.segments.push_back(current);
            current.clear();
            parsed.placeholders.push_back(text.substr(i + 1, close - i - 1));
            i = close;
        }
        parsed.segments.push_back(current);
        return parsed;
    }

    // Function: appendFormatSuffix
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
    [[nodiscard]] std::string appendFormatSuffix(const std::string &callee, const std::string &suffix)
    {
        if (const auto split = rail::sema::detail::findLastTopLevelNamespaceSeparator(callee); split != std::string::npos)
            return callee.substr(0, split + 2) + callee.substr(split + 2) + suffix;
        return callee + suffix;
    }

    // Function: makeStringLiteralExpr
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
    [[nodiscard]] std::unique_ptr<rail::ast::Expr> makeStringLiteralExpr(const rail::core::SourceLocation &location, const std::string &value)
    {
        auto expr = std::make_unique<rail::ast::StringLiteralExpr>();
        expr->location = location;
        expr->value = value;
        return expr;
    }

    // Function: makeCharLiteralExpr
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
    [[maybe_unused]] [[nodiscard]] std::unique_ptr<rail::ast::Expr> makeCharLiteralExpr(const rail::core::SourceLocation &location, std::uint8_t value)
    {
        auto expr = std::make_unique<rail::ast::CharLiteralExpr>();
        expr->location = location;
        expr->value = value;
        return expr;
    }

    [[nodiscard]] std::unique_ptr<rail::ast::ExprStmt> makeCallStmt(const rail::core::SourceLocation &location,
                                                              const std::string &callee,
                                                              std::vector<std::unique_ptr<rail::ast::Expr>> arguments)
    {
        auto call = std::make_unique<rail::ast::CallExpr>();
        call->location = location;
        call->callee = callee;
        call->arguments = std::move(arguments);

        auto stmt = std::make_unique<rail::ast::ExprStmt>();
        stmt->location = location;
        stmt->expr = std::move(call);
        return stmt;
    }
}

namespace rail::sema
{

using namespace detail;


    // Function: Analyzer::analyzeBlock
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
    void Analyzer::analyzeBlock(ast::BlockStmt &block, bool createScope)
    {
        auto tryLowerFormattedCallStatement = [&](std::unique_ptr<ast::Stmt> &stmt) -> bool
        {
            auto *exprStmt = dynamic_cast<ast::ExprStmt *>(stmt.get());
            if (exprStmt == nullptr || exprStmt->expr == nullptr)
                return false;

            auto *call = dynamic_cast<ast::CallExpr *>(exprStmt->expr.get());
            if (call == nullptr || call->arguments.empty())
                return false;

            auto *formatLiteral = dynamic_cast<ast::StringLiteralExpr *>(call->arguments.front().get());
            if (formatLiteral == nullptr)
                return false;

            const auto parsedFormat = parseFormatString(formatLiteral->value);
            const std::size_t slotCount = parsedFormat.placeholders.size();
            if (slotCount == 0)
                return false;

            if ((call->arguments.size() - 1) != slotCount)
                core::throwDiagnostic(call->location,
                                      "format placeholder count mismatch: expected " + std::to_string(slotCount) +
                                          " argument(s) after the format string, got " + std::to_string(call->arguments.size() - 1));

            for (const auto &placeholder : parsedFormat.placeholders)
            {
                if (!placeholder.empty())
                    return false;
            }

            auto splitQualified = [](const std::string &qualified) -> std::pair<std::string, std::string>
            {
                const auto split = rail::sema::detail::findLastTopLevelNamespaceSeparator(qualified);
                if (split == std::string::npos)
                    return {"", qualified};
                return {qualified.substr(0, split), qualified.substr(split + 2)};
            };
            auto joinQualified = [](const std::string &owner, const std::string &leaf) -> std::string
            {
                return owner.empty() ? leaf : owner + "::" + leaf;
            };

            const auto resolvedTextOwner = [&]() -> std::pair<std::string, std::string>
            {
                auto resolved = call->callee;
                if (const auto visible = resolveUsingFunctionName(call->callee, call->location); visible)
                    resolved = *visible;
                return splitQualified(resolved);
            }();

            std::string textCallee = joinQualified(resolvedTextOwner.first, resolvedTextOwner.second);
            std::string newlineCallee;
            const auto &[calleeOwner, calleeLeaf] = resolvedTextOwner;
            if (calleeLeaf.size() > 2 && calleeLeaf.substr(calleeLeaf.size() - 2) == "ln")
            {
                const std::string baseLeaf = calleeLeaf.substr(0, calleeLeaf.size() - 2);
                textCallee = joinQualified(calleeOwner, baseLeaf);
                newlineCallee = joinQualified(calleeOwner, baseLeaf.find("error") != std::string::npos ? "endl_err" : "endl");
            }

            auto group = std::make_unique<ast::DeclGroupStmt>();
            group->location = stmt->location;

            const auto &segments = parsedFormat.segments;
            for (std::size_t i = 0; i < slotCount; ++i)
            {
                if (!segments[i].empty())
                {
                    std::vector<std::unique_ptr<ast::Expr>> args;
                    args.push_back(makeStringLiteralExpr(call->location, segments[i]));
                    group->statements.push_back(makeCallStmt(call->location, textCallee, std::move(args)));
                }

                auto &arg = call->arguments[i + 1];
                const auto argType = analyzeExpr(*arg);

                std::string placeholderCallee;
                if (argType.isPointer() && argType.pointeeType().isChar())
                {
                    placeholderCallee = textCallee;
                }
                else if (argType.kind == core::BuiltinTypeKind::Int || argType.kind == core::BuiltinTypeKind::Short || argType.kind == core::BuiltinTypeKind::Byte)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_int");
                }
                else if (argType.kind == core::BuiltinTypeKind::Long)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_long");
                }
                else if (argType.kind == core::BuiltinTypeKind::UInt)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_uint");
                }
                else if (argType.kind == core::BuiltinTypeKind::Float)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_float");
                }
                else if (argType.kind == core::BuiltinTypeKind::Double)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_double");
                }
                else if (argType.kind == core::BuiltinTypeKind::Bool)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_bool");
                }
                else if (argType.kind == core::BuiltinTypeKind::Char)
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_char");
                }
                else if (argType.isString() || (argType.kind == core::BuiltinTypeKind::Class && isStringLikeClass(requireClass(argType.name, arg->location))))
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_string");
                }
                else if (argType.isPointer())
                {
                    placeholderCallee = appendFormatSuffix(textCallee, "_ptr");
                }
                else
                {
                    core::throwDiagnostic(arg->location,
                                          "unsupported format argument type for '{}': " + core::toString(argType));
                }

                std::vector<std::unique_ptr<ast::Expr>> args;
                args.push_back(std::move(arg));
                group->statements.push_back(makeCallStmt(call->location, placeholderCallee, std::move(args)));
            }

            if (!segments.back().empty())
            {
                std::vector<std::unique_ptr<ast::Expr>> args;
                args.push_back(makeStringLiteralExpr(call->location, segments.back()));
                group->statements.push_back(makeCallStmt(call->location, textCallee, std::move(args)));
            }

            if (!newlineCallee.empty())
                group->statements.push_back(makeCallStmt(call->location, newlineCallee, {}));

            stmt = std::move(group);
            return true;
        };

        std::optional<AnalyzerScopeGuard> blockScope;
        if (createScope)
            blockScope.emplace(*this);
        for (auto &stmt : block.statements)
        {
            (void)tryLowerFormattedCallStatement(stmt);
            analyzeStatement(*stmt);
        }
    }

    // Function: Analyzer::analyzeStatement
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
    void Analyzer::analyzeStatement(ast::Stmt &stmt)
    {
        const auto specializeMemberTypeForObject = [&](const ClassSymbol &klass,
                                                       const core::TypeRef &objectType,
                                                       const core::TypeRef &memberType,
                                                       const core::SourceLocation &location) -> core::TypeRef
        {
            if (objectType.genericArguments.empty())
                return memberType;

            const std::string family = canonicalClassFamilyName(klass.name);
            const ast::TypeTemplateDecl *tmpl = nullptr;
            if (const auto it = typeTemplates_.find(family); it != typeTemplates_.end())
                tmpl = it->second.decl;
            else
            {
                const std::string privateKey = location.file + "::" + family;
                if (const auto it = privateTypeTemplates_.find(privateKey); it != privateTypeTemplates_.end())
                    tmpl = it->second.decl;
                else
                {
                    for (const auto &[key, symbol] : privateTypeTemplates_)
                    {
                        (void)key;
                        if (symbol.name == family && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        {
                            tmpl = symbol.decl;
                            break;
                        }
                    }
                }
            }

            if (tmpl == nullptr || tmpl->templateParameters.size() != objectType.genericArguments.size())
                return memberType;

            std::unordered_map<std::string, core::TypeRef> replacements;
            for (std::size_t i = 0; i < tmpl->templateParameters.size(); ++i)
                replacements.emplace(tmpl->templateParameters[i], objectType.genericArguments[i]);
            return cloneTypeWithTypeSubst(memberType, replacements);
        };
        if (auto *block = dynamic_cast<ast::BlockStmt *>(&stmt))
        {
            analyzeBlock(*block);
            return;
        }
        if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(&stmt))
        {
            for (auto &sub : group->statements)
                analyzeStatement(*sub);
            return;
        }
        if (dynamic_cast<ast::BreakStmt *>(&stmt) != nullptr)
        {
            if (loopDepth_ == 0 && switchDepth_ == 0)
                core::throwDiagnostic(stmt.location, "'break' is only allowed inside loops or switch statements");
            return;
        }
        if (dynamic_cast<ast::ContinueStmt *>(&stmt) != nullptr)
        {
            if (loopDepth_ == 0 && switchDepth_ == 0)
                core::throwDiagnostic(stmt.location, "'continue' is only allowed inside loops or switch statements");
            return;
        }
        if (auto *asmStmt = dynamic_cast<ast::AsmStmt *>(&stmt))
        {
            for (auto &output : asmStmt->outputs)
            {
                auto &symbol = requireVariable(output.targetName, output.location);
                if (!symbol.isMutable)
                    core::throwDiagnostic(output.location, "asm output requires a mutable variable: " + output.targetName);
                output.inferredType = symbol.type;
            }
            for (auto &input : asmStmt->inputs)
                input.inferredType = analyzeExpr(*input.value);
            return;
        }
        if (auto *switchStmt = dynamic_cast<ast::SwitchStmt *>(&stmt))
        {
            AnalyzerSwitchGuard switchGuard(*this);
            if (switchStmt->lowered != nullptr)
                analyzeStatement(*switchStmt->lowered);
            return;
        }
        if (auto *matchStmt = dynamic_cast<ast::MatchStmt *>(&stmt))
        {
            if (matchStmt->lowered != nullptr)
                analyzeStatement(*matchStmt->lowered);
            return;
        }
        if (auto *localType = dynamic_cast<ast::LocalTypeDeclStmt *>(&stmt))
        {
            const std::string loweredPrefix = "__local_type_" + std::to_string(localTypeCounter_++) + "_";

            if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(localType->decl.get()))
            {
                if (!tmpl->templateParameters.empty())
                    core::throwDiagnostic(localType->location, "local structs do not support template parameters yet");

                const std::string originalName = tmpl->name;
                const std::string loweredName = loweredPrefix + originalName;
                localType->loweredName = loweredName;

                std::unordered_map<std::string, core::TypeRef> selfReplacement;
                selfReplacement.emplace(originalName, core::TypeRef{core::BuiltinTypeKind::Class, loweredName});

                auto lowered = std::make_unique<ast::ClassDecl>();
                lowered->location = tmpl->location;
                lowered->name = loweredName;
                lowered->isPrivate = true;
                lowered->isStatic = false;
                lowered->isGroup = false;
                lowered->requiresInitializer = tmpl->requiresInitializer;
                lowered->noInlineInitializer = tmpl->noInlineInitializer;
                lowered->annotations = tmpl->annotations;
                lowered->indexField = tmpl->indexField;

                for (const auto &field : tmpl->fields)
                {
                    ast::FieldDecl cloned = field;
                    cloned.type = cloneTypeWithTypeSubst(field.type, selfReplacement);
                    if (field.initializer != nullptr)
                        cloned.initializer = cloneExprWithTypeSubst(*field.initializer, selfReplacement).release();
                    lowered->fields.push_back(std::move(cloned));
                }
                for (const auto &method : tmpl->methods)
                {
                    ast::MemberFunctionDecl cloned;
                    cloned.name = method.name;
                    cloned.parameters = method.parameters;
                    for (auto &param : cloned.parameters)
                        param.type = cloneTypeWithTypeSubst(param.type, selfReplacement);
                    cloned.returnType = cloneTypeWithTypeSubst(method.returnType, selfReplacement);
                    if (method.body)
                        cloned.body = cloneBlockWithTypeSubst(*method.body, selfReplacement);
                    cloned.isStatic = method.isStatic;
                    cloned.isPrivate = method.isPrivate;
                    cloned.isExtern = method.isExtern;
                    cloned.abi = method.abi;
                    cloned.location = method.location;
                    cloned.annotations = method.annotations;
                    lowered->methods.push_back(std::move(cloned));
                }

                ClassSymbol symbol;
                symbol.name = loweredName;
                symbol.isPrivate = true;
                symbol.sourceFile = localType->location.file;
                symbol.isStatic = false;
                symbol.isGroup = false;
                symbol.requiresInitializer = lowered->requiresInitializer;
                symbol.noInlineInitializer = lowered->noInlineInitializer;
                symbol.deprecated = hasAnnotation(lowered->annotations, "Deprecated");
                symbol.unsafe = hasAnnotation(lowered->annotations, "Unsafe");
                symbol.customWarning = annotationWarningMessage(lowered->annotations, enabledWarnings_);
                symbol.extraUseWarnings = classAnnotationUseWarnings(loweredName, lowered->annotations, enabledWarnings_);
                symbol.annotations = &lowered->annotations;
                symbol.indexField = lowered->indexField;
                for (const auto &field : lowered->fields)
                {
                    symbol.fields.emplace(field.name, field);
                    symbol.fieldOrder.push_back(field);
                }
                for (const auto &method : lowered->methods)
                    registerClassMethodSymbol(symbol, method, method.location);
                privateClasses_[localType->location.file + "::" + loweredName] = symbol;

                declareLocalClass(originalName, loweredName, localType->location);
                analyzeClassFields(*lowered);
                for (auto &method : lowered->methods)
                    analyzeClassMethod(*lowered, method);

                generatedLocalTypeDecls_.push_back(std::move(lowered));
                return;
            }

            if (auto *klass = dynamic_cast<ast::ClassDecl *>(localType->decl.get()))
            {
                const std::string originalName = klass->name;
                const std::string loweredName = loweredPrefix + originalName;
                localType->loweredName = loweredName;

                std::unordered_map<std::string, core::TypeRef> selfReplacement;
                selfReplacement.emplace(originalName, core::TypeRef{core::BuiltinTypeKind::Class, loweredName});

                auto lowered = std::make_unique<ast::ClassDecl>();
                lowered->location = klass->location;
                lowered->name = loweredName;
                lowered->isPrivate = true;
                lowered->isStatic = klass->isStatic;
                lowered->isGroup = klass->isGroup;
                lowered->requiresInitializer = klass->requiresInitializer;
                lowered->noInlineInitializer = klass->noInlineInitializer;
                lowered->annotations = klass->annotations;
                lowered->indexField = klass->indexField;

                for (const auto &field : klass->fields)
                {
                    ast::FieldDecl cloned = field;
                    cloned.type = cloneTypeWithTypeSubst(field.type, selfReplacement);
                    if (field.initializer != nullptr)
                        cloned.initializer = cloneExprWithTypeSubst(*field.initializer, selfReplacement).release();
                    lowered->fields.push_back(std::move(cloned));
                }
                for (const auto &method : klass->methods)
                {
                    ast::MemberFunctionDecl cloned;
                    cloned.name = method.name;
                    cloned.parameters = method.parameters;
                    for (auto &param : cloned.parameters)
                        param.type = cloneTypeWithTypeSubst(param.type, selfReplacement);
                    cloned.returnType = cloneTypeWithTypeSubst(method.returnType, selfReplacement);
                    if (method.body)
                        cloned.body = cloneBlockWithTypeSubst(*method.body, selfReplacement);
                    cloned.isStatic = method.isStatic;
                    cloned.isPrivate = method.isPrivate;
                    cloned.isExtern = method.isExtern;
                    cloned.abi = method.abi;
                    cloned.location = method.location;
                    cloned.annotations = method.annotations;
                    lowered->methods.push_back(std::move(cloned));
                }

                ClassSymbol symbol;
                symbol.name = loweredName;
                symbol.isPrivate = true;
                symbol.sourceFile = localType->location.file;
                symbol.isStatic = lowered->isStatic;
                symbol.isGroup = lowered->isGroup;
                symbol.requiresInitializer = lowered->requiresInitializer;
                symbol.noInlineInitializer = lowered->noInlineInitializer;
                symbol.deprecated = hasAnnotation(lowered->annotations, "Deprecated");
                symbol.unsafe = hasAnnotation(lowered->annotations, "Unsafe");
                symbol.customWarning = annotationWarningMessage(lowered->annotations, enabledWarnings_);
                symbol.extraUseWarnings = classAnnotationUseWarnings(loweredName, lowered->annotations, enabledWarnings_);
                symbol.annotations = &lowered->annotations;
                symbol.indexField = lowered->indexField;
                for (const auto &field : lowered->fields)
                {
                    symbol.fields.emplace(field.name, field);
                    symbol.fieldOrder.push_back(field);
                }
                for (const auto &method : lowered->methods)
                    registerClassMethodSymbol(symbol, method, method.location);
                privateClasses_[localType->location.file + "::" + loweredName] = symbol;

                declareLocalClass(originalName, loweredName, localType->location);
                analyzeClassFields(*lowered);
                for (auto &method : lowered->methods)
                    analyzeClassMethod(*lowered, method);

                generatedLocalTypeDecls_.push_back(std::move(lowered));
                return;
            }

            core::throwDiagnostic(localType->location, "unsupported local type declaration");
        }
        if (auto *local = dynamic_cast<ast::LocalFunctionDeclStmt *>(&stmt))
        {
            std::unordered_map<std::string, VariableSymbol> visibleVariables;
            for (const auto &scope : scopes_)
            {
                for (const auto &[name, symbol] : scope)
                    visibleVariables[name] = symbol;
            }
            std::unordered_set<std::string> candidateNames;
            for (const auto &[name, _] : visibleVariables)
                candidateNames.insert(name);
            std::vector<std::unordered_set<std::string>> localScopes;
            localScopes.emplace_back();
            for (const auto &param : local->parameters)
                localScopes.back().insert(param.name);
            std::unordered_set<std::string> captureNames;
            collectCaptureUsesInBlock(*local->body, candidateNames, localScopes, captureNames);

            std::vector<std::string> orderedCaptureNames(captureNames.begin(), captureNames.end());
            std::sort(orderedCaptureNames.begin(), orderedCaptureNames.end());
            std::vector<LocalFunctionCapture> captures;
            captures.reserve(orderedCaptureNames.size());
            for (const auto &captureName : orderedCaptureNames)
            {
                auto it = visibleVariables.find(captureName);
                if (it == visibleVariables.end())
                    continue;
                LocalFunctionCapture capture;
                capture.outerName = captureName;
                capture.hiddenParamName = "__cap_" + captureName;
                capture.type = it->second.type;
                captures.push_back(capture);
            }

            auto lowered = std::make_unique<ast::FunctionDecl>();
            lowered->location = local->location;
            lowered->name = "__local_" + std::to_string(localFunctionCounter_++) + "_" + local->name;
            lowered->returnType = local->returnType;
            lowered->annotations = local->annotations;
            lowered->body = std::move(local->body);
            local->loweredName = lowered->name;
            local->captures.clear();
            for (const auto &capture : captures)
            {
                ast::Parameter hidden;
                hidden.location = local->location;
                hidden.name = capture.hiddenParamName;
                hidden.type = capture.type;
                ++hidden.type.pointerDepth;
                lowered->parameters.push_back(hidden);
                local->captures.push_back(capture.outerName);
            }
            std::unordered_set<std::string> hiddenStructTemplates;
            for (const auto &param : local->parameters)
            {
                lowered->parameters.push_back(param);
                if (isStructRefPlaceholderType(param.type))
                    hiddenStructTemplates.insert(param.type.name);
            }
            for (const auto &name : hiddenStructTemplates)
                lowered->templateParameters.push_back(name);
            rewriteCaptureBlock(lowered->body, captures);


            LocalFunctionSymbol localSymbol;
            localSymbol.name = local->name;
            localSymbol.loweredName = lowered->name;
            localSymbol.parameters = local->parameters;
            localSymbol.returnType = local->returnType;
            localSymbol.captures = captures;
            localSymbol.decl = lowered.get();
            declareLocalFunction(localSymbol, local->location);

            AnalyzerStateGuard stateGuard(*this);
            for (const auto &message : annotationDeclarationWarnings(local->name, lowered->annotations))
            {
                const auto key = lowered->location.file + ":" + std::to_string(lowered->location.line) + ":" + std::to_string(lowered->location.column) + ":" + message;
                if (emittedAnnotationWarnings_.insert(key).second)
                    core::emitWarning(lowered->location, message);
            }
            AnalyzerScopeGuard localScopeGuard(*this);
            currentReturnType_ = lowered->returnType;
            currentReturnTypeRef_ = &lowered->returnType;
            declareLocalFunction(localSymbol, local->location);
            if (lowered->templateParameters.empty() && !functionHasDeferredAny(*lowered))
            {
                for (const auto &param : lowered->parameters)
                    declareVariable(VariableSymbol{param.name, param.type, true, false, param.location.file}, param.location);
                analyzeBlock(*lowered->body, false);
                if (bodyNeedsMissingReturnDiagnostic(lowered->returnType, *lowered->body, lowered->annotations))
                    emitMissingReturnDiagnostic(lowered->body->location, lowered->returnType, lowered->annotations, warningsAsErrors_);
            }
            (void)stateGuard;
            (void)localScopeGuard;

            generatedLocalFunctionDecls_.push_back(std::move(lowered));
            return;
        }
        if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(&stmt))
        {
            auto declareCurrentVariable = [&]()
            {
                declareVariable(VariableSymbol{variable->name, variable->type, variable->isMutable, false, variable->location.file}, variable->location);
                if (!variableDeclScopes_.empty())
                    variableDeclScopes_.back()[variable->name] = variable;
            };

            if (variable->type.kind == core::BuiltinTypeKind::TypeQuery)
                variable->type = resolveTypeQuery(variable->type, variable->location);
            resolveUsingQualifiedType(variable->type, variable->location.file);
            variable->type = resolveAliasType(variable->type, variable->location);
            variable->type = lowerEnumType(variable->type, variable->location);
            validateKnownType(variable->type, variable->location);
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(variable->initializer.get()))
            {
                if (ctor->targetType.kind == core::BuiltinTypeKind::TypeQuery)
                    ctor->targetType = variable->type;
            }
            if (variable->arrayExtentExpr)
            {
                const auto extentType = analyzeExpr(*variable->arrayExtentExpr);
                const bool validExtentType = extentType.isInt() || extentType.isUInt() || extentType.isChar() || extentType.isByte();
                if (!validExtentType)
                    core::throwDiagnostic(variable->arrayExtentExpr->location, "array extents must be integer expressions");
                if (!variable->type.isArray())
                    core::throwDiagnostic(variable->location, "runtime-sized array declarations require an array element type");
                if (variable->initializer)
                    core::throwDiagnostic(variable->location, "runtime-sized array declarations do not support initializers yet");
            }
            if (variable->type.kind == rail::core::BuiltinTypeKind::Class)
            {
                const auto &klass = requireClass(variable->type.name, variable->location);
                emitClassWarningsHelper(klass, variable->location, emittedAnnotationWarnings_);
                if (klass.requiresInitializer)
                {
                    const auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(variable->initializer.get());
                    const auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(variable->initializer.get());
                    if ((ctor == nullptr || ctor->initializerMethod.empty()) && objectInit == nullptr)
                        core::throwDiagnostic(variable->location, "struct '" + klass.name + "' requires an explicit initializer method or inline initializer");
                }
            }
            if (variable->initializer)
            {
                if (auto *arrayLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(variable->initializer.get()); arrayLiteral != nullptr && variable->type.isArray())
                {
                    if (!arrayLiteral->elements.empty())
                    {
                        for (auto &element : arrayLiteral->elements)
                            (void)analyzeExpr(*element);
                        auto initializerType = analyzeExpr(*variable->initializer);
                        auto expectedType = specializePlaceholderType(variable->type, initializerType);
                        initializerType = specializePlaceholderType(initializerType, expectedType);
                        variable->type = expectedType;
                        if (!isImplicitlyConvertibleInContext(initializerType, variable->type, variable->location))
                            core::throwDiagnostic(variable->location, "cannot initialize '" + variable->name + "' of type " + core::toString(variable->type) + " with value of type " + core::toString(initializerType));
                    }
                    if (variable->type.hasArraySize && arrayLiteral->elements.size() > variable->type.arraySize)
                        core::throwDiagnostic(variable->location, "cannot initialize '" + variable->name + "' of type " + core::toString(variable->type) + " with " + std::to_string(arrayLiteral->elements.size()) + " element(s)");
                    applyArrayLiteralExtent(variable->type, arrayLiteral->elements.size());
                    variable->initializer->inferredType = makeArrayType(variable->type.arrayElementType(), arrayLiteral->elements.size(), variable->type.hasArraySize);
                    declareCurrentVariable();
                    return;
                }
                if (auto *mapLiteral = dynamic_cast<ast::MapLiteralExpr *>(variable->initializer.get()); mapLiteral != nullptr && variable->type.isMap())
                {
                    auto initializerType = analyzeExpr(*variable->initializer);
                    auto expectedType = specializePlaceholderType(variable->type, initializerType);
                    initializerType = specializePlaceholderType(initializerType, expectedType);
                    variable->type = specializeUnknownType(expectedType, initializerType);
                    if (!isImplicitlyConvertibleInContext(initializerType, variable->type, variable->location))
                        core::throwDiagnostic(variable->location, "cannot initialize '" + variable->name + "' of type " + core::toString(variable->type) + " with value of type " + core::toString(initializerType));
                    variable->initializer->inferredType = variable->type;
                    declareCurrentVariable();
                    return;
                }
                if (auto *groupLiteral = dynamic_cast<ast::ArrayLiteralExpr *>(variable->initializer.get()); groupLiteral != nullptr && variable->type.kind == rail::core::BuiltinTypeKind::Class)
                {
                    const auto &klass = requireClass(variable->type.name, variable->location);
                emitClassWarningsHelper(klass, variable->location, emittedAnnotationWarnings_);
                    if (!klass.isGroup)
                        core::throwDiagnostic(variable->location, "brace initialization for type requires a struct");
                    if (groupLiteral->elements.size() != klass.fields.size())
                        core::throwDiagnostic(variable->location, "struct '" + variable->type.name + "' expects " + std::to_string(klass.fields.size()) + " initializer value(s)");
                    for (std::size_t i = 0; i < klass.fieldOrder.size(); ++i)
                    {
                        const auto &field = klass.fieldOrder[i];
                        const auto actual = analyzeExpr(*groupLiteral->elements[i]);
                        if (!isImplicitlyConvertibleInContext(actual, field.type, groupLiteral->elements[i]->location))
                            core::throwDiagnostic(groupLiteral->elements[i]->location, "struct field '" + field.name + "' expects " + core::toString(field.type) + ", got " + core::toString(actual));
                    }
                    variable->initializer->inferredType = variable->type;
                    declareCurrentVariable();
                    return;
                }
                auto initializerType = analyzeExpr(*variable->initializer);
                auto expectedType = specializePlaceholderType(variable->type, initializerType);
                initializerType = specializePlaceholderType(initializerType, expectedType);
                variable->type = expectedType;
                if (variable->type.kind == core::BuiltinTypeKind::Unknown)
                {
                    variable->type = initializerType;
                    declareCurrentVariable();
                    return;
                }
                variable->type = specializeUnknownType(variable->type, initializerType);
                if (!isImplicitlyConvertibleInContext(initializerType, variable->type, variable->location))
                    core::throwDiagnostic(variable->location, "cannot initialize '" + variable->name + "' of type " + core::toString(variable->type) + " with value of type " + core::toString(initializerType));
                declareCurrentVariable();
                return;
            }
            if (variable->type.kind == core::BuiltinTypeKind::Unknown && !variable->hasExplicitType)
                core::throwDiagnostic(variable->location, "variable declaration without type requires an initializer");
            if (containsUnresolvedAny(variable->type) && !variable->hasExplicitType)
                core::throwDiagnostic(variable->location, "unresolved 'any' requires an initializer to infer a concrete type");
            declareCurrentVariable();
            return;
        }
        if (auto *assignment = dynamic_cast<ast::AssignmentStmt *>(&stmt))
        {
            auto &symbol = requireVariable(assignment->name, assignment->location);
            if (!symbol.isMutable)
                core::throwDiagnostic(assignment->location, "cannot assign to immutable variable '" + assignment->name + "'");
            auto valueType = analyzeExpr(*assignment->value);
            auto expectedType = specializePlaceholderType(symbol.type, valueType);
            valueType = specializePlaceholderType(valueType, expectedType);
            symbol.type = expectedType;
            if (containsUnresolvedAny(symbol.type) && valueType.kind != core::BuiltinTypeKind::Unknown)
            {
                symbol.type = specializeUnknownType(symbol.type, valueType);
                for (auto it = variableDeclScopes_.rbegin(); it != variableDeclScopes_.rend(); ++it)
                {
                    if (const auto found = it->find(assignment->name); found != it->end() && found->second != nullptr)
                    {
                        found->second->type = symbol.type;
                        break;
                    }
                }
            }
            if (symbol.type.isMap() && dynamic_cast<ast::MapEntryLiteralExpr *>(assignment->value.get()) != nullptr)
            {
                if (!core::isImplicitlyConvertible(valueType.mapKeyType(), symbol.type.mapKeyType()))
                    core::throwDiagnostic(assignment->location, "map key for '" + assignment->name + "' expects " + core::toString(symbol.type.mapKeyType()) + ", got " + core::toString(valueType.mapKeyType()));
                if (!core::isImplicitlyConvertible(valueType.mapValueType(), symbol.type.mapValueType()))
                    core::throwDiagnostic(assignment->location, "map value for '" + assignment->name + "' expects " + core::toString(symbol.type.mapValueType()) + ", got " + core::toString(valueType.mapValueType()));
                return;
            }
            if (!isImplicitlyConvertibleInContext(valueType, symbol.type, assignment->location))
                core::throwDiagnostic(assignment->location, "cannot assign value of type " + core::toString(valueType) + " to variable '" + assignment->name + "' of type " + core::toString(symbol.type));
            return;
        }
        if (auto *assignment = dynamic_cast<ast::MemberAssignmentStmt *>(&stmt))
        {
            const auto objectType = analyzeExpr(*assignment->object);
            if (objectType.kind != core::BuiltinTypeKind::Class)
                core::throwDiagnostic(assignment->location, "member assignment requires a type object");
            const auto &klass = requireClass(objectType.name, assignment->location);
            emitClassWarningsHelper(klass, assignment->location, emittedAnnotationWarnings_);
            auto it = klass.fields.find(assignment->member);
            if (it == klass.fields.end())
                core::throwDiagnostic(assignment->location, "unknown field: " + assignment->member);
            if (it->second.isPrivate && !canAccessPrivateMember(currentClass_, klass))
                core::throwDiagnostic(assignment->location, "field '" + assignment->member + "' is private in type '" + klass.name + "'");
            if (!it->second.isMutable)
                core::throwDiagnostic(assignment->location, "cannot assign to immutable field '" + assignment->member + "'");
            auto valueType = analyzeExpr(*assignment->value);
            auto targetType = specializeMemberTypeForObject(klass, objectType, it->second.type, assignment->location);
            targetType = specializePlaceholderType(targetType, valueType);
            valueType = specializePlaceholderType(valueType, targetType);
            if (!isImplicitlyConvertibleInContext(valueType, targetType, assignment->location))
                core::throwDiagnostic(assignment->location, "cannot assign value of type " + core::toString(valueType) + " to field '" + assignment->member + "' of type " + core::toString(targetType));
            return;
        }
        if (auto *derefAssign = dynamic_cast<ast::DerefAssignmentStmt *>(&stmt))
        {
            const auto pointerType = analyzeExpr(*derefAssign->pointer);
            auto valueType = analyzeExpr(*derefAssign->value);
            if (pointerType.kind != core::BuiltinTypeKind::Unknown)
            {
                core::TypeRef targetType{};
                if (pointerType.isPointer())
                {
                    targetType = pointerType.pointeeType();
                }
                else if (pointerType.isString())
                {
                    targetType = core::TypeRef{core::BuiltinTypeKind::Char, ""};
                }
                else
                {
                    core::throwDiagnostic(derefAssign->location, "dereference assignment requires a pointer value");
                }
                targetType = specializePlaceholderType(targetType, valueType);
                valueType = specializePlaceholderType(valueType, targetType);
                if (!isImplicitlyConvertibleInContext(valueType, targetType, derefAssign->location))
                    core::throwDiagnostic(derefAssign->location, "cannot assign value of type " + core::toString(valueType) + " through pointer to " + core::toString(targetType));
            }
            return;
        }
        if (auto *ret = dynamic_cast<ast::ReturnStmt *>(&stmt))
        {
            if (ret->value)
            {
                auto valueType = analyzeExpr(*ret->value);
                if (currentReturnType_.isVoid())
                {
                    const std::string message = "return value in void function is ignored";
                    const std::string hint = "Remove the value or change the function return type.";
                    if (warningsAsErrors_)
                        core::throwDiagnostic(ret->location, message, hint);
                    core::emitWarning(ret->location, message, hint);
                    return;
                }
                currentReturnType_ = specializePlaceholderType(currentReturnType_, valueType);
                valueType = specializePlaceholderType(valueType, currentReturnType_);
                if (currentReturnType_.kind == core::BuiltinTypeKind::Unknown && valueType.kind != core::BuiltinTypeKind::Unknown)
                {
                    currentReturnType_ = valueType;
                    if (currentReturnTypeRef_ != nullptr)
                        *currentReturnTypeRef_ = valueType;
                }
                else if (valueType.kind != core::BuiltinTypeKind::Unknown && !isImplicitlyConvertibleInContext(valueType, currentReturnType_, ret->location))
                    core::throwDiagnostic(ret->location, "cannot return value of type " + core::toString(valueType) + " from function returning " + core::toString(currentReturnType_));
            }
            return;
        }
        if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(&stmt))
        {
            const auto conditionType = analyzeExpr(*ifStmt->condition);
            if (!conditionType.isBool() && !conditionType.isNumeric() && conditionType.kind != core::BuiltinTypeKind::Unknown)
                core::throwDiagnostic(ifStmt->condition->location, "if condition must be bool or numeric");
            analyzeBlock(*ifStmt->thenBlock);
            if (ifStmt->elseBranch != nullptr)
                analyzeStatement(*ifStmt->elseBranch);
            return;
        }
        if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(&stmt))
        {
            const auto conditionType = analyzeExpr(*whileStmt->condition);
            if (!conditionType.isBool() && !conditionType.isNumeric() && conditionType.kind != core::BuiltinTypeKind::Unknown)
                core::throwDiagnostic(whileStmt->condition->location, "while condition must be bool or numeric");

            AnalyzerLoopGuard loopGuard(*this);
            analyzeBlock(*whileStmt->body);
            return;
        }
        if (auto *doWhileStmt = dynamic_cast<ast::DoWhileStmt *>(&stmt))
        {
            AnalyzerLoopGuard loopGuard(*this);
            analyzeBlock(*doWhileStmt->body);

            const auto conditionType = analyzeExpr(*doWhileStmt->condition);
            if (!conditionType.isBool() && !conditionType.isNumeric() && conditionType.kind != core::BuiltinTypeKind::Unknown)
                core::throwDiagnostic(doWhileStmt->condition->location, "do-while condition must be bool or numeric");
            return;
        }
        if (auto *forStmt = dynamic_cast<ast::ForStmt *>(&stmt))
        {
            AnalyzerScopeGuard forScopeGuard(*this);
            if (forStmt->initializer != nullptr)
                analyzeStatement(*forStmt->initializer);
            if (forStmt->condition != nullptr)
            {
                const auto conditionType = analyzeExpr(*forStmt->condition);
                if (!conditionType.isBool() && !conditionType.isNumeric() && conditionType.kind != core::BuiltinTypeKind::Unknown)
                    core::throwDiagnostic(forStmt->condition->location, "for condition must be bool or numeric");
            }

            AnalyzerLoopGuard loopGuard(*this);
            analyzeBlock(*forStmt->body, false);

            if (forStmt->increment != nullptr)
                analyzeStatement(*forStmt->increment);
            return;
        }
        if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(&stmt))
        {
            (void)analyzeExpr(*exprStmt->expr);
            return;
        }
        core::throwDiagnostic(stmt.location, "unsupported statement in semantic analysis");
    }

}
