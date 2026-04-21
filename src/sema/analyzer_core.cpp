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
#include <filesystem>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "rail/core/diagnostic.hpp"

namespace rail::sema
{

    using namespace detail;

    namespace
    {
        [[nodiscard]] std::size_t countNamedTemplateParameterUses(const core::TypeRef &type,
                                                                 const std::unordered_set<std::string> &templateParameters)
        {
            std::size_t count = 0;
            if (type.kind == core::BuiltinTypeKind::Class && templateParameters.contains(type.name))
                ++count;
            if (type.isArray())
                count += countNamedTemplateParameterUses(type.arrayElementType(), templateParameters);
            if (type.isMap())
            {
                count += countNamedTemplateParameterUses(type.mapKeyType(), templateParameters);
                count += countNamedTemplateParameterUses(type.mapValueType(), templateParameters);
            }
            for (const auto &arg : type.genericArguments)
                count += countNamedTemplateParameterUses(arg, templateParameters);
            return count;
        }

        [[nodiscard]] std::size_t parameterTemplatePlaceholderPenalty(const std::vector<ast::Parameter> &parameters,
                                                                      const std::vector<std::string> &templateParameters)
        {
            if (parameters.empty() || templateParameters.empty())
                return 0;

            std::unordered_set<std::string> names(templateParameters.begin(), templateParameters.end());
            std::size_t penalty = 0;
            for (const auto &parameter : parameters)
                penalty += countNamedTemplateParameterUses(parameter.type, names);
            return penalty;
        }

        std::vector<std::string> variableLookupCandidates(const ast::Program *program, const std::string &name, const core::SourceLocation &location, const std::vector<std::string> *namespacePrefixes = nullptr)
        {
            std::vector<std::string> candidates;
            candidates.push_back(name);

            if (!hasTopLevelNamespaceSeparator(name))
            {
                if (namespacePrefixes != nullptr)
                {
                    for (const auto &prefix : *namespacePrefixes)
                    {
                        if (prefix.empty())
                            continue;
                        const std::string qualified = prefix + "::" + name;
                        if (std::find(candidates.begin(), candidates.end(), qualified) == candidates.end())
                            candidates.push_back(qualified);
                    }
                }

                if (program != nullptr)
                {
                    if (const auto moduleIt = program->imports.moduleNamesByFile.find(location.file);
                        moduleIt != program->imports.moduleNamesByFile.end() && !moduleIt->second.empty())
                    {
                        const std::string qualified = moduleIt->second + "::" + name;
                        if (std::find(candidates.begin(), candidates.end(), qualified) == candidates.end())
                            candidates.push_back(qualified);
                    }
                }
            }

            return candidates;
        }

        const ast::GlobalVarDecl *findVisibleProgramGlobal(const ast::Program *program, const std::string &name, const core::SourceLocation &location, const std::vector<std::string> *namespacePrefixes = nullptr)
        {
            if (program == nullptr)
                return nullptr;

            const auto candidates = variableLookupCandidates(program, name, location, namespacePrefixes);
            for (const auto &decl : program->declarations)
            {
                const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(decl.get());
                if (global == nullptr)
                    continue;
                if (std::find(candidates.begin(), candidates.end(), global->name) == candidates.end())
                    continue;
                if (!canAccessFileScopedDeclaration(global->isPrivate, global->location.file, location))
                    continue;
                return global;
            }

            return nullptr;
        }
    }

    // Function: Analyzer::setEnabledWarnings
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
    void Analyzer::setEnabledWarnings(std::vector<std::string> warnings)
    {
        enabledWarnings_.clear();
        for (auto &warning : warnings)
            enabledWarnings_.insert(std::move(warning));
    }

