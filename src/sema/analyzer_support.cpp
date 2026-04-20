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
 *   Shared semantic-analysis support routines for template substitution, warnings, capture rewriting, and type utilities.
 */

#include "rail/sema/analyzer.hpp"
#include "analyzer_detail.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <functional>
#include <optional>
#include <sstream>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"
#include "rail/sema/imports/resolution.hpp"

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
 *   Semantic analysis, type checking, symbol resolution, template handling, and compile-time validation.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Implementation guide:
 *   - The semantic analyzer is the policy center of the compiler: types, visibility, warnings, and many language rules converge here.
 *   - Comments are intentionally practical so future changes can be placed in the correct phase without duplicating checks elsewhere.
 *   - Slow paths should remain isolated; this file is hot during full builds and during incremental editor analysis.
 */


#include <algorithm>
#include <sstream>
#include <unordered_set>
#include <optional>
#include <functional>


/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::sema::detail
{
        [[nodiscard]] std::vector<std::string> bareVisibleTemplateNamespacesForFile(const ast::Program &program,
                                                                                 const std::string &file)
    {
        std::vector<std::string> result;
        std::unordered_set<std::string> seen;

        const auto pushUnique = [&](const std::string &ns)
        {
            if (ns.empty() || !seen.insert(ns).second)
                return;
            result.push_back(ns);
        };

        if (const auto it = program.imports.moduleNamesByFile.find(file); it != program.imports.moduleNamesByFile.end())
            pushUnique(it->second);

        if (const auto it = program.imports.usingNamespacesByFile.find(file); it != program.imports.usingNamespacesByFile.end())
        {
            for (const auto &ns : it->second)
            {
                for (const auto &[sourceFile, moduleName] : program.imports.moduleNamesByFile)
                {
                    if (moduleName == ns && rail::sema::imports::isRailCorePath(sourceFile))
                    {
                        pushUnique(ns);
                        break;
                    }
                }
            }
        }

        return result;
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

        [[nodiscard]] std::string rewriteQualifiedTypeOwnerText(const std::string &text,
                                                            const std::unordered_map<std::string, core::TypeRef> &replacements)
    {
        if (text.empty())
            return text;

        const auto rewriteTypeText = [&](const std::string &typeText) -> std::string
        {
            if (auto parsed = parseEncodedTypeLikeText(typeText); parsed.has_value())
                return core::toString(cloneTypeWithTypeSubst(*parsed, replacements));
            return typeText;
        };

        if (const auto split = findLastTopLevelNamespaceSeparator(text); split != std::string::npos)
        {
            const std::string owner = text.substr(0, split);
            const std::string member = text.substr(split + 2);
            if (owner.find('<') == std::string::npos && !hasTopLevelNamespaceSeparator(owner))
                return text;
            const std::string rewrittenOwner = rewriteTypeText(owner);
            if (rewrittenOwner == owner)
                return text;
            return rewrittenOwner + "::" + member;
        }

        if (text.find('<') == std::string::npos && !hasTopLevelNamespaceSeparator(text))
            return text;
        return rewriteTypeText(text);
    }

    const ast::Program *g_fileVisibilityProgram = nullptr;
    void emitClassWarningsHelper(const ClassSymbol &klass,
                               const core::SourceLocation &location,
                               std::unordered_set<std::string> &emittedAnnotationWarnings);

        // Function: statementContainsBreak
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
        [[nodiscard]] bool statementContainsBreak(const ast::Stmt &stmt)
        {
            if (dynamic_cast<const ast::BreakStmt *>(&stmt) != nullptr)
                return true;
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &child : block->statements)
                {
                    if (child != nullptr && statementContainsBreak(*child))
                        return true;
                }
                return false;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                if (statementContainsBreak(*ifStmt->thenBlock))
                    return true;
                return ifStmt->elseBranch != nullptr && statementContainsBreak(*ifStmt->elseBranch);
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                return statementContainsBreak(*whileStmt->body);
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                return statementContainsBreak(*doWhileStmt->body);
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                return forStmt->body != nullptr && statementContainsBreak(*forStmt->body);
            return false;
        }

        // Function: isCompileTimeTrueExpr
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
        [[nodiscard]] bool isCompileTimeTrueExpr(const ast::Expr *expr)
        {
            if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(expr))
                return boolean->value;
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(expr))
                return integer->value != 0;
            return false;
        }

        // Function: statementAlwaysReturns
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
        [[nodiscard]] bool statementContainsReturn(const ast::Stmt &stmt)
        {
            if (dynamic_cast<const ast::ReturnStmt *>(&stmt) != nullptr)
                return true;
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &child : block->statements)
                {
                    if (child != nullptr && statementContainsReturn(*child))
                        return true;
                }
                return false;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                if (ifStmt->thenBlock != nullptr && statementContainsReturn(*ifStmt->thenBlock))
                    return true;
                return ifStmt->elseBranch != nullptr && statementContainsReturn(*ifStmt->elseBranch);
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
                return whileStmt->body != nullptr && statementContainsReturn(*whileStmt->body);
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
                return doWhileStmt->body != nullptr && statementContainsReturn(*doWhileStmt->body);
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
                return forStmt->body != nullptr && statementContainsReturn(*forStmt->body);
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
                return switchStmt->lowered != nullptr && statementContainsReturn(*switchStmt->lowered);
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
                return matchStmt->lowered != nullptr && statementContainsReturn(*matchStmt->lowered);
            return false;
        }

        [[nodiscard]] bool statementAlwaysReturns(const ast::Stmt &stmt)
        {
            if (dynamic_cast<const ast::ReturnStmt *>(&stmt) != nullptr)
                return true;
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
            {
                for (const auto &child : block->statements)
                {
                    if (child != nullptr && statementAlwaysReturns(*child))
                        return true;
                }
                return false;
            }
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                if (ifStmt->elseBranch == nullptr)
                    return false;
                return ifStmt->thenBlock != nullptr &&
                       statementAlwaysReturns(*ifStmt->thenBlock) &&
                       statementAlwaysReturns(*ifStmt->elseBranch);
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
            {
                if (whileStmt->body != nullptr &&
                    isCompileTimeTrueExpr(whileStmt->condition.get()) &&
                    !statementContainsBreak(*whileStmt->body) &&
                    statementAlwaysReturns(*whileStmt->body))
                    return true;
                return false;
            }
            if (const auto *doWhileStmt = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
            {
                if (doWhileStmt->body != nullptr &&
                    isCompileTimeTrueExpr(doWhileStmt->condition.get()) &&
                    !statementContainsBreak(*doWhileStmt->body) &&
                    statementAlwaysReturns(*doWhileStmt->body))
                    return true;
                return false;
            }
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
            {
                const bool unbounded = forStmt->condition == nullptr || isCompileTimeTrueExpr(forStmt->condition.get());
                if (forStmt->body != nullptr && unbounded && !statementContainsBreak(*forStmt->body) && statementAlwaysReturns(*forStmt->body))
                    return true;
                return false;
            }
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
            {
                return switchStmt->lowered != nullptr && statementAlwaysReturns(*switchStmt->lowered);
            }
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
            {
                return matchStmt->lowered != nullptr && statementAlwaysReturns(*matchStmt->lowered);
            }
            return false;
        }

        // Function: hasVariadicStorage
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
        [[nodiscard]] bool hasVariadicStorage(const std::vector<std::unordered_map<std::string, VariableSymbol>> &scopes, const std::string &name)
        {
            const std::string sizeName = name + "_size";
            const std::string dataName = name + "_data";
            for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
            {
                if (it->contains(sizeName) && it->contains(dataName))
                    return true;
            }
            return false;
        }

        // Function: detectIndexedStorageField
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
        [[nodiscard]] std::string detectIndexedStorageField(const ClassSymbol &klass)
        {
            std::string bestField;
            int bestScore = std::numeric_limits<int>::min();
            bool ambiguous = false;
            for (const auto &field : klass.fieldOrder)
            {
                if (!field.type.isPointer() && !field.type.isArray() && !field.type.isMap())
                    continue;

                int score = 4;
                if (field.type.isPointer() && field.type.pointeeType().isChar())
                    score += 2;
                for (const auto &[_, method] : klass.methods)
                {
                    if (method == nullptr)
                        continue;
                    if (method->parameters.empty() &&
                        ((method->returnType == field.type) ||
                         (field.type.isPointer() && method->returnType.isPointer()) ||
                         (field.type.isArray() && method->returnType.isPointer())))
                        score += 10;
                    if (method->parameters.size() == 1 && method->parameters.front().type.isNumeric() && !method->returnType.isVoid())
                        score += 7;
                }

                if (score > bestScore)
                {
                    bestScore = score;
                    bestField = field.name;
                    ambiguous = false;
                }
                else if (score == bestScore)
                {
                    ambiguous = true;
                }
            }
            if (bestScore <= 0 || ambiguous)
                return {};
            return bestField;
        }

        // Function: detectIndexedSizeField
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
        [[nodiscard]] std::string detectIndexedSizeField(const ClassSymbol &klass)
        {
            std::string bestField;
            int bestScore = std::numeric_limits<int>::min();
            bool ambiguous = false;
            const auto storageField = detectIndexedStorageField(klass);
            for (const auto &field : klass.fieldOrder)
            {
                if (!field.type.isNumeric())
                    continue;

                int score = 3;
                for (const auto &[_, method] : klass.methods)
                {
                    if (method == nullptr)
                        continue;
                    if (method->parameters.empty() && method->returnType.isNumeric())
                        score += 9;
                    if (!storageField.empty() && method->parameters.size() == 1 && (method->returnType.isVoid() || method->returnsSelf))
                        score += 5;
                }

                if (score > bestScore)
                {
                    bestScore = score;
                    bestField = field.name;
                    ambiguous = false;
                }
                else if (score == bestScore)
                {
                    ambiguous = true;
                }
            }
            if (bestScore <= 0 || ambiguous)
                return {};
            return bestField;
        }

        // Function: isStringLikeClass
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
        [[nodiscard]] bool isStringLikeClass(const ClassSymbol &klass)
        {
            bool hasCharPointerField = false;
            bool hasLengthField = false;
            for (const auto &field : klass.fieldOrder)
            {
                if (field.type.isPointer() && field.type.pointeeType().isChar())
                    hasCharPointerField = true;
                if (field.type.isNumeric())
                    hasLengthField = true;
            }

            bool hasDataLikeMethod = false;
            bool hasSizeLikeMethod = false;
            for (const auto &[_, method] : klass.methods)
            {
                if (method == nullptr || !method->parameters.empty())
                    continue;
                if (method->returnType.isPointer() && method->returnType.pointeeType().isChar())
                    hasDataLikeMethod = true;
                if (method->returnType.isNumeric())
                    hasSizeLikeMethod = true;
            }
            return hasDataLikeMethod || (hasCharPointerField && (hasLengthField || hasSizeLikeMethod));
        }


        // Function: templateNamespaceLeaf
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
        [[nodiscard]] std::string templateNamespaceLeaf(const std::string &qualified)
        {
            const auto pos = findLastTopLevelNamespaceSeparator(qualified);
            return pos == std::string::npos ? qualified : qualified.substr(pos + 2);
        }

        [[nodiscard]] std::optional<std::string> templateAliasTargetForFile(const ast::Program &program,
                                                                             const std::string &alias,
                                                                             const std::string &file)
        {
            if (const auto it = program.imports.namespaceAliasesByFile.find(file); it != program.imports.namespaceAliasesByFile.end())
            {
                if (const auto jt = it->second.find(alias); jt != it->second.end())
                    return jt->second;
            }
            return std::nullopt;
        }

        [[nodiscard]] std::optional<std::string> templateSymbolAliasTargetForFile(const ast::Program &program,
                                                                                   const std::string &alias,
                                                                                   const std::string &file)
        {
            if (const auto it = program.imports.symbolAliasesByFile.find(file); it != program.imports.symbolAliasesByFile.end())
            {
                if (const auto jt = it->second.find(alias); jt != it->second.end())
                    return jt->second;
            }
            return std::nullopt;
        }

        [[nodiscard]] bool programHasTypeLikeName(const ast::Program &program,
                                                  const std::string &candidate);

        [[nodiscard]] std::string expandQualifiedProgramAlias(const ast::Program &program,
                                                              const std::string &name,
                                                              const std::string &file)
        {
            const auto split = findFirstTopLevelNamespaceSeparator(name);
            if (split == std::string::npos)
                return name;
            const auto prefix = name.substr(0, split);
            const auto suffix = name.substr(split);
            if (const auto target = templateSymbolAliasTargetForFile(program, prefix, file); target)
                return *target + suffix;
            if (const auto target = templateAliasTargetForFile(program, prefix, file); target)
            {
                const auto nestedType = *target + "::" + prefix;
                if (programHasTypeLikeName(program, nestedType))
                    return nestedType + suffix;
                return *target + suffix;
            }
            return name;
        }

        [[nodiscard]] bool programHasTypeLikeName(const ast::Program &program,
                                                  const std::string &candidate)
        {
            if (candidate.empty())
                return false;

            for (const auto &decl : program.declarations)
            {
                if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
                {
                    if (klass->name == candidate)
                        return true;
                    continue;
                }
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(decl.get()))
                {
                    if (tmpl->name == candidate)
                        return true;
                    continue;
                }
                if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(decl.get()))
                {
                    if (alias->name == candidate)
                        return true;
                    continue;
                }
            }

            return false;
        }

        [[nodiscard]] std::optional<std::string> sameFileTypeLikeByLeaf(const ast::Program &program,
                                                                        const std::string &leaf,
                                                                        const std::string &file)
        {
            if (leaf.empty() || hasTopLevelNamespaceSeparator(leaf))
                return std::nullopt;

            std::optional<std::string> resolved;
            auto declarationLeaf = [](const std::string &qualified) -> std::string
            {
                const auto split = findLastTopLevelNamespaceSeparator(qualified);
                return split == std::string::npos ? qualified : qualified.substr(split + 2);
            };

            auto consider = [&](const std::string &candidate)
            {
                if (declarationLeaf(candidate) != leaf)
                    return;
                if (resolved && *resolved != candidate)
                    return;
                resolved = candidate;
            };

            for (const auto &decl : program.declarations)
            {
                if (decl->location.file != file)
                    continue;
                if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
                {
                    consider(klass->name);
                    continue;
                }
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(decl.get()))
                {
                    consider(tmpl->name);
                    continue;
                }
                if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(decl.get()))
                {
                    consider(alias->name);
                    continue;
                }
            }

            return resolved;
        }

        [[nodiscard]] core::TypeRef canonicalizeTemplateArgumentTypeForFile(core::TypeRef type,
                                                                            const ast::Program &program,
                                                                            const std::string &file)
        {
            for (auto &arg : type.genericArguments)
                arg = canonicalizeTemplateArgumentTypeForFile(arg, program, file);

            if (type.kind == core::BuiltinTypeKind::Array)
            {
                auto element = canonicalizeTemplateArgumentTypeForFile(type.arrayElementType(), program, file);
                type.elementKind = element.kind;
                type.elementName = element.name;
                type.elementType = std::make_shared<core::TypeRef>(element);
                return type;
            }

            if (type.kind == core::BuiltinTypeKind::Map)
            {
                auto key = canonicalizeTemplateArgumentTypeForFile(type.mapKeyType(), program, file);
                auto value = canonicalizeTemplateArgumentTypeForFile(type.mapValueType(), program, file);
                type.keyType = std::make_shared<core::TypeRef>(key);
                type.valueType = std::make_shared<core::TypeRef>(value);
                return type;
            }

            if (type.kind != core::BuiltinTypeKind::Class || type.name.empty() || hasTopLevelNamespaceSeparator(type.name))
                return type;

            const std::string originalName = type.name;
            const std::string family = canonicalClassFamilyName(originalName);
            const bool nameWasSpecialized = family != originalName;

            auto tryResolve = [&](const std::string &candidate) -> std::optional<std::string>
            {
                if (programHasTypeLikeName(program, candidate))
                    return candidate;
                return std::nullopt;
            };

            std::optional<std::string> resolvedFamily;

            if (const auto sameFile = sameFileTypeLikeByLeaf(program, family, file))
                resolvedFamily = *sameFile;

            if (!resolvedFamily)
            {
                if (const auto symbolAlias = templateSymbolAliasTargetForFile(program, family, file); symbolAlias)
                {
                    if (const auto hit = tryResolve(*symbolAlias))
                        resolvedFamily = *hit;
                    else
                    {
                        const std::string nested = *symbolAlias + "::" + templateNamespaceLeaf(*symbolAlias);
                        if (const auto hit = tryResolve(nested))
                            resolvedFamily = *hit;
                    }
                }
            }

            if (!resolvedFamily)
            {
                if (const auto namespaceAlias = templateAliasTargetForFile(program, family, file); namespaceAlias)
                {
                    std::vector<std::string> candidates;
                    candidates.push_back(*namespaceAlias);
                    candidates.push_back(*namespaceAlias + "::" + family);
                    const auto leaf = templateNamespaceLeaf(*namespaceAlias);
                    if (leaf == family)
                        candidates.push_back(*namespaceAlias + "::" + leaf);

                    for (const auto &candidate : candidates)
                    {
                        if (const auto hit = tryResolve(candidate))
                        {
                            resolvedFamily = *hit;
                            break;
                        }
                    }
                }
            }

            if (!resolvedFamily)
            {
                for (const auto &ns : bareVisibleTemplateNamespacesForFile(program, file))
                {
                    std::vector<std::string> candidates;
                    if (templateNamespaceLeaf(ns) == family)
                        candidates.push_back(ns);
                    candidates.push_back(ns + "::" + family);
                    candidates.push_back(ns + "::" + family + "::" + family);

                    for (const auto &candidate : candidates)
                    {
                        if (const auto hit = tryResolve(candidate))
                        {
                            resolvedFamily = *hit;
                            break;
                        }
                    }
                    if (resolvedFamily)
                        break;
                }
            }

            if (resolvedFamily)
            {
                type.name = *resolvedFamily;
                if (nameWasSpecialized || !type.genericArguments.empty())
                    type.name = concretizeClassTypeName(type);
            }

            return type;
        }

        // Function: seedTemplateStateFromProgram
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
        void seedTemplateStateFromProgram(const ast::Program &program, TemplateInstantiationState &state)
        {
            for (const auto &decl : program.declarations)
            {
                const auto *function = dynamic_cast<const ast::FunctionDecl *>(decl.get());
                if (function == nullptr)
                    continue;
                if (function->templateParameters.empty())
                    continue;
                state.templates.emplace(function->name, function);
            }
        }

        [[nodiscard]] std::optional<std::string> resolveTemplateFunctionCalleeForFile(const ast::Program &program,
                                                                                       const TemplateInstantiationState &state,
                                                                                       const std::string &callee,
                                                                                       const std::string &file)
        {
            auto tryCandidate = [&](const std::string &candidate) -> std::optional<std::string>
            {
                if (candidate.empty())
                    return std::nullopt;
                if (state.templates.contains(candidate))
                    return candidate;
                return std::nullopt;
            };

            const std::string expandedCallee = expandQualifiedProgramAlias(program, callee, file);
            if (const auto hit = tryCandidate(expandedCallee))
                return hit;
            if (const auto hit = tryCandidate(callee))
                return hit;
            if (const auto aliasTarget = templateSymbolAliasTargetForFile(program, callee, file); aliasTarget)
            {
                if (const auto hit = tryCandidate(*aliasTarget))
                    return hit;
            }

            const auto split = findLastTopLevelNamespaceSeparator(expandedCallee);
            if (split == std::string::npos)
            {
                std::optional<std::string> resolved;
                for (const auto &ns : bareVisibleTemplateNamespacesForFile(program, file))
                {
                    std::vector<std::string> candidates;
                    candidates.push_back(ns + "::" + callee);

                    for (const auto &candidate : candidates)
                    {
                        if (const auto hit = tryCandidate(candidate))
                        {
                            if (resolved && *resolved != *hit)
                                core::throwDiagnostic(core::SourceLocation{file, 1, 1}, "ambiguous template function: " + callee);
                            resolved = *hit;
                        }
                    }
                }
                return resolved;
            }

            const auto owner = expandedCallee.substr(0, split);
            const auto method = expandedCallee.substr(split + 2);
            const auto ownerFamily = canonicalClassFamilyName(owner);
            const auto ownerLeaf = templateNamespaceLeaf(ownerFamily);

            if (const auto aliasTarget = templateAliasTargetForFile(program, owner, file); aliasTarget)
            {
                if (const auto hit = tryCandidate(*aliasTarget + "::" + method))
                    return hit;
            }
            if (const auto aliasTarget = templateSymbolAliasTargetForFile(program, owner, file); aliasTarget)
            {
                if (const auto hit = tryCandidate(*aliasTarget + "::" + method))
                    return hit;
            }
            if (owner != ownerFamily)
            {
                if (const auto aliasTarget = templateAliasTargetForFile(program, ownerFamily, file); aliasTarget)
                {
                    if (const auto hit = tryCandidate(*aliasTarget + "::" + method))
                        return hit;
                }
                if (const auto aliasTarget = templateSymbolAliasTargetForFile(program, ownerFamily, file); aliasTarget)
                {
                    if (const auto hit = tryCandidate(*aliasTarget + "::" + method))
                        return hit;
                }
                if (const auto hit = tryCandidate(ownerFamily + "::" + method))
                    return hit;
            }

            const bool expandedCalleeQualified = hasTopLevelNamespaceSeparator(expandedCallee);
            const bool ownerFamilyQualified = hasTopLevelNamespaceSeparator(ownerFamily);
            for (const auto &ns : bareVisibleTemplateNamespacesForFile(program, file))
            {
                const auto nsLeaf = templateNamespaceLeaf(ns);
                if (nsLeaf == owner || nsLeaf == ownerLeaf)
                {
                    if (const auto hit = tryCandidate(ns + "::" + method))
                        return hit;
                }

                if (!expandedCalleeQualified)
                {
                    if (const auto hit = tryCandidate(ns + "::" + expandedCallee))
                        return hit;
                }
                if (owner != ownerFamily)
                {
                    if (ownerFamilyQualified)
                    {
                        if (const auto hit = tryCandidate(ownerFamily + "::" + method))
                            return hit;
                    }
                    else if (const auto hit = tryCandidate(ns + "::" + ownerFamily + "::" + method))
                    {
                        return hit;
                    }
                }
            }

            // Same-file fallback for module-qualified impl functions. This is the robust path for
            // calls like Vec::reserve<T>(...) written inside module std::Vec itself.
            std::optional<std::string> resolved;
            for (const auto &[storedName, decl] : state.templates)
            {
                if (decl == nullptr || decl->location.file != file)
                    continue;
                const auto storedSplit = findLastTopLevelNamespaceSeparator(storedName);
                if (storedSplit == std::string::npos)
                    continue;
                const auto storedOwner = storedName.substr(0, storedSplit);
                const auto storedMethod = storedName.substr(storedSplit + 2);
                if (storedMethod != method)
                    continue;

                const auto storedFamily = canonicalClassFamilyName(storedOwner);
                const auto storedLeaf = templateNamespaceLeaf(storedFamily);
                if (storedOwner != owner && storedOwner != ownerFamily &&
                    storedFamily != owner && storedFamily != ownerFamily &&
                    storedLeaf != owner && storedLeaf != ownerLeaf)
                {
                    continue;
                }

                if (resolved && *resolved != storedName)
                    core::throwDiagnostic(core::SourceLocation{file, 1, 1}, "ambiguous template function: " + callee);
                resolved = storedName;
            }
            if (resolved)
                return resolved;

            return std::nullopt;
        }

        [[nodiscard]] std::optional<core::TypeRef> objectInitFieldExpectedType(const ast::Program &program,
                                                                               const core::TypeRef &targetType,
                                                                               const std::string &fieldName,
                                                                               const std::string &file)
        {
            if (targetType.kind != core::BuiltinTypeKind::Class || targetType.name.empty() || fieldName.empty())
                return std::nullopt;

            core::TypeRef resolvedTarget = canonicalizeTemplateArgumentTypeForFile(targetType, program, file);
            const std::string targetFamily = canonicalClassFamilyName(resolvedTarget.name);

            auto tryClass = [&](const auto *klass) -> std::optional<core::TypeRef>
            {
                if (klass == nullptr)
                    return std::nullopt;
                if (klass->name != resolvedTarget.name && canonicalClassFamilyName(klass->name) != targetFamily)
                    return std::nullopt;
                for (const auto &field : klass->fields)
                {
                    if (field.name == fieldName)
                        return canonicalizeTemplateArgumentTypeForFile(field.type, program, file);
                }
                return std::nullopt;
            };

            auto tryTemplate = [&](const ast::TypeTemplateDecl *tmpl) -> std::optional<core::TypeRef>
            {
                if (tmpl == nullptr)
                    return std::nullopt;
                if (tmpl->name != resolvedTarget.name && canonicalClassFamilyName(tmpl->name) != targetFamily)
                    return std::nullopt;

                for (const auto &field : tmpl->fields)
                {
                    if (field.name != fieldName)
                        continue;

                    if (tmpl->templateParameters.size() != resolvedTarget.genericArguments.size())
                        return canonicalizeTemplateArgumentTypeForFile(field.type, program, file);

                    std::unordered_map<std::string, core::TypeRef> replacements;
                    for (std::size_t i = 0; i < tmpl->templateParameters.size(); ++i)
                        replacements.emplace(tmpl->templateParameters[i], resolvedTarget.genericArguments[i]);
                    return canonicalizeTemplateArgumentTypeForFile(cloneTypeWithTypeSubst(field.type, replacements), program, file);
                }
                return std::nullopt;
            };

            for (const auto &decl : program.declarations)
            {
                if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
                {
                    if (const auto hit = tryClass(klass))
                        return hit;
                    continue;
                }
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(decl.get()))
                {
                    if (const auto hit = tryTemplate(tmpl))
                        return hit;
                    continue;
                }
            }

            return std::nullopt;
        }

        void inferStaticTemplateCallFromExpectedType(std::unique_ptr<ast::Expr> &expr,
                                                     const core::TypeRef &expectedType,
                                                     const ast::Program &program,
                                                     const TemplateInstantiationState &state,
                                                     const std::string &file)
        {
            auto *call = dynamic_cast<ast::CallExpr *>(expr.get());
            if (call == nullptr)
                return;
            if (expectedType.kind != core::BuiltinTypeKind::Class || expectedType.genericArguments.empty())
                return;

            const auto split = findLastTopLevelNamespaceSeparator(call->callee);
            if (split == std::string::npos)
                return;

            const std::string expandedCallee = expandQualifiedProgramAlias(program, call->callee, file);
            const auto expandedSplit = findLastTopLevelNamespaceSeparator(expandedCallee);
            if (expandedSplit == std::string::npos)
                return;

            const auto owner = expandedCallee.substr(0, expandedSplit);
            const auto member = expandedCallee.substr(expandedSplit + 2);
            const auto ownerFamily = canonicalClassFamilyName(owner);
            const auto expectedFamily = canonicalClassFamilyName(expectedType.name);
            const auto ownerLeaf = templateNamespaceLeaf(ownerFamily);
            const auto expectedLeaf = templateNamespaceLeaf(expectedFamily);
            if (owner != expectedType.name && owner != expectedFamily && ownerFamily != expectedFamily && owner != expectedLeaf && ownerLeaf != expectedLeaf)
                return;

            core::TypeRef concreteExpected = expectedType;
            if (!concreteExpected.genericArguments.empty())
                concreteExpected.name = concretizeClassTypeName(concreteExpected);

            if (!call->templateArguments.empty())
                return;

            const std::string rewrittenCallee = !concreteExpected.name.empty()
                                                    ? (concreteExpected.name + "::" + member)
                                                    : expandedCallee;

            if (const auto resolved = resolveTemplateFunctionCalleeForFile(program, state, rewrittenCallee, file); resolved)
                call->callee = *resolved;
            else if (const auto resolved = resolveTemplateFunctionCalleeForFile(program, state, expandedCallee, file); resolved)
                call->callee = *resolved;
            else if (const auto resolved = resolveTemplateFunctionCalleeForFile(program, state, call->callee, file); resolved)
                call->callee = *resolved;
            else
                call->callee = rewrittenCallee;

            call->templateArguments = !concreteExpected.genericArguments.empty()
                                          ? concreteExpected.genericArguments
                                          : expectedType.genericArguments;
        }

        // Function: makeUIntType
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
        [[nodiscard]] core::TypeRef makeUIntType()
        {
            return core::TypeRef{core::BuiltinTypeKind::UInt, ""};
        }

        // Function: makeArrayType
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
        [[nodiscard]] core::TypeRef makeArrayType(const core::TypeRef &elementType, std::size_t size, bool hasSize)
        {
            core::TypeRef out{};
            out.kind = core::BuiltinTypeKind::Array;
            out.elementKind = elementType.kind;
            out.elementName = elementType.name;
            out.elementType = std::make_shared<core::TypeRef>(elementType);
            out.hasArraySize = hasSize;
            out.arraySize = size;
            return out;
        }

        // Function: applyArrayLiteralExtent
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
        void applyArrayLiteralExtent(core::TypeRef &type, std::size_t size)
        {
            if (!type.isArray())
                return;
            if (!type.hasArraySize)
            {
                type.hasArraySize = true;
                type.arraySize = size;
            }
        }

        // Function: constantIntegerLiteral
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
        [[nodiscard]] const ast::IntegerLiteralExpr *constantIntegerLiteral(const ast::Expr &expr)
        {
            return dynamic_cast<const ast::IntegerLiteralExpr *>(&expr);
        }

        void validateStaticArrayBounds(const core::TypeRef &arrayType,
                                       const ast::Expr &indexExpr,
                                       const core::SourceLocation &location,
                                       const std::string &what)
        {
            if (!arrayType.isArray() || !arrayType.hasArraySize)
                return;
            const auto *integer = constantIntegerLiteral(indexExpr);
            if (integer == nullptr)
                return;
            if (integer->value >= arrayType.arraySize)
            {
                core::throwDiagnostic(location,
                                      what + " index " + std::to_string(integer->value) +
                                          " is out of bounds for " + core::toString(arrayType) +
                                          " (valid: 0.." + std::to_string(arrayType.arraySize == 0 ? 0 : arrayType.arraySize - 1) + ")");
            }
        }

        // Function: fixedArrayUnsupportedBuiltinMessage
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
        [[nodiscard]] std::string fixedArrayUnsupportedBuiltinMessage(const std::string &name)
        {
            return "fixed-size arrays do not support '::" + name + "'";
        }

        // Function: makeMapType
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
        [[nodiscard]] core::TypeRef makeMapType(const core::TypeRef &keyType, const core::TypeRef &valueType)
        {
            core::TypeRef out{};
            out.kind = core::BuiltinTypeKind::Map;
            out.keyType = std::make_shared<core::TypeRef>(keyType);
            out.valueType = std::make_shared<core::TypeRef>(valueType);
            return out;
        }
        // Function: isLikelyTemplatePlaceholderType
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
        [[nodiscard]] bool isLikelyTemplatePlaceholderType(const core::TypeRef &type)
        {
            if (type.kind != core::BuiltinTypeKind::Class)
                return false;
            if (!type.genericArguments.empty())
                return false;
            if (type.name.empty())
                return false;
            const unsigned char first = static_cast<unsigned char>(type.name.front());
            if (!std::isupper(first))
                return false;
            return std::all_of(type.name.begin(), type.name.end(), [](unsigned char ch)
                               { return std::isalnum(ch) || ch == '_'; });
        }

        // Function: isStructRefPlaceholderType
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
        [[nodiscard]] bool isStructRefPlaceholderType(const core::TypeRef &type)
        {
            return type.structRef && isLikelyTemplatePlaceholderType(type);
        }

        // Function: parameterListHasStructRefPlaceholder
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
        [[nodiscard]] bool parameterListHasStructRefPlaceholder(const std::vector<ast::Parameter> &parameters)
        {
            return std::any_of(parameters.begin(), parameters.end(), [](const ast::Parameter &param)
                               { return !param.isVariadic && isStructRefPlaceholderType(param.type); });
        }


        // Function: specializePlaceholderType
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
        [[nodiscard]] core::TypeRef specializePlaceholderType(const core::TypeRef &declared, const core::TypeRef &actual)
        {
            if (declared.kind == core::BuiltinTypeKind::Unknown)
            {
                auto out = actual;
                out.structRef = out.structRef || declared.structRef;
                return out;
            }

            if (declared.pointerDepth > 0)
            {
                if (actual.pointerDepth == declared.pointerDepth)
                {
                    const auto declaredPointee = declared.pointeeType();
                    const auto actualPointee = actual.pointeeType();
                    if (declaredPointee.kind == core::BuiltinTypeKind::Unknown || isLikelyTemplatePlaceholderType(declaredPointee))
                    {
                        auto out = actual;
                        out.structRef = out.structRef || declared.structRef;
                        return out;
                    }
                    const auto specializedPointee = specializePlaceholderType(declaredPointee, actualPointee);
                    auto out = actual;
                    out.kind = specializedPointee.kind;
                    out.name = specializedPointee.name;
                    out.elementKind = specializedPointee.elementKind;
                    out.elementName = specializedPointee.elementName;
                    out.elementType = specializedPointee.elementType;
                    out.keyType = specializedPointee.keyType;
                    out.valueType = specializedPointee.valueType;
                    out.genericArguments = specializedPointee.genericArguments;
                    out.pointerDepth = actual.pointerDepth;
                    out.structRef = out.structRef || declared.structRef;
                    return out;
                }

                if (declared.pointerDepth == 1 && actual.isArray())
                {
                    const auto declaredPointee = declared.pointeeType();
                    const auto actualElement = actual.arrayElementType();
                    if (declaredPointee.kind == core::BuiltinTypeKind::Unknown || isLikelyTemplatePlaceholderType(declaredPointee))
                    {
                        auto out = actualElement;
                        out.pointerDepth = 1;
                        out.structRef = out.structRef || declared.structRef;
                        return out;
                    }

                    const auto specializedPointee = specializePlaceholderType(declaredPointee, actualElement);
                    auto out = specializedPointee;
                    out.pointerDepth += 1;
                    out.structRef = out.structRef || declared.structRef;
                    return out;
                }
            }

            if (isLikelyTemplatePlaceholderType(declared))
            {
                auto out = actual;
                out.pointerDepth += declared.pointerDepth;
                out.structRef = out.structRef || declared.structRef;
                return out;
            }
            if (declared.kind == core::BuiltinTypeKind::Class && actual.kind == core::BuiltinTypeKind::Class)
            {
                const std::string declaredFamily = canonicalClassFamilyName(declared.name);
                const std::string actualFamily = canonicalClassFamilyName(actual.name);
                if (declaredFamily == actualFamily &&
                    !declared.genericArguments.empty() &&
                    declared.genericArguments.size() == actual.genericArguments.size())
                {
                    auto out = declared;
                    out.name = actual.name;
                    out.genericArguments.clear();
                    out.genericArguments.reserve(declared.genericArguments.size());
                    for (std::size_t i = 0; i < declared.genericArguments.size(); ++i)
                        out.genericArguments.push_back(specializePlaceholderType(declared.genericArguments[i], actual.genericArguments[i]));
                    out.structRef = out.structRef || actual.structRef;
                    return out;
                }
            }
            if (declared.isMap() && actual.isMap())
            {
                auto key = specializePlaceholderType(declared.mapKeyType(), actual.mapKeyType());
                auto value = specializePlaceholderType(declared.mapValueType(), actual.mapValueType());
                auto out = declared;
                out.keyType = std::make_shared<core::TypeRef>(key);
                out.valueType = std::make_shared<core::TypeRef>(value);
                return out;
            }
            if (declared.isArray() && actual.isArray())
            {
                auto out = declared;
                const auto elem = specializePlaceholderType(declared.arrayElementType(), actual.arrayElementType());
                out.elementKind = elem.kind;
                out.elementName = elem.name;
                out.elementType = std::make_shared<core::TypeRef>(elem);
                if (!out.hasArraySize && actual.hasArraySize)
                {
                    out.hasArraySize = actual.hasArraySize;
                    out.arraySize = actual.arraySize;
                }
                return out;
            }
            return declared;
        }

        // Function: concretizeClassTypeName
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
        [[nodiscard]] std::string concretizeClassTypeName(const core::TypeRef &type)
        {
            if (type.kind != core::BuiltinTypeKind::Class)
                return type.name;
            if (type.genericArguments.empty())
                return type.name;
            if (type.name.find('<') != std::string::npos)
                return type.name;
            std::string out = type.name + "<";
            for (std::size_t i = 0; i < type.genericArguments.size(); ++i)
            {
                if (i != 0)
                    out += ", ";
                out += core::toString(type.genericArguments[i]);
            }
            out += ">";
            return out;
        }

        // Function: specializeUnknownType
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
        [[nodiscard]] core::TypeRef specializeUnknownType(const core::TypeRef &declared, const core::TypeRef &actual)
        {
            return specializePlaceholderType(declared, actual);
        }

        // Function: containsUnresolvedAny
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
        [[nodiscard]] bool containsUnresolvedAny(const core::TypeRef &type)
        {
            if (type.kind == core::BuiltinTypeKind::Unknown)
                return true;
            if (type.isArray())
                return containsUnresolvedAny(type.arrayElementType());
            if (type.isMap())
                return containsUnresolvedAny(type.mapKeyType()) || containsUnresolvedAny(type.mapValueType());
            return false;
        }

        // Function: parameterListHasDeferredAny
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
        [[nodiscard]] bool parameterListHasDeferredAny(const std::vector<ast::Parameter> &parameters)
        {
            return std::any_of(parameters.begin(), parameters.end(), [](const ast::Parameter &param)
                               { return !param.isVariadic && containsUnresolvedAny(param.type); });
        }

        // Function: functionHasDeferredAny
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
        [[nodiscard]] bool functionHasDeferredAny(const ast::FunctionDecl &function)
        {
            return parameterListHasDeferredAny(function.parameters) || containsUnresolvedAny(function.returnType);
        }

        [[nodiscard]] bool containsNamedTemplateParameter(const core::TypeRef &type,
                                                         const std::unordered_set<std::string> &templateParameters)
        {
            if (type.kind == core::BuiltinTypeKind::Class && templateParameters.contains(type.name))
                return true;
            if (type.isArray())
                return containsNamedTemplateParameter(type.arrayElementType(), templateParameters);
            if (type.isMap())
                return containsNamedTemplateParameter(type.mapKeyType(), templateParameters) || containsNamedTemplateParameter(type.mapValueType(), templateParameters);
            for (const auto &arg : type.genericArguments)
                if (containsNamedTemplateParameter(arg, templateParameters))
                    return true;
            return false;
        }

        // Function: exportConcreteTypeHint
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
        [[nodiscard]] std::string exportConcreteTypeHint(const std::string &what)
        {
            return what + " must use concrete ABI-visible types; '?' and template parameters are not allowed across export/import boundaries";
        }

        // Function: isEncodedTypeChainingQuery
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
        [[nodiscard]] bool isEncodedTypeChainingQuery(const std::string &name)
        {
            return name.rfind("__rail_type_chain__|", 0) == 0;
        }

        // Function: splitTypeChainingQuery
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
        [[nodiscard]] std::vector<std::string> splitTypeChainingQuery(const std::string &encoded)
        {
            std::vector<std::string> parts;
            if (!isEncodedTypeChainingQuery(encoded))
                return parts;
            std::size_t start = std::string("__rail_type_chain__|").size();
            while (start <= encoded.size())
            {
                const auto end = encoded.find('|', start);
                if (end == std::string::npos)
                {
                    parts.push_back(encoded.substr(start));
                    break;
                }
                parts.push_back(encoded.substr(start, end - start));
                start = end + 1;
            }
            return parts;
        }

        // Function: variadicArgumentMatchesConstraint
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
        [[nodiscard]] bool variadicArgumentMatchesConstraint(const core::TypeRef &constraint, const core::TypeRef &actual)
        {
            if (constraint.kind == core::BuiltinTypeKind::Unknown && !constraint.isArray() && !constraint.isMap() && constraint.pointerDepth == 0 && !constraint.structRef)
                return true;

            if (isStructRefPlaceholderType(constraint))
            {
                if (constraint.pointerDepth == 0)
                    return actual.kind == core::BuiltinTypeKind::Class;

                if (actual.pointerDepth != constraint.pointerDepth)
                    return false;

                auto pointee = actual;
                while (pointee.pointerDepth > 0)
                    pointee = pointee.pointeeType();
                return pointee.kind == core::BuiltinTypeKind::Class;
            }

            if (constraint.isPointer() && actual.isArray())
            {
                const auto expected = specializePlaceholderType(constraint, actual);
                auto adaptedActual = actual.arrayElementType();
                adaptedActual.pointerDepth = 1;
                adaptedActual = specializePlaceholderType(adaptedActual, expected);
                return core::isImplicitlyConvertible(adaptedActual, expected);
            }

            auto expected = specializePlaceholderType(constraint, actual);
            auto adaptedActual = specializePlaceholderType(actual, expected);
            return core::isImplicitlyConvertible(adaptedActual, expected);
        }

        // Function: scopeContainsName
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
        [[nodiscard]] bool scopeContainsName(const std::vector<std::unordered_set<std::string>> &scopes, const std::string &name)
        {
            for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
            {
                if (it->contains(name))
                    return true;
            }
            return false;
        }

        void collectCaptureUsesInExpr(const ast::Expr &expr,
                                      const std::unordered_set<std::string> &candidateNames,
                                      std::vector<std::unordered_set<std::string>> &localScopes,
                                      std::unordered_set<std::string> &captures);
        void collectCaptureUsesInStmt(const ast::Stmt &stmt,
                                      const std::unordered_set<std::string> &candidateNames,
                                      std::vector<std::unordered_set<std::string>> &localScopes,
                                      std::unordered_set<std::string> &captures);
        void collectCaptureUsesInBlock(const ast::BlockStmt &block,
                                       const std::unordered_set<std::string> &candidateNames,
                                       std::vector<std::unordered_set<std::string>> &localScopes,
                                       std::unordered_set<std::string> &captures)
        {
            localScopes.emplace_back();
            for (const auto &stmt : block.statements)
                collectCaptureUsesInStmt(*stmt, candidateNames, localScopes, captures);
            localScopes.pop_back();
        }

        void collectCaptureUsesInExpr(const ast::Expr &expr,
                                      const std::unordered_set<std::string> &candidateNames,
                                      std::vector<std::unordered_set<std::string>> &localScopes,
                                      std::unordered_set<std::string> &captures)
        {
            if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
            {
                if (candidateNames.contains(variable->name) && !scopeContainsName(localScopes, variable->name))
                    captures.insert(variable->name);
                return;
            }
            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
                return collectCaptureUsesInExpr(*paren->operand, candidateNames, localScopes, captures);
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
                return collectCaptureUsesInExpr(*unary->operand, candidateNames, localScopes, captures);
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*binary->left, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*binary->right, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*ternary->condition, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*ternary->thenExpr, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*ternary->elseExpr, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*ifExpr->condition, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*ifExpr->thenExpr, candidateNames, localScopes, captures);
                if (ifExpr->elseExpr)
                    collectCaptureUsesInExpr(*ifExpr->elseExpr, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                for (const auto &arg : call->arguments)
                    collectCaptureUsesInExpr(*arg, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*index->object, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*index->index, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
                return collectCaptureUsesInExpr(*member->object, candidateNames, localScopes, captures);
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*method->object, candidateNames, localScopes, captures);
                for (const auto &arg : method->arguments)
                    collectCaptureUsesInExpr(*arg, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
            {
                for (const auto &element : array->elements)
                    collectCaptureUsesInExpr(*element, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*entry->key, candidateNames, localScopes, captures);
                if (entry->value)
                    collectCaptureUsesInExpr(*entry->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
            {
                for (const auto &entry : map->entries)
                    collectCaptureUsesInExpr(*entry, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
                return collectCaptureUsesInExpr(*cast->operand, candidateNames, localScopes, captures);
            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
                return collectCaptureUsesInExpr(*sizeExpr->object, candidateNames, localScopes, captures);
            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*push->array, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*push->value, candidateNames, localScopes, captures);
                if (push->index)
                    collectCaptureUsesInExpr(*push->index, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*insert->array, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*insert->index, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*insert->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*setExpr->array, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*setExpr->index, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*setExpr->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*remove->array, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*remove->index, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
                return collectCaptureUsesInExpr(*pop->array, candidateNames, localScopes, captures);
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                for (const auto &arg : builtin->arguments)
                    collectCaptureUsesInExpr(*arg, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            {
                for (const auto &arg : ctor->arguments)
                    collectCaptureUsesInExpr(*arg, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
            {
                collectCaptureUsesInExpr(*aggregate->object, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*aggregate->value, candidateNames, localScopes, captures);
                return;
            }
        }

        void collectCaptureUsesInStmt(const ast::Stmt &stmt,
                                      const std::unordered_set<std::string> &candidateNames,
                                      std::vector<std::unordered_set<std::string>> &localScopes,
                                      std::unordered_set<std::string> &captures)
        {
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
                return collectCaptureUsesInBlock(*block, candidateNames, localScopes, captures);
            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                for (const auto &sub : group->statements)
                    collectCaptureUsesInStmt(*sub, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
            {
                if (variable->initializer)
                    collectCaptureUsesInExpr(*variable->initializer, candidateNames, localScopes, captures);
                localScopes.back().insert(variable->name);
                return;
            }
            if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
            {
                if (candidateNames.contains(assignment->name) && !scopeContainsName(localScopes, assignment->name))
                    captures.insert(assignment->name);
                collectCaptureUsesInExpr(*assignment->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
            {
                collectCaptureUsesInExpr(*memberAssign->object, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*memberAssign->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *derefAssign = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
            {
                collectCaptureUsesInExpr(*derefAssign->pointer, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*derefAssign->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
            {
                if (ret->value)
                    collectCaptureUsesInExpr(*ret->value, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
                return collectCaptureUsesInExpr(*exprStmt->expr, candidateNames, localScopes, captures);
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                collectCaptureUsesInExpr(*ifStmt->condition, candidateNames, localScopes, captures);
                collectCaptureUsesInBlock(*ifStmt->thenBlock, candidateNames, localScopes, captures);
                if (ifStmt->elseBranch)
                    collectCaptureUsesInStmt(*ifStmt->elseBranch, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
            {
                collectCaptureUsesInExpr(*whileStmt->condition, candidateNames, localScopes, captures);
                collectCaptureUsesInBlock(*whileStmt->body, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *doWhile = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
            {
                collectCaptureUsesInBlock(*doWhile->body, candidateNames, localScopes, captures);
                collectCaptureUsesInExpr(*doWhile->condition, candidateNames, localScopes, captures);
                return;
            }
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
            {
                localScopes.emplace_back();
                if (forStmt->initializer)
                    collectCaptureUsesInStmt(*forStmt->initializer, candidateNames, localScopes, captures);
                if (forStmt->condition)
                    collectCaptureUsesInExpr(*forStmt->condition, candidateNames, localScopes, captures);
                if (forStmt->increment)
                    collectCaptureUsesInStmt(*forStmt->increment, candidateNames, localScopes, captures);
                collectCaptureUsesInBlock(*forStmt->body, candidateNames, localScopes, captures);
                localScopes.pop_back();
                return;
            }
            if (const auto *local = dynamic_cast<const ast::LocalFunctionDeclStmt *>(&stmt))
            {
                localScopes.back().insert(local->name);
                return;
            }
        }

        // Function: findHiddenCaptureName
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
        [[nodiscard]] std::optional<std::string> findHiddenCaptureName(const std::vector<LocalFunctionCapture> &captures, const std::string &outerName)
        {
            for (const auto &capture : captures)
            {
                if (capture.outerName == outerName)
                    return capture.hiddenParamName;
            }
            return std::nullopt;
        }

        // Function: rewriteCaptureExpr
        // Area: semantic analysis and symbol resolution.
        // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
        // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
        // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
        // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
        // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
        // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
        // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
        // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
        // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
        // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
        // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
        // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
        // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
        void rewriteCaptureExpr(std::unique_ptr<ast::Expr> &expr, const std::vector<LocalFunctionCapture> &captures);
        // Function: rewriteCaptureStmt
        // Area: semantic analysis and symbol resolution.
        // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
        // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
        // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
        // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
        // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
        // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
        // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
        // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
        // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
        // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
        // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
        // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
        // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
        // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
        // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
        void rewriteCaptureStmt(std::unique_ptr<ast::Stmt> &stmt, const std::vector<LocalFunctionCapture> &captures);
        // Function: rewriteCaptureBlock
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
        void rewriteCaptureBlock(std::unique_ptr<ast::BlockStmt> &block, const std::vector<LocalFunctionCapture> &captures)
        {
            if (!block)
                return;
            for (auto &stmt : block->statements)
                rewriteCaptureStmt(stmt, captures);
        }

        // Function: rewriteCaptureExpr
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
        void rewriteCaptureExpr(std::unique_ptr<ast::Expr> &expr, const std::vector<LocalFunctionCapture> &captures)
        {
            if (!expr)
                return;
            if (auto *variable = dynamic_cast<ast::VariableExpr *>(expr.get()))
            {
                if (const auto hidden = findHiddenCaptureName(captures, variable->name))
                {
                    auto ptrVar = std::make_unique<ast::VariableExpr>();
                    ptrVar->location = variable->location;
                    ptrVar->name = *hidden;
                    auto deref = std::make_unique<ast::UnaryExpr>();
                    deref->location = variable->location;
                    deref->op = '*';
                    deref->operand = std::move(ptrVar);
                    expr = std::move(deref);
                }
                return;
            }
            if (auto *paren = dynamic_cast<ast::ParenExpr *>(expr.get()))
                return rewriteCaptureExpr(paren->operand, captures);
            if (auto *unary = dynamic_cast<ast::UnaryExpr *>(expr.get()))
                return rewriteCaptureExpr(unary->operand, captures);
            if (auto *binary = dynamic_cast<ast::BinaryExpr *>(expr.get()))
            {
                rewriteCaptureExpr(binary->left, captures);
                rewriteCaptureExpr(binary->right, captures);
                return;
            }
            if (auto *ternary = dynamic_cast<ast::TernaryExpr *>(expr.get()))
            {
                rewriteCaptureExpr(ternary->condition, captures);
                rewriteCaptureExpr(ternary->thenExpr, captures);
                rewriteCaptureExpr(ternary->elseExpr, captures);
                return;
            }
            if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(expr.get()))
            {
                rewriteCaptureExpr(ifExpr->condition, captures);
                rewriteCaptureExpr(ifExpr->thenExpr, captures);
                if (ifExpr->elseExpr)
                    rewriteCaptureExpr(ifExpr->elseExpr, captures);
                return;
            }
            if (auto *call = dynamic_cast<ast::CallExpr *>(expr.get()))
            {
                for (auto &arg : call->arguments)
                    rewriteCaptureExpr(arg, captures);
                return;
            }
            if (auto *index = dynamic_cast<ast::IndexExpr *>(expr.get()))
            {
                rewriteCaptureExpr(index->object, captures);
                rewriteCaptureExpr(index->index, captures);
                return;
            }
            if (auto *member = dynamic_cast<ast::MemberExpr *>(expr.get()))
                return rewriteCaptureExpr(member->object, captures);
            if (auto *method = dynamic_cast<ast::MethodCallExpr *>(expr.get()))
            {
                rewriteCaptureExpr(method->object, captures);
                for (auto &arg : method->arguments)
                    rewriteCaptureExpr(arg, captures);
                return;
            }
            if (auto *array = dynamic_cast<ast::ArrayLiteralExpr *>(expr.get()))
            {
                for (auto &element : array->elements)
                    rewriteCaptureExpr(element, captures);
                return;
            }
            if (auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(expr.get()))
            {
                rewriteCaptureExpr(entry->key, captures);
                if (entry->value)
                    rewriteCaptureExpr(entry->value, captures);
                return;
            }
            if (auto *map = dynamic_cast<ast::MapLiteralExpr *>(expr.get()))
            {
                for (auto &entry : map->entries)
                {
                    rewriteCaptureExpr(entry->key, captures);
                    if (entry->value)
                        rewriteCaptureExpr(entry->value, captures);
                }
                return;
            }
            if (auto *cast = dynamic_cast<ast::CastExpr *>(expr.get()))
                return rewriteCaptureExpr(cast->operand, captures);
            if (auto *sizeExpr = dynamic_cast<ast::SizeExpr *>(expr.get()))
                return rewriteCaptureExpr(sizeExpr->object, captures);
            if (auto *push = dynamic_cast<ast::ArrayPushExpr *>(expr.get()))
            {
                rewriteCaptureExpr(push->array, captures);
                rewriteCaptureExpr(push->value, captures);
                if (push->index)
                    rewriteCaptureExpr(push->index, captures);
                return;
            }
            if (auto *insert = dynamic_cast<ast::ArrayInsertExpr *>(expr.get()))
            {
                rewriteCaptureExpr(insert->array, captures);
                rewriteCaptureExpr(insert->index, captures);
                rewriteCaptureExpr(insert->value, captures);
                return;
            }
            if (auto *setExpr = dynamic_cast<ast::ArraySetExpr *>(expr.get()))
            {
                rewriteCaptureExpr(setExpr->array, captures);
                rewriteCaptureExpr(setExpr->index, captures);
                rewriteCaptureExpr(setExpr->value, captures);
                return;
            }
            if (auto *remove = dynamic_cast<ast::ArrayRemoveExpr *>(expr.get()))
            {
                rewriteCaptureExpr(remove->array, captures);
                rewriteCaptureExpr(remove->index, captures);
                return;
            }
            if (auto *pop = dynamic_cast<ast::ArrayPopExpr *>(expr.get()))
                return rewriteCaptureExpr(pop->array, captures);
            if (auto *builtin = dynamic_cast<ast::BuiltinDataExpr *>(expr.get()))
            {
                for (auto &arg : builtin->arguments)
                    rewriteCaptureExpr(arg, captures);
                return;
            }
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(expr.get()))
            {
                for (auto &arg : ctor->arguments)
                    rewriteCaptureExpr(arg, captures);
                return;
            }
            if (auto *aggregate = dynamic_cast<ast::AggregateMemberInitExpr *>(expr.get()))
            {
                rewriteCaptureExpr(aggregate->object, captures);
                rewriteCaptureExpr(aggregate->value, captures);
                return;
            }
        }

        // Function: rewriteCaptureStmt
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
        void rewriteCaptureStmt(std::unique_ptr<ast::Stmt> &stmt, const std::vector<LocalFunctionCapture> &captures)
        {
            if (!stmt)
                return;
            if (auto *block = dynamic_cast<ast::BlockStmt *>(stmt.get()))
            {
                for (auto &sub : block->statements)
                    rewriteCaptureStmt(sub, captures);
                return;
            }
            if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(stmt.get()))
            {
                for (auto &sub : group->statements)
                    rewriteCaptureStmt(sub, captures);
                return;
            }
            if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(variable->initializer, captures);
                return;
            }
            if (auto *assignment = dynamic_cast<ast::AssignmentStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(assignment->value, captures);
                if (const auto hidden = findHiddenCaptureName(captures, assignment->name))
                {
                    auto out = std::make_unique<ast::DerefAssignmentStmt>();
                    out->location = assignment->location;
                    auto ptrVar = std::make_unique<ast::VariableExpr>();
                    ptrVar->location = assignment->location;
                    ptrVar->name = *hidden;
                    out->pointer = std::move(ptrVar);
                    out->value = std::move(assignment->value);
                    stmt = std::move(out);
                }
                return;
            }
            if (auto *memberAssign = dynamic_cast<ast::MemberAssignmentStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(memberAssign->object, captures);
                rewriteCaptureExpr(memberAssign->value, captures);
                return;
            }
            if (auto *derefAssign = dynamic_cast<ast::DerefAssignmentStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(derefAssign->pointer, captures);
                rewriteCaptureExpr(derefAssign->value, captures);
                return;
            }
            if (auto *ret = dynamic_cast<ast::ReturnStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(ret->value, captures);
                return;
            }
            if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(exprStmt->expr, captures);
                return;
            }
            if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(ifStmt->condition, captures);
                rewriteCaptureBlock(ifStmt->thenBlock, captures);
                rewriteCaptureStmt(ifStmt->elseBranch, captures);
                return;
            }
            if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(stmt.get()))
            {
                rewriteCaptureExpr(whileStmt->condition, captures);
                rewriteCaptureBlock(whileStmt->body, captures);
                return;
            }
            if (auto *doWhile = dynamic_cast<ast::DoWhileStmt *>(stmt.get()))
            {
                rewriteCaptureBlock(doWhile->body, captures);
                rewriteCaptureExpr(doWhile->condition, captures);
                return;
            }
            if (auto *forStmt = dynamic_cast<ast::ForStmt *>(stmt.get()))
            {
                rewriteCaptureStmt(forStmt->initializer, captures);
                rewriteCaptureExpr(forStmt->condition, captures);
                rewriteCaptureStmt(forStmt->increment, captures);
                rewriteCaptureBlock(forStmt->body, captures);
                return;
            }
        }

        // Function: isMapKeyHashable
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
        [[nodiscard]] bool isMapKeyHashable(const core::TypeRef &type)
        {
            return type.kind != core::BuiltinTypeKind::Void && type.kind != core::BuiltinTypeKind::TypeQuery;
        }

        // Function: isMapKeyComparable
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
        [[nodiscard]] bool isMapKeyComparable(const core::TypeRef &type)
        {
            return type.kind != core::BuiltinTypeKind::Void && type.kind != core::BuiltinTypeKind::TypeQuery;
        }
        // Function: canAccessPrivateMember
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
        [[nodiscard]] bool canAccessPrivateMember(const ClassSymbol *currentClass, const ClassSymbol &targetClass)
        {
            if (currentClass == nullptr)
                return false;
            return canonicalClassFamilyName(currentClass->name) == canonicalClassFamilyName(targetClass.name);
        }

        [[nodiscard]] bool canAccessFileScopedDeclaration(bool isPrivate,
                                                          const std::string &sourceFile,
                                                          const core::SourceLocation &location)
        {
            const auto normalizeFileIdentity = [](const std::string &text) -> std::string
            {
                if (text.empty())
                    return {};
                return std::filesystem::path(text).lexically_normal().string();
            };

            const auto sameFile = [&](const std::string &a, const std::string &b) -> bool
            {
                if (a == b)
                    return true;
                if (a.empty() || b.empty())
                    return false;
                return normalizeFileIdentity(a) == normalizeFileIdentity(b);
            };

            if (!isPrivate || sameFile(sourceFile, location.file))
                return true;
            if (g_fileVisibilityProgram != nullptr)
            {
                const auto moduleNameForFile = [&](const std::string &file) -> std::optional<std::string>
                {
                    if (file.empty())
                        return std::nullopt;
                    if (const auto it = g_fileVisibilityProgram->imports.moduleNamesByFile.find(file);
                        it != g_fileVisibilityProgram->imports.moduleNamesByFile.end() && !it->second.empty())
                    {
                        return it->second;
                    }

                    const std::string normalizedFile = normalizeFileIdentity(file);
                    for (const auto &[key, moduleName] : g_fileVisibilityProgram->imports.moduleNamesByFile)
                    {
                        if (moduleName.empty())
                            continue;
                        if (sameFile(key, normalizedFile))
                            return moduleName;
                    }
                    return std::nullopt;
                };

                if (const auto sourceModule = moduleNameForFile(sourceFile); sourceModule.has_value())
                {
                    if (const auto targetModule = moduleNameForFile(location.file);
                        targetModule.has_value() && *sourceModule == *targetModule)
                    {
                        return true;
                    }
                }

                const auto visibleFilesFor = [&](const std::string &file) -> const std::vector<std::string> *
                {
                    if (const auto it = g_fileVisibilityProgram->imports.privateImportVisibleFilesByFile.find(file);
                        it != g_fileVisibilityProgram->imports.privateImportVisibleFilesByFile.end())
                    {
                        return &it->second;
                    }
                    const std::string normalizedFile = normalizeFileIdentity(file);
                    for (const auto &[key, visible] : g_fileVisibilityProgram->imports.privateImportVisibleFilesByFile)
                    {
                        if (sameFile(key, normalizedFile))
                            return &visible;
                    }
                    return nullptr;
                };

                if (const auto visible = visibleFilesFor(location.file); visible != nullptr)
                {
                    for (const auto &allowed : *visible)
                    {
                        if (sameFile(allowed, sourceFile))
                            return true;
                    }
                }
            }
            return false;
        }

        void inheritTemplateArgumentVisibility(ast::Program &program,
                                               const core::TypeRef &type,
                                               const std::string &targetFile)
        {
            if (targetFile.empty())
                return;

            // Function: std::function<void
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
            std::function<void(const core::TypeRef &)> visitType = [&](const core::TypeRef &current)
            {
                for (const auto &arg : current.genericArguments)
                    visitType(arg);

                if (current.elementType)
                    visitType(*current.elementType);
                if (current.keyType)
                    visitType(*current.keyType);
                if (current.valueType)
                    visitType(*current.valueType);

                if (current.kind != core::BuiltinTypeKind::Class || current.name.empty())
                    return;

                const std::string family = canonicalClassFamilyName(current.name);
                if (family.empty())
                    return;

                std::optional<std::string> sourceFile;
                for (const auto &decl : program.declarations)
                {
                    if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(decl.get()))
                    {
                        if (canonicalClassFamilyName(klass->name) == family)
                        {
                            sourceFile = klass->location.file;
                            break;
                        }
                    }
                    else if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(decl.get()))
                    {
                        if (canonicalClassFamilyName(tmpl->name) == family)
                        {
                            sourceFile = tmpl->location.file;
                            break;
                        }
                    }
                    else if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(decl.get()))
                    {
                        if (canonicalClassFamilyName(alias->name) == family)
                        {
                            sourceFile = alias->location.file;
                            break;
                        }
                    }
                }

                if (!sourceFile || sourceFile->empty() || *sourceFile == targetFile)
                    return;

                auto &dest = program.imports.privateImportVisibleFilesByFile[targetFile];
                const auto addVisible = [&](const std::string &visibleFile)
                {
                    if (visibleFile.empty())
                        return;
                    if (std::find(dest.begin(), dest.end(), visibleFile) == dest.end())
                        dest.push_back(visibleFile);
                };

                addVisible(*sourceFile);
                if (const auto it = program.imports.privateImportVisibleFilesByFile.find(*sourceFile);
                    it != program.imports.privateImportVisibleFilesByFile.end())
                {
                    for (const auto &visibleFile : it->second)
                        addVisible(visibleFile);
                }
            };

            visitType(type);
        }

        // Function: hasAnnotation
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
        [[nodiscard]] bool hasAnnotation(const std::vector<ast::Annotation> &annotations, const std::string &name)
        {
            for (const auto &ann : annotations)
                if (ann.name == name)
                    return true;
            return false;
        }

        // Function: hasAnnotation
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
        [[nodiscard]] bool hasAnnotation(const std::vector<ast::Annotation> &annotations, const std::string &name, const std::string &argument)
        {
            for (const auto &ann : annotations)
                if (ann.name == name && ann.argument == argument)
                    return true;
            return false;
        }

        // Function: hasGatedAnnotation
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
        [[nodiscard]] bool hasGatedAnnotation(const std::vector<ast::Annotation> &annotations, const std::string &name)
        {
            for (const auto &ann : annotations)
                if (ann.name == name)
                    return true;
            return false;
        }

        // Function: hasStrictReturnAnnotation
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
        [[nodiscard]] bool hasStrictReturnAnnotation(const std::vector<ast::Annotation> &annotations)
        {
            return hasAnnotation(annotations, "StrictReturn");
        }

        // Function: hasSafeAnnotation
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
        [[nodiscard]] bool hasSafeAnnotation(const std::vector<ast::Annotation> &annotations)
        {
            return hasAnnotation(annotations, "Safe");
        }

        // Function: hasEntryAnnotation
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
        [[nodiscard]] bool hasEntryAnnotation(const std::vector<ast::Annotation> &annotations)
        {
            return hasAnnotation(annotations, "entry");
        }

        // Function: annotationArgument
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
        [[nodiscard]] std::string annotationArgument(const std::vector<ast::Annotation> &annotations, const std::string &name)
        {
            for (const auto &ann : annotations)
                if (ann.name == name)
                    return ann.argument;
            return {};
        }

        [[nodiscard]] std::string annotationWarningMessage(const std::vector<ast::Annotation> &annotations,
                                                           const std::unordered_set<std::string> &enabledWarnings)
        {
            for (const auto &ann : annotations)
            {
                if (ann.name != "Warning")
                    continue;
                if (!ann.secondaryArgument.empty())
                {
                    if (enabledWarnings.contains(ann.argument))
                        return ann.secondaryArgument;
                    continue;
                }
                return ann.argument;
            }
            return {};
        }

        [[nodiscard]] std::vector<std::string> annotationUseWarnings(const std::string &name,
                                                                     const std::vector<ast::Annotation> &annotations,
                                                                     const std::unordered_set<std::string> &enabledWarnings)
        {
            (void)enabledWarnings;
            std::vector<std::string> messages;
            const auto appendSimple = [&](const std::string &annName, const std::string &message)
            {
                if (hasAnnotation(annotations, annName))
                    messages.push_back(message);
            };
            const auto appendWithArgument = [&](const std::string &annName, const std::string &fallback)
            {
                for (const auto &ann : annotations)
                {
                    if (ann.name != annName)
                        continue;
                    messages.push_back(ann.argument.empty() ? fallback : ann.argument);
                }
            };

            appendSimple("Experimental", "call to experimental function '" + name + "'");
            appendSimple("Unsafe", "call to unsafe function '" + name + "'");
            appendWithArgument("Experimental", "call to experimental function '" + name + "'");
            appendWithArgument("Unsafe", "call to unsafe function '" + name + "'");

            return messages;
        }

        void emitFunctionWarnings(const core::SourceLocation &location,
                                  const std::string &name,
                                  bool deprecated,
                                  bool unsafe,
                                  const std::string &customWarning,
                                  const std::vector<std::string> &extraUseWarnings,
                                  const std::vector<ast::Annotation> *declAnnotations,
                                  const std::unordered_set<std::string> *enabledWarnings)
        {
            if (deprecated)
                core::emitWarning(location, "call to deprecated function '" + name + "'");
            if (unsafe)
                core::emitWarning(location, "call to unsafe function '" + name + "'");
            if (!customWarning.empty())
                core::emitWarning(location, customWarning);
            for (const auto &message : extraUseWarnings)
                core::emitWarning(location, message);
            if (declAnnotations != nullptr && enabledWarnings != nullptr)
            {
                for (const auto &message : annotationUseWarnings(name, *declAnnotations, *enabledWarnings))
                    core::emitWarning(location, message);
            }
        }

        [[nodiscard]] std::vector<std::string> classAnnotationUseWarnings(const std::string &name,
                                                                          const std::vector<ast::Annotation> &annotations,
                                                                          const std::unordered_set<std::string> &enabledWarnings)
        {
            (void)enabledWarnings;
            std::vector<std::string> messages;
            const auto appendSimple = [&](const std::string &annName, const std::string &message)
            {
                if (hasAnnotation(annotations, annName))
                    messages.push_back(message);
            };
            const auto appendWithArgument = [&](const std::string &annName, const std::string &fallback)
            {
                for (const auto &ann : annotations)
                {
                    if (ann.name != annName)
                        continue;
                    messages.push_back(ann.argument.empty() ? fallback : ann.argument);
                }
            };

            appendSimple("Experimental", "use of experimental type '" + name + "'");
            appendSimple("Unsafe", "use of unsafe type '" + name + "'");
            appendSimple("Todo", "TODO annotation on type '" + name + "'");
            appendSimple("Review", "review requested for type '" + name + "'");
            appendSimple("Audit", "audit requested for type '" + name + "'");
            appendSimple("Notice", "notice annotation on type '" + name + "'");
            appendSimple("Trace", "trace annotation on type '" + name + "'");

            appendWithArgument("Todo", "TODO annotation on type '" + name + "'");
            appendWithArgument("Review", "review requested for type '" + name + "'");
            appendWithArgument("Audit", "audit requested for type '" + name + "'");
            appendWithArgument("Notice", "notice annotation on type '" + name + "'");
            appendWithArgument("Trace", "trace annotation on type '" + name + "'");

            return messages;
        }

        [[nodiscard]] bool bodyNeedsMissingReturnDiagnostic(const core::TypeRef &returnType,
                                                            const ast::BlockStmt &body,
                                                            const std::vector<ast::Annotation> &annotations)
        {
            if (returnType.isVoid() || returnType.kind == core::BuiltinTypeKind::Unknown)
                return false;
            if (body.statements.empty())
                return hasStrictReturnAnnotation(annotations);
            if (hasStrictReturnAnnotation(annotations))
                return !statementAlwaysReturns(body);
            return !statementContainsReturn(body);
        }

        void emitMissingReturnDiagnostic(const core::SourceLocation &location,
                                         const core::TypeRef &returnType,
                                         const std::vector<ast::Annotation> &annotations,
                                         bool warningsAsErrors)
        {
            const std::string message = "control reaches end of non-void function returning " + core::toString(returnType);
            const std::string hint = "add an explicit return on every reachable path";
            if (warningsAsErrors || hasStrictReturnAnnotation(annotations))
                core::throwDiagnostic(location, message, hint);
            core::emitWarning(location, message, hint);
        }

        [[nodiscard]] std::vector<std::string> annotationDeclarationWarnings(const std::string &name,
                                                                             const std::vector<ast::Annotation> &annotations)
        {
            std::vector<std::string> messages;
            const auto appendSimple = [&](const std::string &annName, const std::string &message)
            {
                if (hasAnnotation(annotations, annName))
                    messages.push_back(message);
            };
            const auto appendWithArgument = [&](const std::string &annName, const std::string &fallback)
            {
                for (const auto &ann : annotations)
                {
                    if (ann.name != annName)
                        continue;
                    messages.push_back(ann.argument.empty() ? fallback : ann.argument);
                }
            };

            appendSimple("Todo", "TODO annotation on '" + name + "'");
            appendSimple("Review", "review requested for '" + name + "'");
            appendSimple("Audit", "audit requested for '" + name + "'");
            appendSimple("Notice", "notice annotation on '" + name + "'");
            appendSimple("Trace", "trace annotation on '" + name + "'");

            appendWithArgument("Todo", "TODO annotation on '" + name + "'");
            appendWithArgument("Review", "review requested for '" + name + "'");
            appendWithArgument("Audit", "audit requested for '" + name + "'");
            appendWithArgument("Notice", "notice annotation on '" + name + "'");
            appendWithArgument("Trace", "trace annotation on '" + name + "'");

            return messages;
        }

        // Function: renderTemplateTypeKey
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
        [[nodiscard]] std::string renderTemplateTypeKey(const core::TypeRef &type)
        {
            return core::toString(type);
        }

        // Function: renderTemplateExprKey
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
        [[nodiscard]] std::string renderTemplateExprKey(const ast::Expr &expr)
        {
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
                return std::to_string(integer->value) + (integer->forceUnsigned ? "u" : "");
            if (const auto *dbl = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
            {
                std::ostringstream out;
                out << dbl->value;
                return out.str();
            }
            if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
                return boolean->value ? "true" : "false";
            if (const auto *stringLiteral = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
                return std::string("\"") + stringLiteral->value + "\"";
            if (const auto *character = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
                return std::string("'") + static_cast<char>(character->value) + "'";
            if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
                return variable->name;
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
                return std::string(1, unary->op) + renderTemplateExprKey(*unary->operand);
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
                return "(" + renderTemplateExprKey(*binary->left) + binary->op + renderTemplateExprKey(*binary->right) + ")";
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                std::string out = call->callee + "(";
                bool first = true;
                for (const auto &arg : call->templateArguments)
                {
                    if (!first)
                        out += ",";
                    first = false;
                    out += renderTemplateTypeKey(arg);
                }
                if (!call->templateArguments.empty() && !call->arguments.empty())
                    out += ";";
                for (const auto &arg : call->arguments)
                {
                    if (!first)
                        out += ",";
                    first = false;
                    out += renderTemplateExprKey(*arg);
                }
                out += ")";
                return out;
            }
            return expr.location.file + ":" + std::to_string(expr.location.line) + ":" + std::to_string(expr.location.column);
        }

        [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprWithTemplateSubst(const ast::Expr &expr,
                                                                            const std::unordered_map<std::string, const ast::Expr *> &replacements);
        [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmtWithTemplateSubst(const ast::Stmt &stmt,
                                                                            const std::unordered_map<std::string, const ast::Expr *> &replacements);
        [[nodiscard]] std::unique_ptr<ast::BlockStmt> cloneBlockWithTemplateSubst(const ast::BlockStmt &block,
                                                                                  const std::unordered_map<std::string, const ast::Expr *> &replacements)
        {
            auto out = std::make_unique<ast::BlockStmt>();
            out->location = block.location;
            for (const auto &statement : block.statements)
                out->statements.push_back(cloneStmtWithTemplateSubst(*statement, replacements));
            return out;
        }

        [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprWithTemplateSubst(const ast::Expr &expr,
                                                                            const std::unordered_map<std::string, const ast::Expr *> &replacements)
        {
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::IntegerLiteralExpr>(*integer);
                return out;
            }
            if (const auto *dbl = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::DoubleLiteralExpr>(*dbl);
                return out;
            }
            if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::BoolLiteralExpr>(*boolean);
                return out;
            }
            if (const auto *stringLiteral = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::StringLiteralExpr>(*stringLiteral);
                return out;
            }
            if (const auto *interpolated = dynamic_cast<const ast::InterpolatedStringExpr *>(&expr))
            {
                auto out = std::make_unique<ast::InterpolatedStringExpr>();
                out->location = interpolated->location;
                out->inferredType = interpolated->inferredType;
                out->textSegments = interpolated->textSegments;
                for (const auto &item : interpolated->expressions)
                    out->expressions.push_back(cloneExprWithTemplateSubst(*item, replacements));
                return out;
            }
            if (const auto *character = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::CharLiteralExpr>(*character);
                return out;
            }
            if (const auto *nullLiteral = dynamic_cast<const ast::NullLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::NullLiteralExpr>(*nullLiteral);
                return out;
            }
            if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
            {
                auto out = std::make_unique<ast::CastExpr>();
                out->location = cast->location;
                out->inferredType = cast->inferredType;
                out->targetType = cast->targetType;
                out->operand = cloneExprWithTemplateSubst(*cast->operand, replacements);
                return out;
            }
            if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayLiteralExpr>();
                out->location = array->location;
                out->inferredType = array->inferredType;
                for (const auto &element : array->elements)
                    out->elements.push_back(cloneExprWithTemplateSubst(*element, replacements));
                return out;
            }
            if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MapEntryLiteralExpr>();
                out->location = entry->location;
                out->inferredType = entry->inferredType;
                out->key = cloneExprWithTemplateSubst(*entry->key, replacements);
                if (entry->value)
                    out->value = cloneExprWithTemplateSubst(*entry->value, replacements);
                return out;
            }
            if (const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MapLiteralExpr>();
                out->location = map->location;
                out->inferredType = map->inferredType;
                for (const auto &entry : map->entries)
                {
                    auto cloned = std::make_unique<ast::MapEntryLiteralExpr>();
                    cloned->location = entry->location;
                    cloned->inferredType = entry->inferredType;
                    cloned->key = cloneExprWithTemplateSubst(*entry->key, replacements);
                    if (entry->value)
                        cloned->value = cloneExprWithTemplateSubst(*entry->value, replacements);
                    out->entries.push_back(std::move(cloned));
                }
                return out;
            }
            if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
            {
                if (const auto it = replacements.find(variable->name); it != replacements.end())
                    return cloneExprWithTemplateSubst(*it->second, {});
                auto out = std::make_unique<ast::VariableExpr>(*variable);
                return out;
            }
            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ParenExpr>();
                out->location = paren->location;
                out->inferredType = paren->inferredType;
                out->preferVariadicCount = paren->preferVariadicCount;
                out->operand = cloneExprWithTemplateSubst(*paren->operand, replacements);
                return out;
            }
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::UnaryExpr>();
                out->location = unary->location;
                out->inferredType = unary->inferredType;
                out->op = unary->op;
                out->operand = cloneExprWithTemplateSubst(*unary->operand, replacements);
                return out;
            }
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::BinaryExpr>();
                out->location = binary->location;
                out->inferredType = binary->inferredType;
                out->op = binary->op;
                out->left = cloneExprWithTemplateSubst(*binary->left, replacements);
                out->right = cloneExprWithTemplateSubst(*binary->right, replacements);
                return out;
            }
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::TernaryExpr>();
                out->location = ternary->location;
                out->inferredType = ternary->inferredType;
                out->condition = cloneExprWithTemplateSubst(*ternary->condition, replacements);
                out->thenExpr = cloneExprWithTemplateSubst(*ternary->thenExpr, replacements);
                out->elseExpr = cloneExprWithTemplateSubst(*ternary->elseExpr, replacements);
                return out;
            }
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
            {
                auto out = std::make_unique<ast::IfExpr>();
                out->location = ifExpr->location;
                out->inferredType = ifExpr->inferredType;
                out->condition = cloneExprWithTemplateSubst(*ifExpr->condition, replacements);
                out->thenExpr = cloneExprWithTemplateSubst(*ifExpr->thenExpr, replacements);
                if (ifExpr->elseExpr)
                    out->elseExpr = cloneExprWithTemplateSubst(*ifExpr->elseExpr, replacements);
                return out;
            }
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::CallExpr>();
                out->location = call->location;
                out->inferredType = call->inferredType;
                out->callee = call->callee;
                out->templateArguments = call->templateArguments;
                for (const auto &arg : call->arguments)
                    out->arguments.push_back(cloneExprWithTemplateSubst(*arg, replacements));
                return out;
            }
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
            {
                auto out = std::make_unique<ast::IndexExpr>();
                out->location = index->location;
                out->inferredType = index->inferredType;
                out->object = cloneExprWithTemplateSubst(*index->object, replacements);
                out->index = cloneExprWithTemplateSubst(*index->index, replacements);
                return out;
            }
            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
            {
                auto out = std::make_unique<ast::SizeExpr>();
                out->location = sizeExpr->location;
                out->inferredType = sizeExpr->inferredType;
                out->object = cloneExprWithTemplateSubst(*sizeExpr->object, replacements);
                return out;
            }
            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayPushExpr>();
                out->location = push->location;
                out->inferredType = push->inferredType;
                out->array = cloneExprWithTemplateSubst(*push->array, replacements);
                out->value = cloneExprWithTemplateSubst(*push->value, replacements);
                if (push->index)
                    out->index = cloneExprWithTemplateSubst(*push->index, replacements);
                return out;
            }
            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayInsertExpr>();
                out->location = insert->location;
                out->inferredType = insert->inferredType;
                out->array = cloneExprWithTemplateSubst(*insert->array, replacements);
                out->index = cloneExprWithTemplateSubst(*insert->index, replacements);
                out->value = cloneExprWithTemplateSubst(*insert->value, replacements);
                return out;
            }
            if (const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArraySetExpr>();
                out->location = setExpr->location;
                out->inferredType = setExpr->inferredType;
                out->array = cloneExprWithTemplateSubst(*setExpr->array, replacements);
                out->index = cloneExprWithTemplateSubst(*setExpr->index, replacements);
                out->value = cloneExprWithTemplateSubst(*setExpr->value, replacements);
                return out;
            }
            if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayRemoveExpr>();
                out->location = remove->location;
                out->inferredType = remove->inferredType;
                out->array = cloneExprWithTemplateSubst(*remove->array, replacements);
                out->index = cloneExprWithTemplateSubst(*remove->index, replacements);
                return out;
            }
            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayPopExpr>();
                out->location = pop->location;
                out->inferredType = pop->inferredType;
                out->array = cloneExprWithTemplateSubst(*pop->array, replacements);
                return out;
            }
            if (const auto *variadicIndex = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicIndexExpr>(variadicIndex->name, cloneExprWithTemplateSubst(*variadicIndex->index, replacements));
                out->location = variadicIndex->location;
                out->inferredType = variadicIndex->inferredType;
                return out;
            }
            if (const auto *variadicSize = dynamic_cast<const ast::VariadicSizeExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicSizeExpr>(variadicSize->name);
                out->location = variadicSize->location;
                out->inferredType = variadicSize->inferredType;
                return out;
            }
            if (const auto *variadicForward = dynamic_cast<const ast::VariadicForwardExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicForwardExpr>(variadicForward->name);
                out->location = variadicForward->location;
                out->inferredType = variadicForward->inferredType;
                return out;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MemberExpr>();
                out->location = member->location;
                out->inferredType = member->inferredType;
                out->member = member->member;
                out->object = cloneExprWithTemplateSubst(*member->object, replacements);
                return out;
            }
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MethodCallExpr>();
                out->location = method->location;
                out->inferredType = method->inferredType;
                out->method = method->method;
                out->resolvedOverloadKey = method->resolvedOverloadKey;
                out->object = cloneExprWithTemplateSubst(*method->object, replacements);
                for (const auto &arg : method->arguments)
                    out->arguments.push_back(cloneExprWithTemplateSubst(*arg, replacements));
                return out;
            }
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                auto out = std::make_unique<ast::BuiltinDataExpr>();
                out->location = builtin->location;
                out->inferredType = builtin->inferredType;
                out->name = builtin->name;
                if (builtin->typeArgument)
                    out->typeArgument = *builtin->typeArgument;
                for (const auto &arg : builtin->arguments)
                    out->arguments.push_back(cloneExprWithTemplateSubst(*arg, replacements));
                return out;
            }
            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ConstructorCallExpr>();
                out->location = ctor->location;
                out->inferredType = ctor->inferredType;
                out->targetType = ctor->targetType;
                out->initializerMethod = ctor->initializerMethod;
                for (const auto &arg : ctor->arguments)
                    out->arguments.push_back(cloneExprWithTemplateSubst(*arg, replacements));
                return out;
            }
            if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
            {
                auto out = std::make_unique<ast::AggregateMemberInitExpr>();
                out->location = aggregate->location;
                out->inferredType = aggregate->inferredType;
                out->targetType = aggregate->targetType;
                out->member = aggregate->member;
                out->object = cloneExprWithTemplateSubst(*aggregate->object, replacements);
                out->value = cloneExprWithTemplateSubst(*aggregate->value, replacements);
                return out;
            }
            core::throwDiagnostic(expr.location, "unsupported template expression clone");
        }

        [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmtWithTemplateSubst(const ast::Stmt &stmt,
                                                                            const std::unordered_map<std::string, const ast::Expr *> &replacements)
        {
            if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::VariableDeclStmt>();
                out->location = variable->location;
                out->isMutable = variable->isMutable;
                out->hasExplicitType = variable->hasExplicitType;
                out->name = variable->name;
                out->type = variable->type;
                if (variable->initializer)
                    out->initializer = cloneExprWithTemplateSubst(*variable->initializer, replacements);
                return out;
            }
            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DeclGroupStmt>();
                out->location = group->location;
                for (const auto &item : group->statements)
                    out->statements.push_back(cloneStmtWithTemplateSubst(*item, replacements));
                return out;
            }
            if (const auto *localType = dynamic_cast<const ast::LocalTypeDeclStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::LocalTypeDeclStmt>();
                out->location = localType->location;
                out->loweredName = localType->loweredName;
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(localType->decl.get()))
                {
                    auto cloned = std::make_unique<ast::TypeTemplateDecl>();
                    cloned->location = tmpl->location;
                    cloned->name = tmpl->name;
                    cloned->templateParameters = tmpl->templateParameters;
                    cloned->isPrivate = tmpl->isPrivate;
                    cloned->requiresInitializer = tmpl->requiresInitializer;
                    cloned->noInlineInitializer = tmpl->noInlineInitializer;
                    cloned->annotations = tmpl->annotations;
                    cloned->indexField = tmpl->indexField;
                    for (const auto &field : tmpl->fields)
                    {
                        ast::FieldDecl fieldClone = field;
                        if (field.initializer != nullptr)
                            fieldClone.initializer = cloneExprWithTemplateSubst(*field.initializer, replacements).release();
                        cloned->fields.push_back(std::move(fieldClone));
                    }
                    for (const auto &method : tmpl->methods)
                    {
                        ast::MemberFunctionDecl methodClone;
                        methodClone.name = method.name;
                        methodClone.parameters = method.parameters;
                        methodClone.returnType = method.returnType;
                        methodClone.isStatic = method.isStatic;
                        methodClone.isPrivate = method.isPrivate;
                        methodClone.isExtern = method.isExtern;
                        methodClone.abi = method.abi;
                        methodClone.location = method.location;
                        methodClone.annotations = method.annotations;
                        if (method.body)
                            methodClone.body = cloneBlockWithTemplateSubst(*method.body, replacements);
                        cloned->methods.push_back(std::move(methodClone));
                    }
                    out->decl = std::move(cloned);
                }
                else if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(localType->decl.get()))
                {
                    auto cloned = std::make_unique<ast::ClassDecl>();
                    cloned->location = klass->location;
                    cloned->name = klass->name;
                    cloned->isPrivate = klass->isPrivate;
                    cloned->isStatic = klass->isStatic;
                    cloned->isGroup = klass->isGroup;
                    cloned->requiresInitializer = klass->requiresInitializer;
                    cloned->noInlineInitializer = klass->noInlineInitializer;
                    cloned->annotations = klass->annotations;
                    cloned->indexField = klass->indexField;
                    for (const auto &field : klass->fields)
                    {
                        ast::FieldDecl fieldClone = field;
                        if (field.initializer != nullptr)
                            fieldClone.initializer = cloneExprWithTemplateSubst(*field.initializer, replacements).release();
                        cloned->fields.push_back(std::move(fieldClone));
                    }
                    for (const auto &method : klass->methods)
                    {
                        ast::MemberFunctionDecl methodClone;
                        methodClone.name = method.name;
                        methodClone.parameters = method.parameters;
                        methodClone.returnType = method.returnType;
                        methodClone.isStatic = method.isStatic;
                        methodClone.isPrivate = method.isPrivate;
                        methodClone.isExtern = method.isExtern;
                        methodClone.abi = method.abi;
                        methodClone.location = method.location;
                        methodClone.annotations = method.annotations;
                        if (method.body)
                            methodClone.body = cloneBlockWithTemplateSubst(*method.body, replacements);
                        cloned->methods.push_back(std::move(methodClone));
                    }
                    out->decl = std::move(cloned);
                }
                return out;
            }
            if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::AssignmentStmt>();
                out->location = assignment->location;
                out->name = assignment->name;
                out->value = cloneExprWithTemplateSubst(*assignment->value, replacements);
                return out;
            }
            if (const auto *deref = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DerefAssignmentStmt>();
                out->location = deref->location;
                out->pointer = cloneExprWithTemplateSubst(*deref->pointer, replacements);
                out->value = cloneExprWithTemplateSubst(*deref->value, replacements);
                return out;
            }
            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ReturnStmt>();
                out->location = ret->location;
                if (ret->value)
                    out->value = cloneExprWithTemplateSubst(*ret->value, replacements);
                return out;
            }
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ExprStmt>();
                out->location = exprStmt->location;
                out->expr = cloneExprWithTemplateSubst(*exprStmt->expr, replacements);
                return out;
            }
            if (dynamic_cast<const ast::BreakStmt *>(&stmt) != nullptr)
            {
                auto out = std::make_unique<ast::BreakStmt>();
                out->location = stmt.location;
                return out;
            }
            if (dynamic_cast<const ast::ContinueStmt *>(&stmt) != nullptr)
            {
                auto out = std::make_unique<ast::ContinueStmt>();
                out->location = stmt.location;
                return out;
            }
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
                return cloneBlockWithTemplateSubst(*block, replacements);
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::IfStmt>();
                out->location = ifStmt->location;
                out->condition = cloneExprWithTemplateSubst(*ifStmt->condition, replacements);
                out->thenBlock = cloneBlockWithTemplateSubst(*ifStmt->thenBlock, replacements);
                if (ifStmt->elseBranch)
                    out->elseBranch = cloneStmtWithTemplateSubst(*ifStmt->elseBranch, replacements);
                return out;
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::WhileStmt>();
                out->location = whileStmt->location;
                out->condition = cloneExprWithTemplateSubst(*whileStmt->condition, replacements);
                out->body = cloneBlockWithTemplateSubst(*whileStmt->body, replacements);
                return out;
            }
            if (const auto *doWhile = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DoWhileStmt>();
                out->location = doWhile->location;
                out->body = cloneBlockWithTemplateSubst(*doWhile->body, replacements);
                out->condition = cloneExprWithTemplateSubst(*doWhile->condition, replacements);
                return out;
            }
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ForStmt>();
                out->location = forStmt->location;
                if (forStmt->initializer)
                    out->initializer = cloneStmtWithTemplateSubst(*forStmt->initializer, replacements);
                if (forStmt->condition)
                    out->condition = cloneExprWithTemplateSubst(*forStmt->condition, replacements);
                if (forStmt->increment)
                    out->increment = cloneStmtWithTemplateSubst(*forStmt->increment, replacements);
                out->body = cloneBlockWithTemplateSubst(*forStmt->body, replacements);
                return out;
            }
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::SwitchStmt>();
                out->location = switchStmt->location;
                out->lowered = cloneStmtWithTemplateSubst(*switchStmt->lowered, replacements);
                return out;
            }
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::MatchStmt>();
                out->location = matchStmt->location;
                out->lowered = cloneStmtWithTemplateSubst(*matchStmt->lowered, replacements);
                return out;
            }
            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::MemberAssignmentStmt>();
                out->location = memberAssign->location;
                out->member = memberAssign->member;
                out->object = cloneExprWithTemplateSubst(*memberAssign->object, replacements);
                out->value = cloneExprWithTemplateSubst(*memberAssign->value, replacements);
                return out;
            }
            if (const auto *asmStmt = dynamic_cast<const ast::AsmStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::AsmStmt>();
                out->location = asmStmt->location;
                out->lines = asmStmt->lines;
                out->clobbers = asmStmt->clobbers;
                out->isVolatile = asmStmt->isVolatile;
                out->outputs.reserve(asmStmt->outputs.size());
                for (const auto &output : asmStmt->outputs)
                {
                    ast::AsmOperand cloned;
                    cloned.location = output.location;
                    cloned.targetName = output.targetName;
                    cloned.constraint = output.constraint;
                    cloned.inferredType = output.inferredType;
                    if (output.value)
                        cloned.value = cloneExprWithTemplateSubst(*output.value, replacements);
                    out->outputs.push_back(std::move(cloned));
                }
                out->inputs.reserve(asmStmt->inputs.size());
                for (const auto &input : asmStmt->inputs)
                {
                    ast::AsmOperand cloned;
                    cloned.location = input.location;
                    cloned.targetName = input.targetName;
                    cloned.constraint = input.constraint;
                    cloned.inferredType = input.inferredType;
                    if (input.value)
                        cloned.value = cloneExprWithTemplateSubst(*input.value, replacements);
                    out->inputs.push_back(std::move(cloned));
                }
                return out;
            }
            core::throwDiagnostic(stmt.location, "unsupported template statement clone");
        }

        [[nodiscard]] core::TypeRef cloneTypeWithTypeSubst(const core::TypeRef &type,
                                                           const std::unordered_map<std::string, core::TypeRef> &replacements)
        {
            if (type.kind == core::BuiltinTypeKind::Class)
            {
                if (const auto it = replacements.find(type.name); it != replacements.end())
                {
                    auto out = it->second;
                    out.pointerDepth += type.pointerDepth;
                    out.structRef = out.structRef || type.structRef;
                    return out;
                }
            }

            auto out = type;
            if (out.elementType)
                out.elementType = std::make_shared<core::TypeRef>(cloneTypeWithTypeSubst(*out.elementType, replacements));
            if (out.keyType)
                out.keyType = std::make_shared<core::TypeRef>(cloneTypeWithTypeSubst(*out.keyType, replacements));
            if (out.valueType)
                out.valueType = std::make_shared<core::TypeRef>(cloneTypeWithTypeSubst(*out.valueType, replacements));
            for (auto &arg : out.genericArguments)
                arg = cloneTypeWithTypeSubst(arg, replacements);
            if (out.kind == core::BuiltinTypeKind::Class && !out.genericArguments.empty())
            {
                out.name = canonicalClassFamilyName(out.name);
                out.name = concretizeClassTypeName(out);
            }
            return out;
        }

        [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprWithTypeSubst(const ast::Expr &expr,
                                                                        const std::unordered_map<std::string, core::TypeRef> &replacements);
        [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmtWithTypeSubst(const ast::Stmt &stmt,
                                                                        const std::unordered_map<std::string, core::TypeRef> &replacements);
        [[nodiscard]] std::unique_ptr<ast::BlockStmt> cloneBlockWithTypeSubst(const ast::BlockStmt &block,
                                                                              const std::unordered_map<std::string, core::TypeRef> &replacements)
        {
            auto out = std::make_unique<ast::BlockStmt>();
            out->location = block.location;
            for (const auto &stmt : block.statements)
                out->statements.push_back(cloneStmtWithTypeSubst(*stmt, replacements));
            return out;
        }

        [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprWithTypeSubst(const ast::Expr &expr,
                                                                        const std::unordered_map<std::string, core::TypeRef> &replacements)
        {
            if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
                return std::make_unique<ast::IntegerLiteralExpr>(*integer);
            if (const auto *dbl = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
                return std::make_unique<ast::DoubleLiteralExpr>(*dbl);
            if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
                return std::make_unique<ast::BoolLiteralExpr>(*boolean);
            if (const auto *stringLiteral = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
                return std::make_unique<ast::StringLiteralExpr>(*stringLiteral);
            if (const auto *interpolated = dynamic_cast<const ast::InterpolatedStringExpr *>(&expr))
            {
                auto out = std::make_unique<ast::InterpolatedStringExpr>();
                out->location = interpolated->location;
                out->inferredType = cloneTypeWithTypeSubst(interpolated->inferredType, replacements);
                out->textSegments = interpolated->textSegments;
                for (const auto &item : interpolated->expressions)
                    out->expressions.push_back(cloneExprWithTypeSubst(*item, replacements));
                return out;
            }
            if (const auto *character = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
                return std::make_unique<ast::CharLiteralExpr>(*character);
            if (const auto *nullLiteral = dynamic_cast<const ast::NullLiteralExpr *>(&expr))
                return std::make_unique<ast::NullLiteralExpr>(*nullLiteral);
            if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
            {
                auto out = std::make_unique<ast::CastExpr>();
                out->location = cast->location;
                out->inferredType = cloneTypeWithTypeSubst(cast->inferredType, replacements);
                out->targetType = cloneTypeWithTypeSubst(cast->targetType, replacements);
                out->operand = cloneExprWithTypeSubst(*cast->operand, replacements);
                return out;
            }
            if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayLiteralExpr>();
                out->location = array->location;
                out->inferredType = cloneTypeWithTypeSubst(array->inferredType, replacements);
                for (const auto &element : array->elements)
                    out->elements.push_back(cloneExprWithTypeSubst(*element, replacements));
                return out;
            }
            if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MapEntryLiteralExpr>();
                out->location = entry->location;
                out->inferredType = cloneTypeWithTypeSubst(entry->inferredType, replacements);
                out->key = cloneExprWithTypeSubst(*entry->key, replacements);
                if (entry->value)
                    out->value = cloneExprWithTypeSubst(*entry->value, replacements);
                return out;
            }
            if (const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MapLiteralExpr>();
                out->location = map->location;
                out->inferredType = cloneTypeWithTypeSubst(map->inferredType, replacements);
                for (const auto &entry : map->entries)
                {
                    auto cloned = std::make_unique<ast::MapEntryLiteralExpr>();
                    cloned->location = entry->location;
                    cloned->inferredType = cloneTypeWithTypeSubst(entry->inferredType, replacements);
                    cloned->key = cloneExprWithTypeSubst(*entry->key, replacements);
                    if (entry->value)
                        cloned->value = cloneExprWithTypeSubst(*entry->value, replacements);
                    out->entries.push_back(std::move(cloned));
                }
                return out;
            }
            if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariableExpr>(*variable);
                out->name = rewriteQualifiedTypeOwnerText(out->name, replacements);
                return out;
            }
            if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ParenExpr>();
                out->location = paren->location;
                out->inferredType = cloneTypeWithTypeSubst(paren->inferredType, replacements);
                out->preferVariadicCount = paren->preferVariadicCount;
                out->operand = cloneExprWithTypeSubst(*paren->operand, replacements);
                return out;
            }
            if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::UnaryExpr>();
                out->location = unary->location;
                out->inferredType = cloneTypeWithTypeSubst(unary->inferredType, replacements);
                out->op = unary->op;
                out->operand = cloneExprWithTypeSubst(*unary->operand, replacements);
                return out;
            }
            if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::BinaryExpr>();
                out->location = binary->location;
                out->inferredType = cloneTypeWithTypeSubst(binary->inferredType, replacements);
                out->op = binary->op;
                out->left = cloneExprWithTypeSubst(*binary->left, replacements);
                out->right = cloneExprWithTypeSubst(*binary->right, replacements);
                return out;
            }
            if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
            {
                auto out = std::make_unique<ast::TernaryExpr>();
                out->location = ternary->location;
                out->inferredType = cloneTypeWithTypeSubst(ternary->inferredType, replacements);
                out->condition = cloneExprWithTypeSubst(*ternary->condition, replacements);
                out->thenExpr = cloneExprWithTypeSubst(*ternary->thenExpr, replacements);
                out->elseExpr = cloneExprWithTypeSubst(*ternary->elseExpr, replacements);
                return out;
            }
            if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
            {
                auto out = std::make_unique<ast::IfExpr>();
                out->location = ifExpr->location;
                out->inferredType = cloneTypeWithTypeSubst(ifExpr->inferredType, replacements);
                out->condition = cloneExprWithTypeSubst(*ifExpr->condition, replacements);
                out->thenExpr = cloneExprWithTypeSubst(*ifExpr->thenExpr, replacements);
                if (ifExpr->elseExpr)
                    out->elseExpr = cloneExprWithTypeSubst(*ifExpr->elseExpr, replacements);
                return out;
            }
            if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::CallExpr>();
                out->location = call->location;
                out->inferredType = cloneTypeWithTypeSubst(call->inferredType, replacements);
                out->callee = rewriteQualifiedTypeOwnerText(call->callee, replacements);
                for (const auto &arg : call->templateArguments)
                    out->templateArguments.push_back(cloneTypeWithTypeSubst(arg, replacements));
                for (const auto &arg : call->arguments)
                    out->arguments.push_back(cloneExprWithTypeSubst(*arg, replacements));
                return out;
            }
            if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
            {
                auto out = std::make_unique<ast::IndexExpr>();
                out->location = index->location;
                out->inferredType = cloneTypeWithTypeSubst(index->inferredType, replacements);
                out->object = cloneExprWithTypeSubst(*index->object, replacements);
                out->index = cloneExprWithTypeSubst(*index->index, replacements);
                return out;
            }
            if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
            {
                auto out = std::make_unique<ast::SizeExpr>();
                out->location = sizeExpr->location;
                out->inferredType = cloneTypeWithTypeSubst(sizeExpr->inferredType, replacements);
                out->object = cloneExprWithTypeSubst(*sizeExpr->object, replacements);
                return out;
            }
            if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayPushExpr>();
                out->location = push->location;
                out->inferredType = cloneTypeWithTypeSubst(push->inferredType, replacements);
                out->array = cloneExprWithTypeSubst(*push->array, replacements);
                out->value = cloneExprWithTypeSubst(*push->value, replacements);
                if (push->index)
                    out->index = cloneExprWithTypeSubst(*push->index, replacements);
                return out;
            }
            if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayInsertExpr>();
                out->location = insert->location;
                out->inferredType = cloneTypeWithTypeSubst(insert->inferredType, replacements);
                out->array = cloneExprWithTypeSubst(*insert->array, replacements);
                out->index = cloneExprWithTypeSubst(*insert->index, replacements);
                out->value = cloneExprWithTypeSubst(*insert->value, replacements);
                return out;
            }
            if (const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArraySetExpr>();
                out->location = setExpr->location;
                out->inferredType = cloneTypeWithTypeSubst(setExpr->inferredType, replacements);
                out->array = cloneExprWithTypeSubst(*setExpr->array, replacements);
                out->index = cloneExprWithTypeSubst(*setExpr->index, replacements);
                out->value = cloneExprWithTypeSubst(*setExpr->value, replacements);
                return out;
            }
            if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayRemoveExpr>();
                out->location = remove->location;
                out->inferredType = cloneTypeWithTypeSubst(remove->inferredType, replacements);
                out->array = cloneExprWithTypeSubst(*remove->array, replacements);
                out->index = cloneExprWithTypeSubst(*remove->index, replacements);
                return out;
            }
            if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ArrayPopExpr>();
                out->location = pop->location;
                out->inferredType = cloneTypeWithTypeSubst(pop->inferredType, replacements);
                out->array = cloneExprWithTypeSubst(*pop->array, replacements);
                return out;
            }
            if (const auto *variadicIndex = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicIndexExpr>(variadicIndex->name, cloneExprWithTypeSubst(*variadicIndex->index, replacements));
                out->location = variadicIndex->location;
                out->inferredType = cloneTypeWithTypeSubst(variadicIndex->inferredType, replacements);
                return out;
            }
            if (const auto *variadicSize = dynamic_cast<const ast::VariadicSizeExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicSizeExpr>(variadicSize->name);
                out->location = variadicSize->location;
                out->inferredType = cloneTypeWithTypeSubst(variadicSize->inferredType, replacements);
                return out;
            }
            if (const auto *forward = dynamic_cast<const ast::VariadicForwardExpr *>(&expr))
            {
                auto out = std::make_unique<ast::VariadicForwardExpr>(forward->name);
                out->location = forward->location;
                out->inferredType = cloneTypeWithTypeSubst(forward->inferredType, replacements);
                return out;
            }
            if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MemberExpr>();
                out->location = member->location;
                out->inferredType = cloneTypeWithTypeSubst(member->inferredType, replacements);
                out->object = cloneExprWithTypeSubst(*member->object, replacements);
                out->member = member->member;
                return out;
            }
            if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::MethodCallExpr>();
                out->location = method->location;
                out->inferredType = cloneTypeWithTypeSubst(method->inferredType, replacements);
                out->object = cloneExprWithTypeSubst(*method->object, replacements);
                out->method = method->method;
                out->resolvedOverloadKey = method->resolvedOverloadKey;
                for (const auto &arg : method->arguments)
                    out->arguments.push_back(cloneExprWithTypeSubst(*arg, replacements));
                return out;
            }
            if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
            {
                auto out = std::make_unique<ast::BuiltinDataExpr>();
                out->location = builtin->location;
                out->inferredType = cloneTypeWithTypeSubst(builtin->inferredType, replacements);
                out->name = builtin->name;
                if (builtin->typeArgument)
                    out->typeArgument = cloneTypeWithTypeSubst(*builtin->typeArgument, replacements);
                for (const auto &arg : builtin->arguments)
                    out->arguments.push_back(cloneExprWithTypeSubst(*arg, replacements));
                return out;
            }
            if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ConstructorCallExpr>();
                out->location = ctor->location;
                out->inferredType = cloneTypeWithTypeSubst(ctor->inferredType, replacements);
                out->targetType = cloneTypeWithTypeSubst(ctor->targetType, replacements);
                out->initializerMethod = ctor->initializerMethod;
                for (const auto &arg : ctor->arguments)
                    out->arguments.push_back(cloneExprWithTypeSubst(*arg, replacements));
                return out;
            }
            if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
            {
                auto out = std::make_unique<ast::ObjectInitExpr>();
                out->location = objectInit->location;
                out->inferredType = cloneTypeWithTypeSubst(objectInit->inferredType, replacements);
                out->targetType = cloneTypeWithTypeSubst(objectInit->targetType, replacements);
                out->fieldNames = objectInit->fieldNames;
                for (const auto &value : objectInit->fieldValues)
                    out->fieldValues.push_back(cloneExprWithTypeSubst(*value, replacements));
                return out;
            }
            if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
            {
                auto out = std::make_unique<ast::AggregateMemberInitExpr>();
                out->location = aggregate->location;
                out->inferredType = cloneTypeWithTypeSubst(aggregate->inferredType, replacements);
                out->targetType = cloneTypeWithTypeSubst(aggregate->targetType, replacements);
                out->member = aggregate->member;
                out->object = cloneExprWithTypeSubst(*aggregate->object, replacements);
                out->value = cloneExprWithTypeSubst(*aggregate->value, replacements);
                return out;
            }
            core::throwDiagnostic(expr.location, "unsupported type template expression clone");
        }

        [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmtWithTypeSubst(const ast::Stmt &stmt,
                                                                        const std::unordered_map<std::string, core::TypeRef> &replacements)
        {
            if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::VariableDeclStmt>();
                out->location = variable->location;
                out->isMutable = variable->isMutable;
                out->hasExplicitType = variable->hasExplicitType;
                out->name = variable->name;
                out->type = cloneTypeWithTypeSubst(variable->type, replacements);
                out->annotations = variable->annotations;
                if (variable->initializer)
                    out->initializer = cloneExprWithTypeSubst(*variable->initializer, replacements);
                return out;
            }
            if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DeclGroupStmt>();
                out->location = group->location;
                for (const auto &item : group->statements)
                    out->statements.push_back(cloneStmtWithTypeSubst(*item, replacements));
                return out;
            }
            if (const auto *localType = dynamic_cast<const ast::LocalTypeDeclStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::LocalTypeDeclStmt>();
                out->location = localType->location;
                out->loweredName = localType->loweredName;
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(localType->decl.get()))
                {
                    auto cloned = std::make_unique<ast::TypeTemplateDecl>();
                    cloned->location = tmpl->location;
                    cloned->name = tmpl->name;
                    cloned->templateParameters = tmpl->templateParameters;
                    cloned->isPrivate = tmpl->isPrivate;
                    cloned->requiresInitializer = tmpl->requiresInitializer;
                    cloned->noInlineInitializer = tmpl->noInlineInitializer;
                    cloned->annotations = tmpl->annotations;
                    cloned->indexField = tmpl->indexField;
                    for (const auto &field : tmpl->fields)
                    {
                        ast::FieldDecl fieldClone = field;
                        fieldClone.type = cloneTypeWithTypeSubst(field.type, replacements);
                        if (field.initializer != nullptr)
                            fieldClone.initializer = cloneExprWithTypeSubst(*field.initializer, replacements).release();
                        cloned->fields.push_back(std::move(fieldClone));
                    }
                    for (const auto &method : tmpl->methods)
                    {
                        ast::MemberFunctionDecl methodClone;
                        methodClone.name = method.name;
                        methodClone.returnType = cloneTypeWithTypeSubst(method.returnType, replacements);
                        methodClone.isStatic = method.isStatic;
                        methodClone.isPrivate = method.isPrivate;
                        methodClone.isExtern = method.isExtern;
                        methodClone.abi = method.abi;
                        methodClone.location = method.location;
                        methodClone.annotations = method.annotations;
                        for (const auto &param : method.parameters)
                        {
                            auto paramClone = param;
                            paramClone.type = cloneTypeWithTypeSubst(param.type, replacements);
                            methodClone.parameters.push_back(std::move(paramClone));
                        }
                        if (method.body)
                            methodClone.body = cloneBlockWithTypeSubst(*method.body, replacements);
                        cloned->methods.push_back(std::move(methodClone));
                    }
                    out->decl = std::move(cloned);
                }
                else if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(localType->decl.get()))
                {
                    auto cloned = std::make_unique<ast::ClassDecl>();
                    cloned->location = klass->location;
                    cloned->name = klass->name;
                    cloned->isPrivate = klass->isPrivate;
                    cloned->isStatic = klass->isStatic;
                    cloned->isGroup = klass->isGroup;
                    cloned->requiresInitializer = klass->requiresInitializer;
                    cloned->noInlineInitializer = klass->noInlineInitializer;
                    cloned->annotations = klass->annotations;
                    cloned->indexField = klass->indexField;
                    for (const auto &field : klass->fields)
                    {
                        ast::FieldDecl fieldClone = field;
                        fieldClone.type = cloneTypeWithTypeSubst(field.type, replacements);
                        if (field.initializer != nullptr)
                            fieldClone.initializer = cloneExprWithTypeSubst(*field.initializer, replacements).release();
                        cloned->fields.push_back(std::move(fieldClone));
                    }
                    for (const auto &method : klass->methods)
                    {
                        ast::MemberFunctionDecl methodClone;
                        methodClone.name = method.name;
                        methodClone.returnType = cloneTypeWithTypeSubst(method.returnType, replacements);
                        methodClone.isStatic = method.isStatic;
                        methodClone.isPrivate = method.isPrivate;
                        methodClone.isExtern = method.isExtern;
                        methodClone.abi = method.abi;
                        methodClone.location = method.location;
                        methodClone.annotations = method.annotations;
                        for (const auto &param : method.parameters)
                        {
                            auto paramClone = param;
                            paramClone.type = cloneTypeWithTypeSubst(param.type, replacements);
                            methodClone.parameters.push_back(std::move(paramClone));
                        }
                        if (method.body)
                            methodClone.body = cloneBlockWithTypeSubst(*method.body, replacements);
                        cloned->methods.push_back(std::move(methodClone));
                    }
                    out->decl = std::move(cloned);
                }
                return out;
            }
            if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::AssignmentStmt>();
                out->location = assignment->location;
                out->name = assignment->name;
                out->value = cloneExprWithTypeSubst(*assignment->value, replacements);
                return out;
            }
            if (const auto *deref = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DerefAssignmentStmt>();
                out->location = deref->location;
                out->pointer = cloneExprWithTypeSubst(*deref->pointer, replacements);
                out->value = cloneExprWithTypeSubst(*deref->value, replacements);
                return out;
            }
            if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ReturnStmt>();
                out->location = ret->location;
                if (ret->value)
                    out->value = cloneExprWithTypeSubst(*ret->value, replacements);
                return out;
            }
            if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ExprStmt>();
                out->location = exprStmt->location;
                out->expr = cloneExprWithTypeSubst(*exprStmt->expr, replacements);
                return out;
            }
            if (dynamic_cast<const ast::BreakStmt *>(&stmt) != nullptr)
            {
                auto out = std::make_unique<ast::BreakStmt>();
                out->location = stmt.location;
                return out;
            }
            if (dynamic_cast<const ast::ContinueStmt *>(&stmt) != nullptr)
            {
                auto out = std::make_unique<ast::ContinueStmt>();
                out->location = stmt.location;
                return out;
            }
            if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
                return cloneBlockWithTypeSubst(*block, replacements);
            if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::IfStmt>();
                out->location = ifStmt->location;
                out->condition = cloneExprWithTypeSubst(*ifStmt->condition, replacements);
                out->thenBlock = cloneBlockWithTypeSubst(*ifStmt->thenBlock, replacements);
                if (ifStmt->elseBranch)
                    out->elseBranch = cloneStmtWithTypeSubst(*ifStmt->elseBranch, replacements);
                return out;
            }
            if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::WhileStmt>();
                out->location = whileStmt->location;
                out->condition = cloneExprWithTypeSubst(*whileStmt->condition, replacements);
                out->body = cloneBlockWithTypeSubst(*whileStmt->body, replacements);
                return out;
            }
            if (const auto *doWhile = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::DoWhileStmt>();
                out->location = doWhile->location;
                out->body = cloneBlockWithTypeSubst(*doWhile->body, replacements);
                out->condition = cloneExprWithTypeSubst(*doWhile->condition, replacements);
                return out;
            }
            if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::ForStmt>();
                out->location = forStmt->location;
                if (forStmt->initializer)
                    out->initializer = cloneStmtWithTypeSubst(*forStmt->initializer, replacements);
                if (forStmt->condition)
                    out->condition = cloneExprWithTypeSubst(*forStmt->condition, replacements);
                if (forStmt->increment)
                    out->increment = cloneStmtWithTypeSubst(*forStmt->increment, replacements);
                out->body = cloneBlockWithTypeSubst(*forStmt->body, replacements);
                return out;
            }
            if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::SwitchStmt>();
                out->location = switchStmt->location;
                out->lowered = cloneStmtWithTypeSubst(*switchStmt->lowered, replacements);
                return out;
            }
            if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::MatchStmt>();
                out->location = matchStmt->location;
                out->lowered = cloneStmtWithTypeSubst(*matchStmt->lowered, replacements);
                return out;
            }
            if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::MemberAssignmentStmt>();
                out->location = memberAssign->location;
                out->member = memberAssign->member;
                out->object = cloneExprWithTypeSubst(*memberAssign->object, replacements);
                out->value = cloneExprWithTypeSubst(*memberAssign->value, replacements);
                return out;
            }
            if (const auto *asmStmt = dynamic_cast<const ast::AsmStmt *>(&stmt))
            {
                auto out = std::make_unique<ast::AsmStmt>();
                out->location = asmStmt->location;
                out->lines = asmStmt->lines;
                out->clobbers = asmStmt->clobbers;
                out->isVolatile = asmStmt->isVolatile;
                out->outputs.reserve(asmStmt->outputs.size());
                for (const auto &output : asmStmt->outputs)
                {
                    ast::AsmOperand cloned;
                    cloned.location = output.location;
                    cloned.targetName = output.targetName;
                    cloned.constraint = output.constraint;
                    cloned.inferredType = output.inferredType;
                    if (output.value)
                        cloned.value = cloneExprWithTypeSubst(*output.value, replacements);
                    out->outputs.push_back(std::move(cloned));
                }
                out->inputs.reserve(asmStmt->inputs.size());
                for (const auto &input : asmStmt->inputs)
                {
                    ast::AsmOperand cloned;
                    cloned.location = input.location;
                    cloned.targetName = input.targetName;
                    cloned.constraint = input.constraint;
                    cloned.inferredType = input.inferredType;
                    if (input.value)
                        cloned.value = cloneExprWithTypeSubst(*input.value, replacements);
                    out->inputs.push_back(std::move(cloned));
                }
                return out;
            }
            core::throwDiagnostic(stmt.location, "unsupported type template statement clone");
        }

        // Function: resolveTemplateCallsInExpr
        // Area: semantic analysis and symbol resolution.
        // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
        // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
        // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
        // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
        // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
        // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
        // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
        // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
        // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
        // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
        // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
        // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
        // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
        // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
        // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
        void resolveTemplateCallsInExpr(std::unique_ptr<ast::Expr> &expr, ast::Program &program, TemplateInstantiationState &state);

        [[nodiscard]] std::string instantiateImplicitStructRefFunction(ast::Program &program,
                                                                       const ast::FunctionDecl &function,
                                                                       const std::vector<core::TypeRef> &argumentTypes,
                                                                       TemplateInstantiationState &state,
                                                                       const core::SourceLocation &location)
        {
            seedTemplateStateFromProgram(program, state);
            std::unordered_map<std::string, core::TypeRef> replacements;
            std::string key = function.name + "<struct:";
            bool sawAny = false;
            for (std::size_t i = 0; i < function.parameters.size() && i < argumentTypes.size(); ++i)
            {
                const auto &param = function.parameters[i];
                if (!isStructRefPlaceholderType(param.type))
                    continue;
                const auto &actual = argumentTypes[i];
                if (actual.kind != core::BuiltinTypeKind::Class)
                    core::throwDiagnostic(location, "argument " + std::to_string(i + 1) + " of '" + function.name + "' must be a struct/type value for parameter '" + param.name + "'");
                if (const auto it = replacements.find(param.type.name); it != replacements.end())
                {
                    if (it->second != actual)
                        core::throwDiagnostic(location, "conflicting struct specializations for placeholder '" + param.type.name + "' in '" + function.name + "'");
                }
                else
                {
                    replacements.emplace(param.type.name, actual);
                }
                if (sawAny)
                    key += ",";
                sawAny = true;
                key += param.type.name + "=" + renderTemplateTypeKey(actual);
            }
            key += ">";

            if (const auto it = state.instantiatedNames.find(key); it != state.instantiatedNames.end())
                return it->second;
            if (state.activeInstantiations.contains(key))
                core::throwDiagnostic(location, "recursive struct specialization is not supported for '" + function.name + "'");

            state.activeInstantiations.insert(key);

            for (const auto &[placeholder, actual] : replacements)
            {
                (void)placeholder;
                inheritTemplateArgumentVisibility(program, actual, function.location.file);
            }

            auto instantiated = std::make_unique<ast::FunctionDecl>();
            instantiated->location = function.location;
            instantiated->name = function.name + "__struct_" + std::to_string(std::hash<std::string>{}(key));
            instantiated->templateParameters.clear();
            for (const auto &param : function.parameters)
            {
                auto clonedParam = param;
                clonedParam.type = cloneTypeWithTypeSubst(param.type, replacements);
                instantiated->parameters.push_back(std::move(clonedParam));
            }
            instantiated->returnType = cloneTypeWithTypeSubst(function.returnType, replacements);
            instantiated->body = cloneBlockWithTypeSubst(*function.body, replacements);
            instantiated->isExport = false;
            instantiated->isPrivate = function.isPrivate;
            instantiated->annotations = function.annotations;

            const std::string instantiatedName = instantiated->name;
            state.instantiatedNames.emplace(key, instantiatedName);
            state.generatedDeclarations.push_back(std::move(instantiated));
            state.activeInstantiations.erase(key);
            return instantiatedName;
        }
        // Function: resolveTemplateCallsInStmt
        // Area: semantic analysis and symbol resolution.
        // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
        // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
        // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
        // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
        // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
        // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
        // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
        // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
        // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
        // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
        // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
        void resolveTemplateCallsInStmt(std::unique_ptr<ast::Stmt> &stmt, ast::Program &program, TemplateInstantiationState &state);
        // Function: resolveTemplateCallsInBlock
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
        void resolveTemplateCallsInBlock(std::unique_ptr<ast::BlockStmt> &block, ast::Program &program, TemplateInstantiationState &state)
        {
            if (!block)
                return;
            for (auto &statement : block->statements)
                resolveTemplateCallsInStmt(statement, program, state);
        }

        std::string instantiateTemplateFunctionAs(ast::Program &program,
                                                  const ast::FunctionDecl &function,
                                                  const std::vector<core::TypeRef> &templateArguments,
                                                  TemplateInstantiationState &state,
                                                  const core::SourceLocation &location,
                                                  const std::string &forcedName)
        {
            seedTemplateStateFromProgram(program, state);
            if (function.templateParameters.size() != templateArguments.size())
                core::throwDiagnostic(location, "wrong number of template arguments for '" + function.name + "'");

            std::vector<core::TypeRef> canonicalTemplateArguments = templateArguments;
            for (auto &argument : canonicalTemplateArguments)
                argument = canonicalizeTemplateArgumentTypeForFile(argument, program, location.file);

            std::string key = function.name + "<";
            for (std::size_t i = 0; i < canonicalTemplateArguments.size(); ++i)
            {
                if (i != 0)
                    key += ",";
                key += renderTemplateTypeKey(canonicalTemplateArguments[i]);
            }
            key += ">";
            if (!forcedName.empty())
                key += "@" + forcedName;

            if (const auto it = state.instantiatedNames.find(key); it != state.instantiatedNames.end())
                return it->second;
            if (state.activeInstantiations.contains(key))
                core::throwDiagnostic(location, "recursive template instantiation is not supported for '" + function.name + "'");

            state.activeInstantiations.insert(key);

            std::unordered_map<std::string, core::TypeRef> replacements;
            for (std::size_t i = 0; i < function.templateParameters.size(); ++i)
                replacements.emplace(function.templateParameters[i], canonicalTemplateArguments[i]);

            for (const auto &argument : canonicalTemplateArguments)
                inheritTemplateArgumentVisibility(program, argument, function.location.file);

            auto instantiated = std::make_unique<ast::FunctionDecl>();
            instantiated->location = function.location;
            instantiated->name = forcedName.empty() ? (function.name + "__tmpl_" + std::to_string(std::hash<std::string>{}(key))) : forcedName;
            instantiated->templateParameters.clear();
            for (const auto &param : function.parameters)
            {
                auto clonedParam = param;
                clonedParam.type = cloneTypeWithTypeSubst(param.type, replacements);
                instantiated->parameters.push_back(std::move(clonedParam));
            }
            instantiated->returnType = cloneTypeWithTypeSubst(function.returnType, replacements);
            instantiated->body = cloneBlockWithTypeSubst(*function.body, replacements);
            instantiated->isExport = false;
            instantiated->isPrivate = function.isPrivate;
            instantiated->annotations = function.annotations;

            resolveTemplateCallsInBlock(instantiated->body, program, state);

            const std::string instantiatedName = instantiated->name;
            state.instantiatedNames.emplace(key, instantiatedName);
            state.generatedDeclarations.push_back(std::move(instantiated));
            state.activeInstantiations.erase(key);
            return instantiatedName;
        }

        std::string instantiateTemplateFunction(ast::Program &program,
                                                const ast::FunctionDecl &function,
                                                const std::vector<core::TypeRef> &templateArguments,
                                                TemplateInstantiationState &state,
                                                const core::SourceLocation &location)
        {
            return instantiateTemplateFunctionAs(program, function, templateArguments, state, location, {});
        }


        std::string instantiateDeferredAnyFunction(ast::Program &program,
                                                   const ast::FunctionDecl &function,
                                                   const std::vector<core::TypeRef> &actualTypes,
                                                   TemplateInstantiationState &state,
                                                   const core::SourceLocation &location)
        {
            seedTemplateStateFromProgram(program, state);
            if (function.parameters.size() != actualTypes.size())
                core::throwDiagnostic(location, "wrong number of arguments in call to '" + function.name + "'");

            std::string key = function.name + "<any:";
            for (std::size_t i = 0; i < actualTypes.size(); ++i)
            {
                if (i != 0)
                    key += ",";
                key += renderTemplateTypeKey(actualTypes[i]);
            }
            key += ">";

            if (const auto it = state.instantiatedNames.find(key); it != state.instantiatedNames.end())
                return it->second;
            if (state.activeInstantiations.contains(key))
                core::throwDiagnostic(location, "recursive any specialization is not supported for '" + function.name + "'");

            state.activeInstantiations.insert(key);

            auto instantiated = std::make_unique<ast::FunctionDecl>();
            instantiated->location = function.location;
            instantiated->name = function.name + "__any_" + std::to_string(std::hash<std::string>{}(key));
            instantiated->templateParameters.clear();
            instantiated->isExport = false;
            instantiated->isPrivate = function.isPrivate;
            instantiated->annotations = function.annotations;

            for (std::size_t i = 0; i < function.parameters.size(); ++i)
            {
                auto clonedParam = function.parameters[i];
                clonedParam.type = specializeUnknownType(function.parameters[i].type, actualTypes[i]);
                instantiated->parameters.push_back(std::move(clonedParam));
            }
            instantiated->returnType = function.returnType;
            instantiated->body = cloneBlockWithTypeSubst(*function.body, {});

            resolveTemplateCallsInBlock(instantiated->body, program, state);

            const std::string instantiatedName = instantiated->name;
            state.instantiatedNames.emplace(key, instantiatedName);
            state.generatedDeclarations.push_back(std::move(instantiated));
            state.activeInstantiations.erase(key);
            return instantiatedName;
        }

        // Function: resolveTemplateCallsInExpr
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
        void resolveTemplateCallsInExpr(std::unique_ptr<ast::Expr> &expr, ast::Program &program, TemplateInstantiationState &state)
        {
            if (!expr)
                return;
            if (auto *call = dynamic_cast<ast::CallExpr *>(expr.get()))
            {
                for (auto &arg : call->arguments)
                    resolveTemplateCallsInExpr(arg, program, state);
                if (!call->templateArguments.empty())
                {
                    std::optional<std::string> resolvedCallee;
                    if (const auto resolved = resolveTemplateFunctionCalleeForFile(program, state, call->callee, call->location.file); resolved)
                    {
                        call->callee = *resolved;
                        resolvedCallee = std::move(resolved);
                    }

                    auto it = state.templates.find(call->callee);
                    if (it == state.templates.end() && resolvedCallee && *resolvedCallee != call->callee)
                        it = state.templates.find(*resolvedCallee);
                    if (it == state.templates.end())
                        core::throwDiagnostic(call->location, "unknown template function '" + call->callee + "'");
                    call->callee = instantiateTemplateFunction(program, *it->second, call->templateArguments, state, call->location);
                    call->templateArguments.clear();
                }
                return;
            }
            if (auto *binary = dynamic_cast<ast::BinaryExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(binary->left, program, state);
                resolveTemplateCallsInExpr(binary->right, program, state);
                return;
            }
            if (auto *unary = dynamic_cast<ast::UnaryExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(unary->operand, program, state);
                return;
            }
            if (auto *ternary = dynamic_cast<ast::TernaryExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(ternary->condition, program, state);
                resolveTemplateCallsInExpr(ternary->thenExpr, program, state);
                resolveTemplateCallsInExpr(ternary->elseExpr, program, state);
                return;
            }
            if (auto *ifExpr = dynamic_cast<ast::IfExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(ifExpr->condition, program, state);
                resolveTemplateCallsInExpr(ifExpr->thenExpr, program, state);
                if (ifExpr->elseExpr)
                    resolveTemplateCallsInExpr(ifExpr->elseExpr, program, state);
                return;
            }
            if (auto *array = dynamic_cast<ast::ArrayLiteralExpr *>(expr.get()))
            {
                for (auto &element : array->elements)
                    resolveTemplateCallsInExpr(element, program, state);
                return;
            }
            if (auto *entry = dynamic_cast<ast::MapEntryLiteralExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(entry->key, program, state);
                if (entry->value)
                    resolveTemplateCallsInExpr(entry->value, program, state);
                return;
            }
            if (auto *map = dynamic_cast<ast::MapLiteralExpr *>(expr.get()))
            {
                for (auto &entry : map->entries)
                {
                    resolveTemplateCallsInExpr(entry->key, program, state);
                    if (entry->value)
                        resolveTemplateCallsInExpr(entry->value, program, state);
                }
                return;
            }
            if (auto *interpolated = dynamic_cast<ast::InterpolatedStringExpr *>(expr.get()))
            {
                for (auto &item : interpolated->expressions)
                    resolveTemplateCallsInExpr(item, program, state);
                return;
            }
            if (auto *index = dynamic_cast<ast::IndexExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(index->object, program, state);
                resolveTemplateCallsInExpr(index->index, program, state);
                return;
            }
            if (auto *sizeExpr = dynamic_cast<ast::SizeExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(sizeExpr->object, program, state);
                return;
            }
            if (auto *push = dynamic_cast<ast::ArrayPushExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(push->array, program, state);
                resolveTemplateCallsInExpr(push->value, program, state);
                if (push->index)
                    resolveTemplateCallsInExpr(push->index, program, state);
                return;
            }
            if (auto *insert = dynamic_cast<ast::ArrayInsertExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(insert->array, program, state);
                resolveTemplateCallsInExpr(insert->index, program, state);
                resolveTemplateCallsInExpr(insert->value, program, state);
                return;
            }
            if (auto *setExpr = dynamic_cast<ast::ArraySetExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(setExpr->array, program, state);
                resolveTemplateCallsInExpr(setExpr->index, program, state);
                resolveTemplateCallsInExpr(setExpr->value, program, state);
                return;
            }
            if (auto *remove = dynamic_cast<ast::ArrayRemoveExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(remove->array, program, state);
                resolveTemplateCallsInExpr(remove->index, program, state);
                return;
            }
            if (auto *pop = dynamic_cast<ast::ArrayPopExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(pop->array, program, state);
                return;
            }
            if (auto *cast = dynamic_cast<ast::CastExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(cast->operand, program, state);
                return;
            }
            if (auto *paren = dynamic_cast<ast::ParenExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(paren->operand, program, state);
                return;
            }
            if (auto *variadicIndex = dynamic_cast<ast::VariadicIndexExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(variadicIndex->index, program, state);
                return;
            }
            if (auto *member = dynamic_cast<ast::MemberExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(member->object, program, state);
                return;
            }
            if (auto *method = dynamic_cast<ast::MethodCallExpr *>(expr.get()))
            {
                resolveTemplateCallsInExpr(method->object, program, state);
                for (auto &arg : method->arguments)
                    resolveTemplateCallsInExpr(arg, program, state);
                return;
            }
            if (auto *builtin = dynamic_cast<ast::BuiltinDataExpr *>(expr.get()))
            {
                for (auto &arg : builtin->arguments)
                    resolveTemplateCallsInExpr(arg, program, state);
                return;
            }
            if (auto *ctor = dynamic_cast<ast::ConstructorCallExpr *>(expr.get()))
            {
                for (auto &arg : ctor->arguments)
                    resolveTemplateCallsInExpr(arg, program, state);
                return;
            }
            if (auto *objectInit = dynamic_cast<ast::ObjectInitExpr *>(expr.get()))
            {
                for (std::size_t i = 0; i < objectInit->fieldValues.size(); ++i)
                {
                    if (i < objectInit->fieldNames.size())
                    {
                        if (const auto expected = objectInitFieldExpectedType(program, objectInit->targetType, objectInit->fieldNames[i], objectInit->location.file); expected)
                            inferStaticTemplateCallFromExpectedType(objectInit->fieldValues[i], *expected, program, state, objectInit->location.file);
                    }
                    resolveTemplateCallsInExpr(objectInit->fieldValues[i], program, state);
                }
                return;
            }
        }

        // Function: resolveTemplateCallsInStmt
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
        void resolveTemplateCallsInStmt(std::unique_ptr<ast::Stmt> &stmt, ast::Program &program, TemplateInstantiationState &state)
        {
            if (!stmt)
                return;
            if (auto *variable = dynamic_cast<ast::VariableDeclStmt *>(stmt.get()))
            {
                if (variable->initializer)
                {
                    inferStaticTemplateCallFromExpectedType(variable->initializer, variable->type, program, state, variable->location.file);
                    resolveTemplateCallsInExpr(variable->initializer, program, state);
                }
                return;
            }
            if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(stmt.get()))
            {
                for (auto &item : group->statements)
                    resolveTemplateCallsInStmt(item, program, state);
                return;
            }
            if (auto *assignment = dynamic_cast<ast::AssignmentStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(assignment->value, program, state);
                return;
            }
            if (auto *deref = dynamic_cast<ast::DerefAssignmentStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(deref->pointer, program, state);
                resolveTemplateCallsInExpr(deref->value, program, state);
                return;
            }
            if (auto *ret = dynamic_cast<ast::ReturnStmt *>(stmt.get()))
            {
                if (ret->value)
                    resolveTemplateCallsInExpr(ret->value, program, state);
                return;
            }
            if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(exprStmt->expr, program, state);
                return;
            }
            if (auto *block = dynamic_cast<ast::BlockStmt *>(stmt.get()))
            {
                for (auto &item : block->statements)
                    resolveTemplateCallsInStmt(item, program, state);
                return;
            }
            if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(ifStmt->condition, program, state);
                resolveTemplateCallsInBlock(ifStmt->thenBlock, program, state);
                if (ifStmt->elseBranch)
                    resolveTemplateCallsInStmt(ifStmt->elseBranch, program, state);
                return;
            }
            if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(whileStmt->condition, program, state);
                resolveTemplateCallsInBlock(whileStmt->body, program, state);
                return;
            }
            if (auto *doWhile = dynamic_cast<ast::DoWhileStmt *>(stmt.get()))
            {
                resolveTemplateCallsInBlock(doWhile->body, program, state);
                resolveTemplateCallsInExpr(doWhile->condition, program, state);
                return;
            }
            if (auto *forStmt = dynamic_cast<ast::ForStmt *>(stmt.get()))
            {
                if (forStmt->initializer)
                    resolveTemplateCallsInStmt(forStmt->initializer, program, state);
                if (forStmt->condition)
                    resolveTemplateCallsInExpr(forStmt->condition, program, state);
                if (forStmt->increment)
                    resolveTemplateCallsInStmt(forStmt->increment, program, state);
                resolveTemplateCallsInBlock(forStmt->body, program, state);
                return;
            }
            if (auto *switchStmt = dynamic_cast<ast::SwitchStmt *>(stmt.get()))
            {
                resolveTemplateCallsInStmt(switchStmt->lowered, program, state);
                return;
            }
            if (auto *matchStmt = dynamic_cast<ast::MatchStmt *>(stmt.get()))
            {
                resolveTemplateCallsInStmt(matchStmt->lowered, program, state);
                return;
            }
            if (auto *memberAssign = dynamic_cast<ast::MemberAssignmentStmt *>(stmt.get()))
            {
                resolveTemplateCallsInExpr(memberAssign->object, program, state);
                resolveTemplateCallsInExpr(memberAssign->value, program, state);
                return;
            }
        }

        // Function: instantiateProgramTemplates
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
        void instantiateProgramTemplates(ast::Program &program)
        {
            TemplateInstantiationState state;
            seedTemplateStateFromProgram(program, state);
            for (const auto &decl : program.declarations)
            {
                if (const auto *function = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                {
                    if (!function->templateParameters.empty())
                        state.templates.emplace(function->name, function);
                }
            }

            for (auto &decl : program.declarations)
            {
                if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(decl.get()))
                {
                    if (global->initializer)
                {
                    inferStaticTemplateCallFromExpectedType(global->initializer, global->type, program, state, global->location.file);
                    resolveTemplateCallsInExpr(global->initializer, program, state);
                }
                }
                else if (auto *function = dynamic_cast<ast::FunctionDecl *>(decl.get()))
                {
                    if (function->templateParameters.empty())
                        resolveTemplateCallsInBlock(function->body, program, state);
                }
                else if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
                {
                    for (auto &method : klass->methods)
                    {
                        if (method.body)
                            resolveTemplateCallsInBlock(method.body, program, state);
                    }
                }
            }

            while (!state.generatedDeclarations.empty())
            {
                auto generated = std::move(state.generatedDeclarations);
                state.generatedDeclarations.clear();
                for (auto &decl : generated)
                    program.declarations.push_back(std::move(decl));
            }
        }
        // Function: materializeExternTemplateSpecializations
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
        void materializeExternTemplateSpecializations(ast::Program &program)
        {
            for (const auto &decl : program.declarations)
            {
                const auto *externDecl = dynamic_cast<const ast::ExternDecl *>(decl.get());
                if (externDecl == nullptr || externDecl->templateArguments.empty())
                    continue;
                core::throwDiagnostic(externDecl->location,
                                      "template functions are not exportable across ABI boundaries; declare a public non-ABI Rail function for this boundary");
            }
        }


    // Function: shortClassName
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
    [[nodiscard]] std::string shortClassName(const std::string &name)
    {
        const auto pos = findLastTopLevelNamespaceSeparator(name);
        if (pos == std::string::npos)
            return name;
        return name.substr(pos + 2);
    }

}
