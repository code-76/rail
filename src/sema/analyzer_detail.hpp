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

#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rail/ast/ast.hpp"
#include "rail/core/source_location.hpp"
#include "rail/core/types.hpp"
#include "rail/core/diagnostic.hpp"
#include "rail/sema/analyzer.hpp"

namespace rail::sema::detail
{
    extern const ast::Program *g_fileVisibilityProgram;
    // Struct: TemplateInstantiationState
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
    struct TemplateInstantiationState
    {
        std::unordered_map<std::string, const ast::FunctionDecl *> templates;
        std::unordered_map<std::string, std::string> instantiatedNames;
        std::vector<std::unique_ptr<ast::Decl>> generatedDeclarations;
        std::unordered_set<std::string> activeInstantiations;
    };

    void seedTemplateStateFromProgram(const ast::Program &program, TemplateInstantiationState &state);
    void resolveTemplateCallsInBlock(std::unique_ptr<ast::BlockStmt> &block, ast::Program &program, TemplateInstantiationState &state);

    // Function: hasVariadicStorage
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
    [[nodiscard]] bool hasVariadicStorage(const std::vector<std::unordered_map<std::string, VariableSymbol>> &scopes, const std::string &name);
    // Function: makeUIntType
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
    [[nodiscard]] core::TypeRef makeUIntType();
    // Function: makeArrayType
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] core::TypeRef makeArrayType(const core::TypeRef &elementType, std::size_t size, bool hasSize);
    // Function: applyArrayLiteralExtent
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
    void applyArrayLiteralExtent(core::TypeRef &type, std::size_t size);
    void validateStaticArrayBounds(const core::TypeRef &arrayType,
                                   const ast::Expr &indexExpr,
                                   const core::SourceLocation &location,
                                   const std::string &what);
    // Function: fixedArrayUnsupportedBuiltinMessage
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
    [[nodiscard]] std::string fixedArrayUnsupportedBuiltinMessage(const std::string &name);
    // Function: makeMapType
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
    [[nodiscard]] core::TypeRef makeMapType(const core::TypeRef &keyType, const core::TypeRef &valueType);
    // Function: isLikelyTemplatePlaceholderType
    // Area: semantic analysis and symbol resolution.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    [[nodiscard]] bool isLikelyTemplatePlaceholderType(const core::TypeRef &type);
    // Function: isStructRefPlaceholderType
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool isStructRefPlaceholderType(const core::TypeRef &type);
    // Function: parameterListHasStructRefPlaceholder
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool parameterListHasStructRefPlaceholder(const std::vector<ast::Parameter> &parameters);
    // Function: specializePlaceholderType
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] core::TypeRef specializePlaceholderType(const core::TypeRef &declared, const core::TypeRef &actual);
    // Function: specializeUnknownType
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] core::TypeRef specializeUnknownType(const core::TypeRef &declared, const core::TypeRef &actual);
    // Function: concretizeClassTypeName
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
    [[nodiscard]] std::string concretizeClassTypeName(const core::TypeRef &type);
    [[nodiscard]] core::TypeRef canonicalizeTemplateArgumentTypeForFile(core::TypeRef type,
                                                                        const ast::Program &program,
                                                                        const std::string &file);
    [[nodiscard]] core::TypeRef cloneTypeWithTypeSubst(const core::TypeRef &type,
                                                       const std::unordered_map<std::string, core::TypeRef> &replacements);
    [[nodiscard]] core::TypeRef cloneTypeWithTypeSubst(const core::TypeRef &type,
                                                       const std::unordered_map<std::string, core::TypeRef> &replacements);
    // Function: containsUnresolvedAny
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
    [[nodiscard]] bool containsUnresolvedAny(const core::TypeRef &type);
    // Function: functionHasDeferredAny
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool functionHasDeferredAny(const ast::FunctionDecl &function);
    // Function: exportConcreteTypeHint
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] std::string exportConcreteTypeHint(const std::string &what);
    // Function: isEncodedTypeChainingQuery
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
    [[nodiscard]] bool isEncodedTypeChainingQuery(const std::string &name);
    // Function: splitTypeChainingQuery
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
    [[nodiscard]] std::vector<std::string> splitTypeChainingQuery(const std::string &encoded);
    // Function: variadicArgumentMatchesConstraint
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
    [[nodiscard]] bool variadicArgumentMatchesConstraint(const core::TypeRef &constraint, const core::TypeRef &actual);
    // Function: isMapKeyHashable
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
    [[nodiscard]] bool isMapKeyHashable(const core::TypeRef &type);
    // Function: isMapKeyComparable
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
    [[nodiscard]] bool isMapKeyComparable(const core::TypeRef &type);
    // Function: canonicalClassFamilyName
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
    [[nodiscard]] inline std::size_t findFirstTopLevelNamespaceSeparator(const std::string &text)
    {
        int angleDepth = 0;
        int bracketDepth = 0;
        int parenDepth = 0;
        for (std::size_t i = 0; i + 1 < text.size(); ++i)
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
            if (angleDepth == 0 && bracketDepth == 0 && parenDepth == 0 && ch == ':' && text[i + 1] == ':')
                return i;
        }
        return std::string::npos;
    }

    [[nodiscard]] inline std::size_t findLastTopLevelNamespaceSeparator(const std::string &text)
    {
        int angleDepth = 0;
        int bracketDepth = 0;
        int parenDepth = 0;
        std::size_t found = std::string::npos;
        for (std::size_t i = 0; i + 1 < text.size(); ++i)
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
            if (angleDepth == 0 && bracketDepth == 0 && parenDepth == 0 && ch == ':' && text[i + 1] == ':')
                found = i;
        }
        return found;
    }

    [[nodiscard]] inline bool hasTopLevelNamespaceSeparator(const std::string &text)
    {
        return findFirstTopLevelNamespaceSeparator(text) != std::string::npos;
    }

    [[nodiscard]] inline std::string topLevelNamespaceLeaf(const std::string &name)
    {
        const auto pos = findLastTopLevelNamespaceSeparator(name);
        if (pos == std::string::npos)
            return name;
        return name.substr(pos + 2);
    }

    [[nodiscard]] inline std::string canonicalClassFamilyName(const std::string &name)
    {
        const auto genericStart = name.find('<');
        if (genericStart == std::string::npos)
            return name;
        return name.substr(0, genericStart);
    }
    void inheritTemplateArgumentVisibility(ast::Program &program,
                                           const core::TypeRef &type,
                                           const std::string &targetFile);
    // Function: functionOverloadKey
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
    [[nodiscard]] inline std::string functionOverloadKey(const std::string &name, const std::vector<ast::Parameter> &parameters)
    {
        std::string out = name;
        out += "(";
        for (std::size_t i = 0; i < parameters.size(); ++i)
        {
            if (i != 0)
                out += ",";
            if (parameters[i].isVariadic)
                out += "...";
            else
                out += core::toString(parameters[i].type);
        }
        out += ")";
        return out;
    }
    // Function: functionNameCandidates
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
    [[nodiscard]] inline std::vector<std::string> functionNameCandidates(const std::string &candidate)
    {
        std::vector<std::string> out;
        if (!candidate.empty())
            out.push_back(candidate);
        return out;
    }
    // Function: functionSymbolMatchesProbe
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
    [[nodiscard]] inline bool functionSymbolMatchesProbe(const FunctionSymbol &symbol, const std::string &probe)
    {
        if (probe.empty())
            return false;
        return symbol.name == probe || symbol.overloadKey == probe;
    }

    class AnalyzerStateGuard
    {
    public:
        explicit AnalyzerStateGuard(Analyzer &analyzer)
            : analyzer_(analyzer),
              currentReturnType_(analyzer.currentReturnType_),
              currentReturnTypeRef_(analyzer.currentReturnTypeRef_),
              currentClass_(analyzer.currentClass_),
              currentNamespaceLookupPrefixes_(analyzer.currentNamespaceLookupPrefixes_),
              loopDepth_(analyzer.loopDepth_),
              switchDepth_(analyzer.switchDepth_)
        {
        }

        ~AnalyzerStateGuard()
        {
            analyzer_.currentReturnType_ = currentReturnType_;
            analyzer_.currentReturnTypeRef_ = currentReturnTypeRef_;
            analyzer_.currentClass_ = currentClass_;
            analyzer_.currentNamespaceLookupPrefixes_ = currentNamespaceLookupPrefixes_;
            analyzer_.loopDepth_ = loopDepth_;
            analyzer_.switchDepth_ = switchDepth_;
        }

    private:
        Analyzer &analyzer_;
        core::TypeRef currentReturnType_{};
        core::TypeRef *currentReturnTypeRef_{nullptr};
        const ClassSymbol *currentClass_{nullptr};
        std::vector<std::string> currentNamespaceLookupPrefixes_;
        std::size_t loopDepth_{0};
        std::size_t switchDepth_{0};
    };

    class AnalyzerScopeGuard
    {
    public:
        explicit AnalyzerScopeGuard(Analyzer &analyzer) : analyzer_(&analyzer)
        {
            analyzer_->pushScope();
        }

        AnalyzerScopeGuard(const AnalyzerScopeGuard &) = delete;
        AnalyzerScopeGuard &operator=(const AnalyzerScopeGuard &) = delete;

        ~AnalyzerScopeGuard()
        {
            if (analyzer_ != nullptr)
                analyzer_->popScope();
        }

        void dismiss()
        {
            analyzer_ = nullptr;
        }

    private:
        Analyzer *analyzer_{nullptr};
    };

    class AnalyzerLoopGuard
    {
    public:
        explicit AnalyzerLoopGuard(Analyzer &analyzer) : analyzer_(analyzer)
        {
            ++analyzer_.loopDepth_;
        }

        ~AnalyzerLoopGuard()
        {
            if (analyzer_.loopDepth_ > 0)
                --analyzer_.loopDepth_;
        }

    private:
        Analyzer &analyzer_;
    };

    class AnalyzerSwitchGuard
    {
    public:
        explicit AnalyzerSwitchGuard(Analyzer &analyzer) : analyzer_(analyzer)
        {
            ++analyzer_.switchDepth_;
        }

        ~AnalyzerSwitchGuard()
        {
            if (analyzer_.switchDepth_ > 0)
                --analyzer_.switchDepth_;
        }

    private:
        Analyzer &analyzer_;
    };

    inline void registerClassMethodSymbol(ClassSymbol &symbol,
                                          const ast::MemberFunctionDecl &method,
                                          const core::SourceLocation &location)
    {
        const auto overloadKey = functionOverloadKey(method.name, method.parameters);
        const auto [dupBegin, dupEnd] = symbol.methodOverloads.equal_range(method.name);
        for (auto it = dupBegin; it != dupEnd; ++it)
        {
            if (it->second != nullptr && functionOverloadKey(it->second->name, it->second->parameters) == overloadKey)
                core::throwDiagnostic(location, "duplicate method declaration: " + overloadKey);
        }

        const auto [mapIt, inserted] = symbol.methods.emplace(method.name, &method);
        if (!inserted && mapIt->second != &method)
            mapIt->second = nullptr;
        symbol.methodOverloads.emplace(method.name, &method);
    }

    [[nodiscard]] inline std::vector<const ast::MemberFunctionDecl *> methodOverloadCandidates(const ClassSymbol &symbol,
                                                                                                const std::string &name)
    {
        std::vector<const ast::MemberFunctionDecl *> out;
        std::unordered_set<const ast::MemberFunctionDecl *> seen;
        const auto [begin, end] = symbol.methodOverloads.equal_range(name);
        for (auto it = begin; it != end; ++it)
        {
            if (it->second == nullptr || !seen.insert(it->second).second)
                continue;
            out.push_back(it->second);
        }
        if (out.empty())
        {
            if (const auto it = symbol.methods.find(name); it != symbol.methods.end() && it->second != nullptr)
                out.push_back(it->second);
        }
        return out;
    }
    // Function: canAccessPrivateMember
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
    [[nodiscard]] bool canAccessPrivateMember(const ClassSymbol *currentClass, const ClassSymbol &targetClass);
    // Function: canAccessFileScopedDeclaration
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
    [[nodiscard]] bool canAccessFileScopedDeclaration(bool isPrivate, const std::string &sourceFile, const core::SourceLocation &location);
    // Function: hasAnnotation
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool hasAnnotation(const std::vector<ast::Annotation> &annotations, const std::string &name);
    // Function: hasAnnotation
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool hasAnnotation(const std::vector<ast::Annotation> &annotations, const std::string &name, const std::string &argument);
    // Function: hasEntryAnnotation
    // Area: semantic analysis and symbol resolution.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // In optimized host builds, a simple and explicit implementation here is usually better than a clever but opaque abstraction.
    // If this function feeds other stages, check both direct compilation behavior and LSP/editor behavior after changes.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    [[nodiscard]] bool hasEntryAnnotation(const std::vector<ast::Annotation> &annotations);
    // Function: hasSafeAnnotation
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] bool hasSafeAnnotation(const std::vector<ast::Annotation> &annotations);
    [[nodiscard]] std::string annotationWarningMessage(const std::vector<ast::Annotation> &annotations,
                                                       const std::unordered_set<std::string> &enabledWarnings);
    [[nodiscard]] std::vector<std::string> annotationUseWarnings(const std::string &name,
                                                                 const std::vector<ast::Annotation> &annotations,
                                                                 const std::unordered_set<std::string> &enabledWarnings);
    [[nodiscard]] std::vector<std::string> classAnnotationUseWarnings(const std::string &name,
                                                                      const std::vector<ast::Annotation> &annotations,
                                                                      const std::unordered_set<std::string> &enabledWarnings);
    void emitFunctionWarnings(const core::SourceLocation &location,
                              const std::string &name,
                              bool deprecated,
                              bool unsafe,
                              const std::string &customWarning,
                              const std::vector<std::string> &extraUseWarnings,
                              const std::vector<ast::Annotation> *annotations = nullptr,
                              const std::unordered_set<std::string> *enabledWarnings = nullptr);
    [[nodiscard]] bool bodyNeedsMissingReturnDiagnostic(const core::TypeRef &returnType,
                                                        const ast::BlockStmt &body,
                                                        const std::vector<ast::Annotation> &annotations);
    void emitMissingReturnDiagnostic(const core::SourceLocation &location,
                                     const core::TypeRef &returnType,
                                     const std::vector<ast::Annotation> &annotations,
                                     bool warningsAsErrors);
    [[nodiscard]] std::vector<std::string> annotationDeclarationWarnings(const std::string &name,
                                                                         const std::vector<ast::Annotation> &annotations);
    [[nodiscard]] core::TypeRef cloneTypeWithTypeSubst(const core::TypeRef &type,
                                                       const std::unordered_map<std::string, core::TypeRef> &replacements);
    [[nodiscard]] std::unique_ptr<ast::BlockStmt> cloneBlockWithTypeSubst(const ast::BlockStmt &block,
                                                                          const std::unordered_map<std::string, core::TypeRef> &replacements);
    [[nodiscard]] std::unique_ptr<ast::Expr> cloneExprWithTypeSubst(const ast::Expr &expr,
                                                                    const std::unordered_map<std::string, core::TypeRef> &replacements);
    void collectCaptureUsesInBlock(const ast::BlockStmt &block,
                                   const std::unordered_set<std::string> &candidateNames,
                                   std::vector<std::unordered_set<std::string>> &localScopes,
                                   std::unordered_set<std::string> &captures);
    // Function: rewriteCaptureBlock
    // Area: semantic analysis and symbol resolution.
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
    void rewriteCaptureBlock(std::unique_ptr<ast::BlockStmt> &block, const std::vector<LocalFunctionCapture> &captures);
    [[nodiscard]] std::string instantiateImplicitStructRefFunction(ast::Program &program,
                                                                   const ast::FunctionDecl &function,
                                                                   const std::vector<core::TypeRef> &argumentTypes,
                                                                   TemplateInstantiationState &state,
                                                                   const core::SourceLocation &location);
    [[nodiscard]] std::string instantiateDeferredAnyFunction(ast::Program &program,
                                                             const ast::FunctionDecl &function,
                                                             const std::vector<core::TypeRef> &argumentTypes,
                                                             TemplateInstantiationState &state,
                                                             const core::SourceLocation &location);
    [[nodiscard]] std::string instantiateTemplateFunction(ast::Program &program,
                                                          const ast::FunctionDecl &function,
                                                          const std::vector<core::TypeRef> &templateArguments,
                                                          TemplateInstantiationState &state,
                                                          const core::SourceLocation &location);
    // Function: instantiateProgramTemplates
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
    void instantiateProgramTemplates(ast::Program &program);
    // Function: materializeExternTemplateSpecializations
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
    void materializeExternTemplateSpecializations(ast::Program &program);
    // Function: shortClassName
    // Area: semantic analysis and symbol resolution.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    [[nodiscard]] std::string shortClassName(const std::string &name);
    // Function: detectIndexedStorageField
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] std::string detectIndexedStorageField(const ClassSymbol &klass);
    // Function: detectIndexedSizeField
    // Area: semantic analysis and symbol resolution.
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
    [[nodiscard]] std::string detectIndexedSizeField(const ClassSymbol &klass);
    // Function: isStringLikeClass
    // Area: semantic analysis and symbol resolution.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Read it together with nearby helpers, because this file usually keeps behavior explicit instead of implicit.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    // The implementation below should remain the single source of truth for this behavior, with comments explaining why it exists.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // This comment block is intentionally written for maintenance, not marketing: it should help the next patch land safely.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    [[nodiscard]] bool isStringLikeClass(const ClassSymbol &klass);
    void emitClassWarningsHelper(const ClassSymbol &klass,
                                 const core::SourceLocation &location,
                                 std::unordered_set<std::string> &emittedAnnotationWarnings);
}
