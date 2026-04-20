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
 *   Semantic analyzer interfaces, symbol tables, and compile-time validation APIs.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Semantic analysis guide:
 *   - Describes the symbol tables and validation services that turn parsed syntax into a type-checked program.
 *   - The analyzer intentionally centralizes visibility, warnings, and type checks to avoid duplicated policy in later stages.
 *   - Keeping symbol records well documented helps future ABI and language-surface changes remain predictable.
 */

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <vector>

#include "rail/ast/ast.hpp"

namespace rail::sema
{

namespace detail
{
    class AnalyzerStateGuard;
    class AnalyzerScopeGuard;
    class AnalyzerLoopGuard;
    class AnalyzerSwitchGuard;
}

    // Describes a callable entity that the semantic analyzer may resolve, validate, or expose to tooling.
    // Struct: FunctionSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    struct FunctionSymbol
    {
        std::string name;
        std::vector<ast::Parameter> parameters;
        core::TypeRef returnType{};
        bool isExtern{false};
        bool isPrivate{false};
        std::string sourceFile;
        bool deprecated{false};
        bool unsafe{false};
        std::string customWarning;
        std::vector<std::string> extraUseWarnings;
        const ast::FunctionDecl *decl{nullptr};
        std::string overloadKey;
    };

    // Tracks variable type, mutability, and file visibility after semantic collection.
    // Struct: VariableSymbol
    // Area: semantic analysis and symbol resolution.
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
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    struct VariableSymbol
    {
        std::string name;
        core::TypeRef type{};
        bool isMutable{false};
        bool isPrivate{false};
        std::string sourceFile;
    };

    // Stores metadata for classes, structs, and groups once they have been collected from the AST.
    // Struct: ClassSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    struct ClassSymbol
    {
        std::string name;
        bool isPrivate{false};
        std::string sourceFile;
        bool isStatic{false};
        bool isGroup{false};
        bool requiresInitializer{false};
        bool noInlineInitializer{false};
        bool deprecated{false};
        bool unsafe{false};
        std::string customWarning;
        std::vector<std::string> extraUseWarnings;
        const std::vector<ast::Annotation> *annotations{nullptr};
        bool hasImplicitAlias{false};
        core::TypeRef implicitAliasType{};
        std::string indexField;
        std::unordered_map<std::string, ast::FieldDecl> fields;
        std::vector<ast::FieldDecl> fieldOrder;
        std::unordered_map<std::string, const ast::MemberFunctionDecl *> methods;
        std::unordered_multimap<std::string, const ast::MemberFunctionDecl *> methodOverloads;
    };

    // Keeps enumerator values available for semantic checks, constant evaluation, and editor features.
    // Struct: EnumSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    struct EnumSymbol
    {
        std::string name;
        bool isPrivate{false};
        std::string sourceFile;
        std::unordered_map<std::string, std::int64_t> items;
    };

    // Represents a fully collected alias so later stages can reason about the canonical target type.
    // Struct: TypeAliasSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    struct TypeAliasSymbol
    {
        std::string name;
        core::TypeRef targetType{};
        bool isPrivate{false};
        std::string sourceFile;
    };

    // Records type templates before and during instantiation.
    // Struct: TypeTemplateSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    struct TypeTemplateSymbol
    {
        std::string name;
        const ast::TypeTemplateDecl *decl{nullptr};
        bool isPrivate{false};
        std::string sourceFile;
    };

    // Captures the information needed to lower a nested function into an explicit callable form.
    // Struct: LocalFunctionCapture
    // Area: semantic analysis and symbol resolution.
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
    struct LocalFunctionCapture
    {
        std::string outerName;
        std::string hiddenParamName;
        core::TypeRef type{};
    };

    // Mirrors semantic data for a local function after capture analysis and naming decisions.
    // Struct: LocalFunctionSymbol
    // Area: semantic analysis and symbol resolution.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    struct LocalFunctionSymbol
    {
        std::string name;
        std::string loweredName;
        std::vector<ast::Parameter> parameters;
        core::TypeRef returnType{};
        std::vector<LocalFunctionCapture> captures;
        const ast::FunctionDecl *decl{nullptr};
        std::string overloadKey;
    };