    // Function: Analyzer::analyze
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
    void Analyzer::analyze(ast::Program &program)
    {
        if (stripSafe_)
        {
            // Struct: SafeStripRegistry
            // Area: semantic analysis and symbol resolution.
            // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
            // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
            // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
            // This is documented in more than one line because local helper types often become maintenance anchors later.
            // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
            // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
            struct SafeStripRegistry
            {
                std::unordered_set<std::string> safeFunctions;
                std::unordered_map<std::string, std::unordered_set<std::string>> safeMethodsByOwner;
            } registry;

            const auto gatherDeclSafeNames = [&](const auto &, const auto &declRef) -> void
            {
                if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(declRef))
                {
                    if (hasSafeAnnotation(fn->annotations))
                        registry.safeFunctions.insert(fn->name);
                    return;
                }
                if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(declRef))
                {
                    for (const auto &method : klass->methods)
                        if (hasSafeAnnotation(method.annotations))
                            registry.safeMethodsByOwner[klass->name].insert(method.name);
                    return;
                }
                if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(declRef))
                {
                    for (const auto &method : tmpl->methods)
                        if (hasSafeAnnotation(method.annotations))
                            registry.safeMethodsByOwner[tmpl->name].insert(method.name);
                    return;
                }
            };

            for (const auto &decl : program.declarations)
                gatherDeclSafeNames(gatherDeclSafeNames, decl.get());

            const auto rootedInSelfOrThis = [&](const auto &self, const ast::Expr &exprRef) -> bool
            {
                if (const auto *var = dynamic_cast<const ast::VariableExpr *>(&exprRef))
                    return var->name == "self" || var->name == "this";
                if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&exprRef))
                    return self(self, *member->object);
                return false;
            };

            const auto isRemovableSafeExpr = [&](const auto &, const ast::Expr &exprRef, const std::string &ownerName, const std::unordered_set<std::string> &localSafe) -> bool
            {
                if (const auto *call = dynamic_cast<const ast::CallExpr *>(&exprRef))
                {
                    if (registry.safeFunctions.contains(call->callee) || localSafe.contains(call->callee))
                        return true;
                    return false;
                }
                if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&exprRef))
                {
                    if (ownerName.empty())
                        return false;
                    const auto it = registry.safeMethodsByOwner.find(ownerName);
                    if (it == registry.safeMethodsByOwner.end())
                        return false;
                    if (!it->second.contains(method->method))
                        return false;
                    return rootedInSelfOrThis(rootedInSelfOrThis, *method->object);
                }
                return false;
            };

            const auto stripBlock = [&](const auto &self, ast::BlockStmt &block, const std::string &ownerName, std::unordered_set<std::string> localSafe) -> void
            {
                for (const auto &stmt : block.statements)
                {
                    if (const auto *local = dynamic_cast<const ast::LocalFunctionDeclStmt *>(stmt.get()))
                    {
                        if (hasSafeAnnotation(local->annotations))
                            localSafe.insert(local->name);
                    }
                }

                std::vector<std::unique_ptr<ast::Stmt>> kept;
                kept.reserve(block.statements.size());
                for (auto &stmt : block.statements)
                {
                    if (auto *local = dynamic_cast<ast::LocalFunctionDeclStmt *>(stmt.get()))
                    {
                        if (local->body)
                            self(self, *local->body, ownerName, localSafe);
                        if (hasSafeAnnotation(local->annotations))
                            continue;
                    }
                    else if (auto *exprStmt = dynamic_cast<ast::ExprStmt *>(stmt.get()))
                    {
                        if (exprStmt->expr && isRemovableSafeExpr(isRemovableSafeExpr, *exprStmt->expr, ownerName, localSafe))
                            continue;
                    }
                    else if (auto *nested = dynamic_cast<ast::BlockStmt *>(stmt.get()))
                    {
                        self(self, *nested, ownerName, localSafe);
                    }
                    else if (auto *ifStmt = dynamic_cast<ast::IfStmt *>(stmt.get()))
                    {
                        if (ifStmt->thenBlock)
                            self(self, *ifStmt->thenBlock, ownerName, localSafe);
                        if (ifStmt->elseBranch)
                        {
                            if (auto *elseBlock = dynamic_cast<ast::BlockStmt *>(ifStmt->elseBranch.get()))
                                self(self, *elseBlock, ownerName, localSafe);
                            else if (auto *elseIf = dynamic_cast<ast::IfStmt *>(ifStmt->elseBranch.get()))
                            {
                                if (elseIf->thenBlock)
                                    self(self, *elseIf->thenBlock, ownerName, localSafe);
                                if (elseIf->elseBranch)
                                {
                                    if (auto *elseElseBlock = dynamic_cast<ast::BlockStmt *>(elseIf->elseBranch.get()))
                                        self(self, *elseElseBlock, ownerName, localSafe);
                                }
                            }
                        }
                    }
                    else if (auto *whileStmt = dynamic_cast<ast::WhileStmt *>(stmt.get()))
                    {
                        if (whileStmt->body)
                            self(self, *whileStmt->body, ownerName, localSafe);
                    }
                    else if (auto *doWhile = dynamic_cast<ast::DoWhileStmt *>(stmt.get()))
                    {
                        if (doWhile->body)
                            self(self, *doWhile->body, ownerName, localSafe);
                    }
                    else if (auto *forStmt = dynamic_cast<ast::ForStmt *>(stmt.get()))
                    {
                        if (auto *initBlock = dynamic_cast<ast::DeclGroupStmt *>(forStmt->initializer.get()))
                        {
                            for (auto &inner : initBlock->statements)
                            {
                                if (auto *innerBlock = dynamic_cast<ast::BlockStmt *>(inner.get()))
                                    self(self, *innerBlock, ownerName, localSafe);
                            }
                        }
                        if (forStmt->body)
                            self(self, *forStmt->body, ownerName, localSafe);
                    }
                    else if (auto *group = dynamic_cast<ast::DeclGroupStmt *>(stmt.get()))
                    {
                        for (auto &inner : group->statements)
                        {
                            if (auto *innerBlock = dynamic_cast<ast::BlockStmt *>(inner.get()))
                                self(self, *innerBlock, ownerName, localSafe);
                        }
                    }
                    else if (auto *switchStmt = dynamic_cast<ast::SwitchStmt *>(stmt.get()))
                    {
                        if (auto *lowered = dynamic_cast<ast::BlockStmt *>(switchStmt->lowered.get()))
                            self(self, *lowered, ownerName, localSafe);
                    }
                    else if (auto *matchStmt = dynamic_cast<ast::MatchStmt *>(stmt.get()))
                    {
                        if (auto *lowered = dynamic_cast<ast::BlockStmt *>(matchStmt->lowered.get()))
                            self(self, *lowered, ownerName, localSafe);
                    }
                    kept.push_back(std::move(stmt));
                }
                block.statements = std::move(kept);
            };

            for (auto &decl : program.declarations)
            {
                if (auto *fn = dynamic_cast<ast::FunctionDecl *>(decl.get()))
                {
                    if (fn->body)
                        stripBlock(stripBlock, *fn->body, std::string{}, {});
                }
                else if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
                {
                    for (auto &method : klass->methods)
                        if (method.body)
                            stripBlock(stripBlock, *method.body, klass->name, {});
                    klass->methods.erase(std::remove_if(klass->methods.begin(), klass->methods.end(), [](const ast::MemberFunctionDecl &method)
                                                        { return hasSafeAnnotation(method.annotations); }),
                                         klass->methods.end());
                }
                else if (auto *tmpl = dynamic_cast<ast::TypeTemplateDecl *>(decl.get()))
                {
                    for (auto &method : tmpl->methods)
                        if (method.body)
                            stripBlock(stripBlock, *method.body, tmpl->name, {});
                    tmpl->methods.erase(std::remove_if(tmpl->methods.begin(), tmpl->methods.end(), [](const ast::MemberFunctionDecl &method)
                                                       { return hasSafeAnnotation(method.annotations); }),
                                        tmpl->methods.end());
                }
            }

            program.declarations.erase(std::remove_if(program.declarations.begin(), program.declarations.end(), [](const std::unique_ptr<ast::Decl> &decl)
                                                      {
                if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                    return hasSafeAnnotation(fn->annotations);
                return false; }),
                                       program.declarations.end());
        }

        functions_.clear();
        privateFunctions_.clear();
        functionTemplates_.clear();
        privateFunctionTemplates_.clear();
        implicitStructFunctionTemplates_.clear();
        deferredAnyFunctionTemplates_.clear();
        classes_.clear();
        privateClasses_.clear();
        enums_.clear();
        privateEnums_.clear();
        typeTemplates_.clear();
        privateTypeTemplates_.clear();
        typeAliases_.clear();
        privateTypeAliases_.clear();
        scopes_.clear();
        variableDeclScopes_.clear();
        localFunctionScopes_.clear();
        localClassScopes_.clear();
        globalVariableFallbacks_.clear();
        emittedAnnotationWarnings_.clear();
        generatedLocalFunctionDecls_.clear();
        generatedLocalTypeDecls_.clear();
        localFunctionCounter_ = 0;
        localTypeCounter_ = 0;
        currentReturnType_ = core::TypeRef{};
        currentReturnTypeRef_ = nullptr;
        currentClass_ = nullptr;
        loopDepth_ = 0;
        switchDepth_ = 0;
        currentNamespaceLookupPrefixes_.clear();
        currentProgram_ = &program;
        detail::g_fileVisibilityProgram = &program;

        pushScope();

        instantiateProgramTemplates(program);
        materializeExternTemplateSpecializations(program);
        collectTypeTemplates(program);
        collectTypeAliases(program);
        resolveUsingQualifiedTypes(program);
        resolveTypeAliases(program);
        instantiateTypeTemplates(program);
        collectClasses(program);
        collectEnums(program);
        collectFunctions(program);
        collectGlobalVariables(program);

        for (auto &decl : program.declarations)
        {
            if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
                analyzeClassFields(*klass);
        }

        for (auto &decl : program.declarations)
        {
            if (auto *klass = dynamic_cast<ast::ClassDecl *>(decl.get()))
            {
                for (auto &method : klass->methods)
                    analyzeClassMethod(*klass, method);
            }
            else if (auto *function = dynamic_cast<ast::FunctionDecl *>(decl.get()))
            {
                if (!function->templateParameters.empty())
                {
                    if (parameterListHasStructRefPlaceholder(function->parameters))
                    {
                        if (hasEntryAnnotation(function->annotations))
                            core::throwDiagnostic(function->location, "#[entry] cannot be applied to implicit struct template functions");
                        continue;
                    }
                    if (functionHasDeferredAny(*function))
                    {
                        if (hasEntryAnnotation(function->annotations))
                            core::throwDiagnostic(function->location, "#[entry] cannot be applied to functions with unresolved any parameters or return types");
                        continue;
                    }
                    continue;
                }
                if (parameterListHasStructRefPlaceholder(function->parameters))
                {
                    if (hasEntryAnnotation(function->annotations))
                        core::throwDiagnostic(function->location, "#[entry] cannot be applied to implicit struct template functions");
                    continue;
                }
                if (functionHasDeferredAny(*function))
                {
                    if (hasEntryAnnotation(function->annotations))
                        core::throwDiagnostic(function->location, "#[entry] cannot be applied to functions with unresolved any parameters or return types");
                    continue;
                }
                analyzeFunction(*function);
            }
        }

        const ast::FunctionDecl *annotatedEntry = nullptr;
        const ast::FunctionDecl *namedMain = nullptr;
        for (const auto &decl : program.declarations)
        {
            const auto *function = dynamic_cast<const ast::FunctionDecl *>(decl.get());
            if (function == nullptr || !function->templateParameters.empty())
                continue;
            if (hasEntryAnnotation(function->annotations))
            {
                if (annotatedEntry != nullptr && annotatedEntry != function)
                    core::throwDiagnostic(function->location, "multiple #[entry] functions found; keep only one global entry point");
                annotatedEntry = function;
            }
            if (function->name == "main")
                namedMain = function;
        }

        if (annotatedEntry != nullptr && namedMain != nullptr && annotatedEntry != namedMain)
            core::throwDiagnostic(annotatedEntry->location, "entry point is ambiguous: use either #[entry] or pub fn main(): int, not both");

        const ast::FunctionDecl *selectedEntry = annotatedEntry != nullptr ? annotatedEntry : namedMain;
        if (requireEntryPoint_ && !isSharedBuild_)
        {
            if (selectedEntry == nullptr)
                core::throwDiagnostic(program.location, "missing entry point: pub fn main(): int { ... } or #[entry] fn start(): int { ... }");
            if (selectedEntry->returnType.kind != core::BuiltinTypeKind::Int)
                core::throwDiagnostic(selectedEntry->location, "entry point must return int");
        }

        currentReturnTypeRef_ = nullptr;
        popScope();

        for (auto &decl : generatedLocalFunctionDecls_)
            program.declarations.push_back(std::move(decl));
        generatedLocalFunctionDecls_.clear();
        for (auto &decl : generatedLocalTypeDecls_)
            program.declarations.push_back(std::move(decl));
        generatedLocalTypeDecls_.clear();
    }

    // Function: Analyzer::validateMainSignature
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
    void Analyzer::validateMainSignature(const ast::FunctionDecl &function) const
    {
        if (function.isPrivate)
            core::throwDiagnostic(function.location, "main must be declared as 'pub fn main' so the entry symbol is exported to the linker");
        if (function.returnType.kind != core::BuiltinTypeKind::Int)
            core::throwDiagnostic(function.location, "main must return int");
        if (function.parameters.size() > 2)
            core::throwDiagnostic(function.location, "main supports at most two parameters right now");
        if (!function.parameters.empty())
        {
            const auto &argc = function.parameters[0].type;
            if (!argc.isInt() && !argc.isUInt())
                core::throwDiagnostic(function.parameters[0].location, "main parameter 1 must be int or uint");
        }
        if (function.parameters.size() == 2)
        {
            const auto &argv = function.parameters[1].type;
            const auto elem = argv.arrayElementType();
            const bool argvIsCharPointerArray = argv.isArray() && elem.isPointer() && elem.pointeeType().isChar();
            if (!argvIsCharPointerArray)
                core::throwDiagnostic(function.parameters[1].location, "main parameter 2 must be declared as argv[]: char*");
        }
    }

    namespace detail
    {
        void emitClassWarningsHelper(const ClassSymbol &klass,
                                     const core::SourceLocation &location,
                                     std::unordered_set<std::string> &emittedAnnotationWarnings)
        {
            const std::string prefix = klass.sourceFile + ":" + std::to_string(location.line) + ":" + std::to_string(location.column) + ":struct:" + klass.name + ":";
            if (klass.deprecated)
            {
                const auto key = prefix + "deprecated";
                if (emittedAnnotationWarnings.insert(key).second)
                    core::emitWarning(location, "use of deprecated type '" + klass.name + "'");
            }
            if (klass.unsafe)
            {
                const auto key = prefix + "unsafe";
                if (emittedAnnotationWarnings.insert(key).second)
                    core::emitWarning(location, "use of unsafe type '" + klass.name + "'");
            }
            if (!klass.customWarning.empty())
            {
                const auto key = prefix + "warning";
                if (emittedAnnotationWarnings.insert(key).second)
                    core::emitWarning(location, klass.customWarning);
            }
            for (const auto &message : klass.extraUseWarnings)
            {
                const auto key = prefix + message;
                if (emittedAnnotationWarnings.insert(key).second)
                    core::emitWarning(location, message);
            }
        }
    }

    // Function: Analyzer::requireFunction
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
    const FunctionSymbol &Analyzer::requireFunction(const std::string &name, const core::SourceLocation &location) const
    {
        std::vector<core::TypeRef> noArgs;
        return requireFunction(name, noArgs, location);
    }

    // Function: Analyzer::requireFunction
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
    const FunctionSymbol &Analyzer::requireFunction(const std::string &name, const std::vector<core::TypeRef> &argumentTypes, const core::SourceLocation &location) const
    {
        const auto canonicalizeTypeForFile = [&](core::TypeRef type, const std::string &file) -> core::TypeRef
        {
            if (file.empty())
                return type;
            const core::SourceLocation typeLocation{file, location.line, location.column};
            resolveUsingQualifiedType(type, file);
            type = resolveAliasType(type, typeLocation);
            type = lowerEnumType(type, typeLocation);
            if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                type.name = concretizeClassTypeName(type);
            return type;
        };

        const auto isCorePath = [](const std::string &text) -> bool
        {
            if (text.empty())
                return false;
            const char *home = std::getenv("HOME");
            if (home == nullptr || std::string(home).empty())
                return false;

            const auto exactRoot = (std::filesystem::path(home) / ".rail" / "core").lexically_normal().string();
            auto rootPrefix = exactRoot;
            if (!rootPrefix.empty() && rootPrefix.back() != std::filesystem::path::preferred_separator)
                rootPrefix.push_back(std::filesystem::path::preferred_separator);

            const auto normalized = std::filesystem::path(text).lexically_normal().string();
            return normalized == exactRoot || normalized.rfind(rootPrefix, 0) == 0;
        };

        const auto overloadKeyFor = [&](const std::string &qualifiedName) -> std::string
        {
            std::string overloadKey = qualifiedName;
            overloadKey += "(";
            for (std::size_t i = 0; i < argumentTypes.size(); ++i)
            {
                if (i != 0)
                    overloadKey += ",";
                overloadKey += core::toString(canonicalizeTypeForFile(argumentTypes[i], location.file));
            }
            overloadKey += ")";
            return overloadKey;
        };

        std::vector<std::string> candidateFamilies;
        std::unordered_set<std::string> seenFamilyNames;
        const auto pushCandidateFamily = [&](std::string candidate)
        {
            if (candidate.empty())
                return;
            candidate = expandQualifiedAlias(candidate, location);
            if (!seenFamilyNames.insert(candidate).second)
                return;
            candidateFamilies.push_back(std::move(candidate));
        };

        const bool requestedQualifiedName = hasTopLevelNamespaceSeparator(name);
        pushCandidateFamily(name);

        if (requestedQualifiedName)
        {
            const auto ownerSplit = findLastTopLevelNamespaceSeparator(name);
            if (ownerSplit != std::string::npos)
            {
                const std::string owner = name.substr(0, ownerSplit);
                const std::string member = name.substr(ownerSplit + 2);
                const core::SourceLocation ownerLocation{location.file, location.line, location.column};

                auto pushResolvedOwnerFamily = [&](const std::string &resolvedOwner)
                {
                    if (resolvedOwner.empty())
                        return;
                    pushCandidateFamily(resolvedOwner + "::" + member);
                    const std::string resolvedFamily = canonicalClassFamilyName(resolvedOwner);
                    if (resolvedFamily != resolvedOwner)
                        pushCandidateFamily(resolvedFamily + "::" + member);
                };

                if (!owner.empty())
                {
                    const std::string ownerFamily = canonicalClassFamilyName(owner);

                    if (const auto local = resolveLocalClassName(owner); local)
                        pushResolvedOwnerFamily(*local);
                    if (ownerFamily != owner)
                    {
                        if (const auto localFamily = resolveLocalClassName(ownerFamily); localFamily)
                            pushResolvedOwnerFamily(*localFamily);
                    }

                    if (!ownerFamily.empty() && !hasTopLevelNamespaceSeparator(ownerFamily))
                    {
                        if (const auto resolvedFamily = resolveUsingClassName(ownerFamily, ownerLocation); resolvedFamily)
                            pushResolvedOwnerFamily(*resolvedFamily);
                    }

                    core::TypeRef ownerType{core::BuiltinTypeKind::Class, owner};
                    resolveUsingQualifiedType(ownerType, location.file);
                    ownerType = resolveAliasType(ownerType, ownerLocation);
                    ownerType = lowerEnumType(ownerType, ownerLocation);
                    if (ownerType.kind == core::BuiltinTypeKind::Class && !ownerType.name.empty())
                    {
                        if (!ownerType.genericArguments.empty())
                            ownerType.name = concretizeClassTypeName(ownerType);
                        pushResolvedOwnerFamily(ownerType.name);
                    }
                    else if (ownerFamily != owner)
                    {
                        core::TypeRef familyOwnerType{core::BuiltinTypeKind::Class, ownerFamily};
                        resolveUsingQualifiedType(familyOwnerType, location.file);
                        familyOwnerType = resolveAliasType(familyOwnerType, ownerLocation);
                        familyOwnerType = lowerEnumType(familyOwnerType, ownerLocation);
                        if (familyOwnerType.kind == core::BuiltinTypeKind::Class && !familyOwnerType.name.empty())
                        {
                            if (!familyOwnerType.genericArguments.empty())
                                familyOwnerType.name = concretizeClassTypeName(familyOwnerType);
                            pushResolvedOwnerFamily(familyOwnerType.name);
                        }
                    }
                }
            }
        }
        else
        {
            if (const auto aliasTarget = symbolAliasTargetForFile(name, location.file); aliasTarget)
                pushCandidateFamily(*aliasTarget);

            if (currentProgram_ != nullptr)
            {
                if (const auto moduleIt = currentProgram_->imports.moduleNamesByFile.find(location.file);
                    moduleIt != currentProgram_->imports.moduleNamesByFile.end() && !moduleIt->second.empty())
                {
                    pushCandidateFamily(moduleIt->second + "::" + name);
                }
            }

            for (const auto &prefix : currentNamespaceLookupPrefixes_)
            {
                if (!prefix.empty())
                    pushCandidateFamily(prefix + "::" + name);
            }

            for (const auto &ns : usingNamespacesForFile(location.file))
            {
                if (!ns.empty())
                    pushCandidateFamily(ns + "::" + name);
            }

            if (const auto resolved = resolveUsingFunctionName(name, location); resolved)
                pushCandidateFamily(*resolved);
        }

        std::vector<const FunctionSymbol *> candidates;
        std::unordered_set<std::string> seenCandidateIdentities;
        const auto appendCandidate = [&](const FunctionSymbol &symbol)
        {
            if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                return;
            const std::string identity = !symbol.overloadKey.empty() ? symbol.overloadKey : symbol.name;
            if (!seenCandidateIdentities.insert(identity).second)
                return;
            candidates.push_back(&symbol);
        };

        const auto normalizedFileKey = [](const std::string &text) -> std::string
        {
            if (text.empty())
                return {};
            return std::filesystem::path(text).lexically_normal().string();
        };

        const auto sameFileIdentity = [&](const std::string &a, const std::string &b) -> bool
        {
            if (a == b)
                return true;
            if (a.empty() || b.empty())
                return false;
            return normalizedFileKey(a) == normalizedFileKey(b);
        };

        const auto appendDirectProbeMatches = [&](const std::string &probe)
        {
            if (probe.empty())
                return;

            if (const auto privateIt = privateFunctions_.find(location.file + "::" + probe); privateIt != privateFunctions_.end())
                appendCandidate(privateIt->second);
            if (const auto publicIt = functions_.find(probe); publicIt != functions_.end())
                appendCandidate(publicIt->second);

            for (const auto &[privateKey, symbol] : privateFunctions_)
            {
                (void)privateKey;
                if (functionSymbolMatchesProbe(symbol, probe))
                    appendCandidate(symbol);
            }
            for (const auto &[key, symbol] : functions_)
            {
                (void)key;
                if (functionSymbolMatchesProbe(symbol, probe))
                    appendCandidate(symbol);
            }
        };

        const auto collectExactOverloadMatches = [&](const std::string &qualifiedName)
        {
            if (qualifiedName.empty())
                return;
            appendDirectProbeMatches(qualifiedName);
            const std::string overloadKey = overloadKeyFor(qualifiedName);
            if (const auto privateIt = privateFunctions_.find(location.file + "::" + overloadKey); privateIt != privateFunctions_.end())
                appendCandidate(privateIt->second);
            if (const auto publicIt = functions_.find(overloadKey); publicIt != functions_.end())
                appendCandidate(publicIt->second);
            appendDirectProbeMatches(overloadKey);
        };

        if (requestedQualifiedName)
        {
            const auto splitQualifiedMember = [](const std::string &qualified) -> std::pair<std::string, std::string>
            {
                const auto split = findLastTopLevelNamespaceSeparator(qualified);
                if (split == std::string::npos)
                    return {std::string{}, qualified};
                return {qualified.substr(0, split), qualified.substr(split + 2)};
            };

            const auto [requestedOwner, requestedMember] = splitQualifiedMember(name);
            const std::string requestedOwnerFamily = canonicalClassFamilyName(requestedOwner);
            const std::string requestedOwnerLeaf = topLevelNamespaceLeaf(requestedOwnerFamily);

            const auto ownerMatchesByVisibleFamily = [&](const std::string &symbolOwner,
                                                        const std::string &sourceFile) -> bool
            {
                if (requestedOwner.empty() || requestedMember.empty() || symbolOwner.empty())
                    return false;

                const std::string symbolOwnerFamily = canonicalClassFamilyName(symbolOwner);
                if (symbolOwnerFamily == requestedOwnerFamily)
                    return true;

                const std::string symbolOwnerLeaf = topLevelNamespaceLeaf(symbolOwnerFamily);
                if (symbolOwnerLeaf != requestedOwnerLeaf)
                    return false;

                if (!hasTopLevelNamespaceSeparator(requestedOwnerFamily))
                {
                    return isQualifiedNamespaceAccessible(symbolOwnerFamily, location.file) ||
                           isQualifiedNamespaceAccessible(symbolOwner, location.file) ||
                           isCorePath(sourceFile);
                }

                return isQualifiedNamespaceAccessible(symbolOwnerFamily, location.file) ||
                       isQualifiedNamespaceAccessible(symbolOwner, location.file);
            };

            const auto collectQualifiedFamilyFallbacks = [&](const auto &table)
            {
                for (const auto &[key, symbol] : table)
                {
                    (void)key;
                    if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                        continue;
                    const auto [symbolOwner, symbolMember] = splitQualifiedMember(symbol.name);
                    if (symbolMember != requestedMember)
                        continue;
                    if (!ownerMatchesByVisibleFamily(symbolOwner, symbol.sourceFile))
                        continue;
                    pushCandidateFamily(symbol.name);
                }
            };

            collectQualifiedFamilyFallbacks(privateFunctions_);
            collectQualifiedFamilyFallbacks(functions_);
        }

        for (const auto &family : candidateFamilies)
            collectExactOverloadMatches(family);

        const auto collectNameMatches = [&](const std::string &qualifiedName, bool sameFileOnly)
        {
            if (qualifiedName.empty())
                return;
            for (const auto &[privateKey, symbol] : privateFunctions_)
            {
                (void)privateKey;
                if (sameFileOnly && !sameFileIdentity(symbol.sourceFile, location.file))
                    continue;
                if (functionSymbolMatchesProbe(symbol, qualifiedName))
                    appendCandidate(symbol);
            }
            for (const auto &[key, symbol] : functions_)
            {
                (void)key;
                if (sameFileOnly && !sameFileIdentity(symbol.sourceFile, location.file))
                    continue;
                if (functionSymbolMatchesProbe(symbol, qualifiedName))
                    appendCandidate(symbol);
            }
        };

        if (candidates.empty())
        {
            for (const auto &family : candidateFamilies)
                collectNameMatches(family, false);
        }

        if (candidates.empty() && !requestedQualifiedName)
        {
            const auto collectLeafMatches = [&](const auto &table)
            {
                for (const auto &[key, symbol] : table)
                {
                    (void)key;
                    const auto split = findLastTopLevelNamespaceSeparator(symbol.name);
                    const std::string owner = split == std::string::npos ? std::string{} : symbol.name.substr(0, split);
                    const std::string leaf = split == std::string::npos ? symbol.name : symbol.name.substr(split + 2);
                    if (leaf != name)
                        continue;
                    if (!owner.empty() && !isQualifiedNamespaceAccessible(owner, location.file) && !isCorePath(symbol.sourceFile))
                        continue;
                    appendCandidate(symbol);
                }
            };

            collectLeafMatches(privateFunctions_);
            collectLeafMatches(functions_);
        }

        if (candidates.empty())
            core::throwDiagnostic(location, "unknown function: " + name);

        const auto narrowToExactNamedMatches = [&](std::vector<const FunctionSymbol *> pool) -> std::vector<const FunctionSymbol *>
        {
            if (pool.size() <= 1)
                return pool;

            std::vector<const FunctionSymbol *> exactFamilies;
            for (const auto *candidate : pool)
            {
                if (candidate == nullptr)
                    continue;
                if (std::find(candidateFamilies.begin(), candidateFamilies.end(), candidate->name) != candidateFamilies.end())
                    exactFamilies.push_back(candidate);
            }
            if (exactFamilies.size() == 1)
                return exactFamilies;
            return pool;
        };

        candidates = narrowToExactNamedMatches(std::move(candidates));

        const auto conversionCost = [&](const core::TypeRef &actualType,
                                        const core::TypeRef &expectedType,
                                        const core::TypeRef &expectedAtCallSite) -> int
        {
            const auto exactTypeCost = [&](const core::TypeRef &expected) -> int
            {
                if (actualType == expected)
                    return 0;
                if (actualType.isNumeric() && expected.isNumeric())
                {
                    if ((actualType.isFloat() || actualType.isDouble()) && (expected.isFloat() || expected.isDouble()))
                        return 1;
                    if ((actualType.isFloat() || actualType.isDouble()) != (expected.isFloat() || expected.isDouble()))
                        return 3;
                    if ((actualType.isLong() && expected.kind == core::BuiltinTypeKind::Int) ||
                        (actualType.kind == core::BuiltinTypeKind::Int && expected.isLong()))
                        return 1;
                    if (actualType.isUInt() != expected.isUInt())
                        return 2;
                    return 1;
                }
                if (actualType.isArray() && expected.isPointer())
                    return 1;
                if (hasImplicitAliasConversion(actualType, expected, location) ||
                    hasImplicitAliasConversion(actualType, expectedAtCallSite, location))
                    return 2;
                if (hasImplicitFactoryConversion(actualType, expected, location) ||
                    hasImplicitFactoryConversion(actualType, expectedAtCallSite, location))
                    return 3;
                if ((actualType.isPointer() && (expected.isInt() || expected.isUInt())) ||
                    (expected.isPointer() && (actualType.isInt() || actualType.isUInt())))
                    return 4;
                if (actualType.kind == core::BuiltinTypeKind::Unknown || expected.kind == core::BuiltinTypeKind::Unknown)
                    return 6;
                return 8;
            };

            return std::min(exactTypeCost(expectedType), exactTypeCost(expectedAtCallSite));
        };

        if (argumentTypes.empty())
        {
            if (candidates.size() != 1)
                core::throwDiagnostic(location, "ambiguous overloaded function: " + name);
            return *candidates.front();
        }

        std::vector<const FunctionSymbol *> exact;
        std::vector<const FunctionSymbol *> compatible;
        std::unordered_map<const FunctionSymbol *, int> compatibilityScores;
        std::unordered_map<const FunctionSymbol *, std::size_t> rawSpecificityPenalties;
        std::unordered_map<const FunctionSymbol *, std::size_t> specificityPenalties;
        for (const auto *candidate : candidates)
        {
            const bool variadic = !candidate->parameters.empty() && candidate->parameters.back().isVariadic;
            const std::size_t fixedCount = variadic ? candidate->parameters.size() - 1 : candidate->parameters.size();
            if ((!variadic && argumentTypes.size() != candidate->parameters.size()) || (variadic && argumentTypes.size() < fixedCount))
                continue;
            bool allExact = true;
            bool allCompatible = true;
            int totalScore = variadic ? 16 : 0;
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                const auto actualCanonical = canonicalizeTypeForFile(argumentTypes[i], location.file);
                const auto expectedCanonical = canonicalizeTypeForFile(candidate->parameters[i].type,
                                                                      candidate->sourceFile.empty() ? location.file : candidate->sourceFile);
                const auto expectedAtCallSite = canonicalizeTypeForFile(candidate->parameters[i].type, location.file);
                const bool exactMatch = (actualCanonical == expectedCanonical) || (actualCanonical == expectedAtCallSite);
                if (!exactMatch)
                    allExact = false;
                if (!(isImplicitlyConvertibleInContext(actualCanonical, expectedCanonical, location) ||
                      isImplicitlyConvertibleInContext(actualCanonical, expectedAtCallSite, location)))
                {
                    allCompatible = false;
                    break;
                }
                totalScore += conversionCost(actualCanonical, expectedCanonical, expectedAtCallSite);
            }
            if (!allCompatible)
                continue;
            if (allExact && argumentTypes.size() == fixedCount)
                exact.push_back(candidate);
            compatible.push_back(candidate);
            compatibilityScores[candidate] = totalScore;

            std::size_t rawPenalty = 0;
            for (std::size_t i = 0; i < fixedCount; ++i)
            {
                const auto actualCanonical = canonicalizeTypeForFile(argumentTypes[i], location.file);
                const auto expectedCanonical = canonicalizeTypeForFile(candidate->parameters[i].type,
                                                                      candidate->sourceFile.empty() ? location.file : candidate->sourceFile);
                const auto expectedAtCallSite = canonicalizeTypeForFile(candidate->parameters[i].type, location.file);
                if (actualCanonical != expectedCanonical && actualCanonical != expectedAtCallSite)
                    ++rawPenalty;
            }
            rawSpecificityPenalties[candidate] = rawPenalty;
            specificityPenalties[candidate] = (candidate != nullptr && candidate->decl != nullptr)
                                                 ? parameterTemplatePlaceholderPenalty(candidate->parameters, candidate->decl->templateParameters)
                                                 : 0;
        }

        const auto pickMostSpecificFunction = [&](const std::vector<const FunctionSymbol *> &pool) -> const FunctionSymbol *
        {
            const FunctionSymbol *best = nullptr;
            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
            bool tied = false;
            for (const auto *candidate : pool)
            {
                const auto rawPenalty = rawSpecificityPenalties.contains(candidate) ? rawSpecificityPenalties.at(candidate) : 0;
                const auto penalty = specificityPenalties.contains(candidate) ? specificityPenalties.at(candidate) : 0;
                if (best == nullptr || rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))
                {
                    best = candidate;
                    bestRawPenalty = rawPenalty;
                    bestPenalty = penalty;
                    tied = false;
                }
                else if (rawPenalty == bestRawPenalty && penalty == bestPenalty)
                {
                    tied = true;
                }
            }
            return tied ? nullptr : best;
        };

        if (exact.size() == 1)
            return *exact.front();
        if (exact.size() > 1)
        {
            if (const auto *best = pickMostSpecificFunction(exact))
                return *best;
            core::throwDiagnostic(location, "ambiguous overloaded function: " + name);
        }
        if (compatible.size() == 1)
            return *compatible.front();
        if (compatible.size() > 1)
        {
            const FunctionSymbol *best = nullptr;
            int bestScore = 0;
            std::size_t bestRawPenalty = std::numeric_limits<std::size_t>::max();
            std::size_t bestPenalty = std::numeric_limits<std::size_t>::max();
            bool tied = false;
            for (const auto *candidate : compatible)
            {
                const int score = compatibilityScores.contains(candidate) ? compatibilityScores.at(candidate) : 1000000;
                const auto rawPenalty = rawSpecificityPenalties.contains(candidate) ? rawSpecificityPenalties.at(candidate) : 0;
                const auto penalty = specificityPenalties.contains(candidate) ? specificityPenalties.at(candidate) : 0;
                if (best == nullptr || score < bestScore || (score == bestScore && (rawPenalty < bestRawPenalty || (rawPenalty == bestRawPenalty && penalty < bestPenalty))))
                {
                    best = candidate;
                    bestScore = score;
                    bestRawPenalty = rawPenalty;
                    bestPenalty = penalty;
                    tied = false;
                }
                else if (score == bestScore && rawPenalty == bestRawPenalty && penalty == bestPenalty)
                {
                    tied = true;
                }
            }
            if (best != nullptr && !tied)
                return *best;
        }

        std::vector<core::DiagnosticNote> overloadNotes;
        if (!candidates.empty())
        {
            std::string actualTypes = "actual argument types: (";
            for (std::size_t i = 0; i < argumentTypes.size(); ++i)
            {
                if (i != 0)
                    actualTypes += ", ";
                actualTypes += core::toString(canonicalizeTypeForFile(argumentTypes[i], location.file));
            }
            actualTypes += ")";
            overloadNotes.push_back(core::DiagnosticNote{location, actualTypes});

            for (const auto *candidate : candidates)
            {
                if (candidate == nullptr)
                    continue;
                std::string candidateSig = "candidate: " + candidate->name + "(";
                for (std::size_t i = 0; i < candidate->parameters.size(); ++i)
                {
                    if (i != 0)
                        candidateSig += ", ";
                    candidateSig += core::toString(canonicalizeTypeForFile(candidate->parameters[i].type,
                                                                          candidate->sourceFile.empty() ? location.file : candidate->sourceFile));
                    if (candidate->parameters[i].isVariadic)
                        candidateSig += "...";
                }
                candidateSig += ")";
                overloadNotes.push_back(core::DiagnosticNote{candidate->decl != nullptr ? candidate->decl->location : location, candidateSig});
            }
        }
        core::throwDiagnostic(location, "no overload matches function: " + name,
                              "check argument types at the call site and compare them with the candidate signatures below",
                              std::move(overloadNotes));
    }

    // Function: Analyzer::lookupClassLike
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
    const ClassSymbol *Analyzer::lookupClassLike(const std::string &candidate, const core::SourceLocation &location) const
    {
        if (candidate.empty())
            return nullptr;

        if (const auto local = resolveLocalClassName(candidate); local)
        {
            const std::string localPrivateKey = location.file + "::" + *local;
            if (const auto privateIt = privateClasses_.find(localPrivateKey); privateIt != privateClasses_.end())
                return &privateIt->second;
            if (const auto it = classes_.find(*local); it != classes_.end())
                return &it->second;
        }

        const std::string privateKey = location.file + "::" + candidate;
        if (const auto privateIt = privateClasses_.find(privateKey); privateIt != privateClasses_.end())
            return &privateIt->second;

        for (const auto &[key, symbol] : privateClasses_)
        {
            (void)key;
            if (symbol.name == candidate && canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                return &symbol;
        }

        if (const auto it = classes_.find(candidate); it != classes_.end())
        {
            if (canAccessFileScopedDeclaration(it->second.isPrivate, it->second.sourceFile, location))
                return &it->second;
        }

        return nullptr;
    }

    // Function: Analyzer::requireClass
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
    const ClassSymbol &Analyzer::requireClass(const std::string &name, const core::SourceLocation &location) const
    {
        const std::string lookupName = expandQualifiedAlias(name, location);
        if (const auto *found = lookupClassLike(lookupName, location))
            return *found;

        const std::string lookupFamily = canonicalClassFamilyName(lookupName);
        if (lookupFamily != lookupName)
        {
            if (const auto *found = lookupClassLike(lookupFamily, location))
                return *found;
        }

        if (const auto resolved = resolveUsingClassName(lookupName, location); resolved)
        {
            if (const auto *found = lookupClassLike(*resolved, location))
                return *found;

            const std::string resolvedFamily = canonicalClassFamilyName(*resolved);
            if (resolvedFamily != *resolved)
            {
                if (const auto *found = lookupClassLike(resolvedFamily, location))
                    return *found;
            }

        }


        core::throwDiagnostic(location, "unknown type: " + name);
    }

    // Function: Analyzer::hasImplicitFactoryConversion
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
    bool Analyzer::hasImplicitFactoryConversion(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const
    {
        if (!to.isClass())
            return false;

        const std::string probe = to.name + "::from";
        const auto matchesFactory = [&](const FunctionSymbol &symbol) -> bool
        {
            if (!functionSymbolMatchesProbe(symbol, probe))
                return false;
            if (symbol.parameters.size() != 1)
                return false;
            if (!canAccessFileScopedDeclaration(symbol.isPrivate, symbol.sourceFile, location))
                return false;
            return core::isImplicitlyConvertible(from, symbol.parameters.front().type) &&
                   core::isImplicitlyConvertible(symbol.returnType, to);
        };

        for (const auto &[key, symbol] : privateFunctions_)
        {
            (void)key;
            if (matchesFactory(symbol))
                return true;
        }
        for (const auto &[key, symbol] : functions_)
        {
            (void)key;
            if (matchesFactory(symbol))
                return true;
        }
        return false;
    }

    // Function: Analyzer::hasImplicitAliasConversion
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
    bool Analyzer::hasImplicitAliasConversion(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const
    {
        auto canonicalize = [&](core::TypeRef type) -> core::TypeRef
        {
            resolveUsingQualifiedType(type, location.file);
            type = resolveAliasType(type, location);
            if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                type.name = concretizeClassTypeName(type);
            return type;
        };

        const auto probeTargetAlias = [&](const core::TypeRef &actual, const core::TypeRef &target) -> bool
        {
            if (!target.isClass())
                return false;
            const auto *klass = lookupClassLike(target.name, location);
            if (klass == nullptr || !klass->hasImplicitAlias)
                return false;
            auto aliasType = canonicalize(klass->implicitAliasType);
            return core::isImplicitlyConvertible(actual, aliasType) &&
                   (hasImplicitFactoryConversion(actual, target, location) || hasImplicitFactoryConversion(aliasType, target, location));
        };

        const auto probeSourceAlias = [&](const core::TypeRef &actual, const core::TypeRef &target) -> bool
        {
            if (!actual.isClass())
                return false;
            const auto *klass = lookupClassLike(actual.name, location);
            if (klass == nullptr || !klass->hasImplicitAlias)
                return false;
            auto aliasType = canonicalize(klass->implicitAliasType);
            return core::isImplicitlyConvertible(aliasType, target);
        };

        return probeTargetAlias(from, to) || probeSourceAlias(from, to);
    }

    // Function: Analyzer::isImplicitlyConvertibleInContext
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
    bool Analyzer::isImplicitlyConvertibleInContext(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const
    {
        auto canonicalize = [&](core::TypeRef type) -> core::TypeRef
        {
            resolveUsingQualifiedType(type, location.file);
            type = resolveAliasType(type, location);
            if (type.kind == core::BuiltinTypeKind::Class && !type.genericArguments.empty())
                type.name = concretizeClassTypeName(type);
            return type;
        };

        const auto canonicalFrom = canonicalize(from);
        const auto canonicalTo = canonicalize(to);

        return core::isImplicitlyConvertible(canonicalFrom, canonicalTo) ||
               hasImplicitFactoryConversion(canonicalFrom, canonicalTo, location) ||
               hasImplicitAliasConversion(canonicalFrom, canonicalTo, location) ||
               core::isImplicitlyConvertible(from, to) ||
               hasImplicitFactoryConversion(from, to, location) ||
               hasImplicitAliasConversion(from, to, location);
    }

    // Function: Analyzer::requireVariable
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
    VariableSymbol &Analyzer::requireVariable(const std::string &name, const core::SourceLocation &location)
    {
        const std::string expandedName = expandQualifiedAlias(name, location);
        std::vector<std::string> lookupNames{expandedName};
        if (expandedName != name)
            lookupNames.push_back(name);
        if (!hasTopLevelNamespaceSeparator(expandedName))
        {
            if (const auto symbolAlias = symbolAliasTargetForFile(name, location.file); symbolAlias)
                lookupNames.push_back(*symbolAlias);
            if (currentProgram_ != nullptr)
            {
                const auto extra = variableLookupCandidates(currentProgram_, name, location, &currentNamespaceLookupPrefixes_);
                for (const auto &candidate : extra)
                    if (std::find(lookupNames.begin(), lookupNames.end(), candidate) == lookupNames.end())
                        lookupNames.push_back(candidate);
            }
        }
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            for (const auto &lookupName : lookupNames)
            {
                const auto found = it->find(lookupName);
                if (found != it->end())
                {
                    if (!canAccessFileScopedDeclaration(found->second.isPrivate, found->second.sourceFile, location))
                        core::throwDiagnostic(location, "global variable '" + expandedName + "' is private to file '" + found->second.sourceFile + "'");
                    return found->second;
                }
            }
        }
        for (const auto &lookupName : lookupNames)
        {
            if (const auto *global = findVisibleProgramGlobal(currentProgram_, lookupName, location, &currentNamespaceLookupPrefixes_); global != nullptr)
            {
                if (scopes_.empty())
                    pushScope();
                auto &globalScope = scopes_.front();
                auto [it, inserted] = globalScope.emplace(global->name, VariableSymbol{global->name, global->type, global->isMutable, global->isPrivate, global->location.file});
                (void)inserted;
                return it->second;
            }
        }
        core::throwDiagnostic(location, "unknown variable: " + expandedName);
    }

    // Function: Analyzer::requireVariable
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
    const VariableSymbol &Analyzer::requireVariable(const std::string &name, const core::SourceLocation &location) const
    {
        const std::string expandedName = expandQualifiedAlias(name, location);
        std::vector<std::string> lookupNames{expandedName};
        if (expandedName != name)
            lookupNames.push_back(name);
        if (!hasTopLevelNamespaceSeparator(expandedName))
        {
            if (const auto symbolAlias = symbolAliasTargetForFile(name, location.file); symbolAlias)
                lookupNames.push_back(*symbolAlias);
            if (currentProgram_ != nullptr)
            {
                const auto extra = variableLookupCandidates(currentProgram_, name, location, &currentNamespaceLookupPrefixes_);
                for (const auto &candidate : extra)
                    if (std::find(lookupNames.begin(), lookupNames.end(), candidate) == lookupNames.end())
                        lookupNames.push_back(candidate);
            }
        }
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            for (const auto &lookupName : lookupNames)
            {
                const auto found = it->find(lookupName);
                if (found != it->end())
                {
                    if (!canAccessFileScopedDeclaration(found->second.isPrivate, found->second.sourceFile, location))
                        core::throwDiagnostic(location, "global variable '" + expandedName + "' is private to file '" + found->second.sourceFile + "'");
                    return found->second;
                }
            }
        }
        for (const auto &lookupName : lookupNames)
        {
            if (const auto *global = findVisibleProgramGlobal(currentProgram_, lookupName, location, &currentNamespaceLookupPrefixes_); global != nullptr)
            {
                const std::string cacheKey = location.file + "::" + global->name;
                auto [it, inserted] = globalVariableFallbacks_.emplace(cacheKey,
                                                                       VariableSymbol{global->name, global->type, global->isMutable, global->isPrivate, global->location.file});
                if (!inserted)
                    it->second = VariableSymbol{global->name, global->type, global->isMutable, global->isPrivate, global->location.file};
                return it->second;
            }
        }
        core::throwDiagnostic(location, "unknown variable: " + expandedName);
    }

}
