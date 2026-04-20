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

namespace rail::sema
{

using namespace detail;


    // Function: Analyzer::pushScope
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
    void Analyzer::pushScope()
    {
        scopes_.emplace_back();
        variableDeclScopes_.emplace_back();
        localFunctionScopes_.emplace_back();
        localClassScopes_.emplace_back();
    }

    // Function: Analyzer::popScope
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
    void Analyzer::popScope()
    {
        if (scopes_.empty() || variableDeclScopes_.empty() || localFunctionScopes_.empty() || localClassScopes_.empty())
            core::throwDiagnostic(core::SourceLocation{}, "internal semantic analyzer error: scope stack underflow");
        if (scopes_.size() != variableDeclScopes_.size() ||
            scopes_.size() != localFunctionScopes_.size() ||
            scopes_.size() != localClassScopes_.size())
            core::throwDiagnostic(core::SourceLocation{}, "internal semantic analyzer error: scope stack imbalance");
        scopes_.pop_back();
        variableDeclScopes_.pop_back();
        localFunctionScopes_.pop_back();
        localClassScopes_.pop_back();
    }

    // Function: Analyzer::declareVariable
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
    void Analyzer::declareVariable(const VariableSymbol &symbol, const core::SourceLocation &location)
    {
        auto &scope = scopes_.back();
        if (scope.contains(symbol.name))
            core::throwDiagnostic(location, "duplicate variable declaration in same scope: " + symbol.name);
        scope.emplace(symbol.name, symbol);
    }

    // Function: Analyzer::declareLocalFunction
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
    void Analyzer::declareLocalFunction(const LocalFunctionSymbol &symbol, const core::SourceLocation &location)
    {
        auto &scope = localFunctionScopes_.back();
        if (scope.contains(symbol.name))
            core::throwDiagnostic(location, "duplicate local function declaration in same scope: " + symbol.name);
        scope.emplace(symbol.name, symbol);
    }

    // Function: Analyzer::declareLocalClass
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
    void Analyzer::declareLocalClass(const std::string &name, const std::string &loweredName, const core::SourceLocation &location)
    {
        auto &scope = localClassScopes_.back();
        if (scope.contains(name))
            core::throwDiagnostic(location, "duplicate local type declaration in same scope: " + name);
        scope.emplace(name, loweredName);
    }

    // Function: Analyzer::resolveLocalFunction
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
    std::optional<LocalFunctionSymbol> Analyzer::resolveLocalFunction(const std::string &name) const
    {
        for (auto it = localFunctionScopes_.rbegin(); it != localFunctionScopes_.rend(); ++it)
        {
            if (const auto found = it->find(name); found != it->end())
                return found->second;
        }
        return std::nullopt;
    }

    // Function: Analyzer::resolveLocalClassName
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
    std::optional<std::string> Analyzer::resolveLocalClassName(const std::string &name) const
    {
        for (auto it = localClassScopes_.rbegin(); it != localClassScopes_.rend(); ++it)
        {
            if (const auto found = it->find(name); found != it->end())
                return found->second;
        }
        return std::nullopt;
    }
}