    // Main semantic analysis service used by both the command-line compiler and LSP-backed tooling.
    // Class: Analyzer
    // Area: semantic analysis and symbol resolution.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    class Analyzer
    {
    public:
        // Run the full semantic pipeline over a parsed program.
        void analyze(ast::Program &program);
        void setSharedBuild(bool shared) { isSharedBuild_ = shared; }
        void setEntryPointRequired(bool required) { requireEntryPoint_ = required; }
        void setEnabledWarnings(std::vector<std::string> warnings);
        void setWarningsAsErrors(bool enabled) { warningsAsErrors_ = enabled; }
        void setStripSafe(bool strip) { stripSafe_ = strip; }

    private:
        // Collection, validation, name lookup, and scope management helpers are grouped below.
        void collectTypeTemplates(ast::Program &program);
        void collectTypeAliases(ast::Program &program);
        void instantiateTypeTemplates(ast::Program &program);
        void collectClasses(ast::Program &program);
        void collectEnums(ast::Program &program);
        void collectFunctions(ast::Program &program);
        void collectGlobalVariables(ast::Program &program);
        void resolveTypeAliases(ast::Program &program);
        void analyzeFunction(ast::FunctionDecl &function);
        void analyzeClassFields(ast::ClassDecl &klass);
        void analyzeClassMethod(ast::ClassDecl &klass, ast::MemberFunctionDecl &method);
        void analyzeBlock(ast::BlockStmt &block, bool createScope = true);
        void analyzeStatement(ast::Stmt &stmt);
        core::TypeRef analyzeExpr(ast::Expr &expr);
        void validateMainSignature(const ast::FunctionDecl &function) const;

        [[nodiscard]] const ast::MemberFunctionDecl *findConstructor(const ClassSymbol &klass,
                                                                     const std::string &callableName,
                                                                     const std::vector<core::TypeRef> &argumentTypes,
                                                                     const core::SourceLocation &location) const;
        [[nodiscard]] const FunctionSymbol &requireFunction(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] const FunctionSymbol &requireFunction(const std::string &name, const std::vector<core::TypeRef> &argumentTypes, const core::SourceLocation &location) const;
        [[nodiscard]] const ClassSymbol &requireClass(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] const ClassSymbol *lookupClassLike(const std::string &candidate, const core::SourceLocation &location) const;
        [[nodiscard]] bool hasImplicitFactoryConversion(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const;
        [[nodiscard]] bool hasImplicitAliasConversion(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const;
        [[nodiscard]] bool isImplicitlyConvertibleInContext(const core::TypeRef &from, const core::TypeRef &to, const core::SourceLocation &location) const;
        [[nodiscard]] VariableSymbol &requireVariable(const std::string &name, const core::SourceLocation &location);
        [[nodiscard]] const VariableSymbol &requireVariable(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] core::TypeRef resolveTypeQuery(const core::TypeRef& type, const core::SourceLocation& location) const;
        [[nodiscard]] core::TypeRef resolveAliasType(const core::TypeRef &type, const core::SourceLocation &location) const;
        [[nodiscard]] core::TypeRef resolveTypeChainingQuery(const std::string &encoded, const core::SourceLocation &location) const;
        void validateKnownType(const core::TypeRef &type,
                               const core::SourceLocation &location,
                               const std::unordered_set<std::string> *templateParameters = nullptr) const;
        void resolveUsingQualifiedTypes(ast::Program &program);
        void resolveUsingQualifiedType(core::TypeRef &type, const std::string &file) const;
        [[nodiscard]] std::vector<std::string> usingNamespacesForFile(const std::string &file) const;
        [[nodiscard]] std::optional<std::string> aliasTargetForFile(const std::string &alias, const std::string &file) const;
        [[nodiscard]] std::optional<std::string> symbolAliasTargetForFile(const std::string &alias, const std::string &file) const;
        [[nodiscard]] bool isQualifiedNamespaceAccessible(const std::string &name, const std::string &file) const;
        [[nodiscard]] std::string expandQualifiedAlias(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] std::optional<std::string> resolveUsingFunctionName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] std::optional<std::string> resolveUsingVariableName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] std::optional<std::string> resolveUsingClassName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] std::optional<std::string> resolveUsingEnumName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] std::optional<std::string> resolveUsingTypeAliasName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] bool isAccessibleEnumTypeName(const std::string &name, const core::SourceLocation &location) const;
        [[nodiscard]] core::TypeRef lowerEnumType(const core::TypeRef &type, const core::SourceLocation &location) const;

        void pushScope();
        void popScope();
        void declareVariable(const VariableSymbol &symbol, const core::SourceLocation &location);
        void declareLocalFunction(const LocalFunctionSymbol &symbol, const core::SourceLocation &location);
        void declareLocalClass(const std::string &name, const std::string &loweredName, const core::SourceLocation &location);
        [[nodiscard]] std::optional<LocalFunctionSymbol> resolveLocalFunction(const std::string &name) const;
        [[nodiscard]] std::optional<std::string> resolveLocalClassName(const std::string &name) const;

        friend class detail::AnalyzerStateGuard;
        friend class detail::AnalyzerScopeGuard;
        friend class detail::AnalyzerLoopGuard;
        friend class detail::AnalyzerSwitchGuard;

        std::unordered_map<std::string, FunctionSymbol> functions_;
        std::unordered_map<std::string, FunctionSymbol> privateFunctions_;
        std::unordered_multimap<std::string, const ast::FunctionDecl *> functionTemplates_;
        std::unordered_multimap<std::string, const ast::FunctionDecl *> privateFunctionTemplates_;
        std::unordered_multimap<std::string, const ast::FunctionDecl *> implicitStructFunctionTemplates_;
        std::unordered_multimap<std::string, const ast::FunctionDecl *> deferredAnyFunctionTemplates_;
        std::unordered_map<std::string, ClassSymbol> classes_;
        std::unordered_map<std::string, ClassSymbol> privateClasses_;
        std::unordered_map<std::string, EnumSymbol> enums_;
        std::unordered_map<std::string, EnumSymbol> privateEnums_;
        std::unordered_map<std::string, TypeTemplateSymbol> typeTemplates_;
        std::unordered_map<std::string, TypeAliasSymbol> typeAliases_;
        std::unordered_map<std::string, TypeAliasSymbol> privateTypeAliases_;
        std::unordered_map<std::string, TypeTemplateSymbol> privateTypeTemplates_;
        mutable std::unordered_map<std::string, VariableSymbol> globalVariableFallbacks_;
        std::vector<std::unordered_map<std::string, VariableSymbol>> scopes_;
        std::vector<std::unordered_map<std::string, ast::VariableDeclStmt *>> variableDeclScopes_;
        std::vector<std::unordered_map<std::string, LocalFunctionSymbol>> localFunctionScopes_;
        std::vector<std::unordered_map<std::string, std::string>> localClassScopes_;
        core::TypeRef currentReturnType_{};
        core::TypeRef *currentReturnTypeRef_{nullptr};
        const ClassSymbol *currentClass_{nullptr};
        bool isSharedBuild_{false};
        bool requireEntryPoint_{true};
        std::unordered_set<std::string> enabledWarnings_;
        bool warningsAsErrors_{false};
        bool stripSafe_{false};
        mutable std::unordered_set<std::string> emittedAnnotationWarnings_;
        std::size_t loopDepth_{0};
        std::size_t switchDepth_{0};
        ast::Program *currentProgram_{nullptr};
        std::vector<std::string> currentNamespaceLookupPrefixes_;
        std::vector<std::unique_ptr<ast::Decl>> generatedLocalFunctionDecls_;
        std::vector<std::unique_ptr<ast::Decl>> generatedLocalTypeDecls_;
        std::size_t localFunctionCounter_{0};
        std::size_t localTypeCounter_{0};
    };

}
