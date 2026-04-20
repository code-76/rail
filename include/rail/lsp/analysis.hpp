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
 *   Interfaces for editor-facing semantic queries, hover generation, and symbol intelligence.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * LSP analysis guide:
 *   - Documents the analysis layer that adapts compiler knowledge into editor-facing navigation, hover, and completion data.
 *   - The goal is to expose rich information without duplicating compiler semantics or introducing editor-only logic forks.
 *   - When improving editor features, prefer pulling from validated semantic data instead of inventing parallel heuristics.
 */

#include <string>
#include <vector>

#include "rail/lsp/protocol.hpp"

namespace rail::lsp
{
    // Struct: AnalysisConfig
    // Area: language server integration and editor tooling.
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
    struct AnalysisConfig
    {
        std::vector<std::string> importSearchPaths;
        std::string projectRoot;
        bool warningsAsErrors{false};
        bool noImplicitUses{false};
    };

    // Struct: SymbolRecord
    // Area: language server integration and editor tooling.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    struct SymbolRecord
    {
        std::string name;
        std::string qualifiedName;
        std::string containerName;
        std::string detail;
        std::string documentation;
        std::string filePath;
        Range range;
        Range selectionRange;
        int kind{13};
    };

    // Struct: DiagnosticRecord
    // Area: language server integration and editor tooling.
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
    struct DiagnosticRecord
    {
        Diagnostic diagnostic;
        std::string filePath;
    };

    // Struct: DocumentAnalysis
    // Area: language server integration and editor tooling.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    struct DocumentAnalysis
    {
        std::vector<DiagnosticRecord> diagnostics;
        std::vector<DocumentSymbol> documentSymbols;
        std::vector<SymbolRecord> flatSymbols;
        std::vector<CompletionItem> completions;
        std::vector<std::string> dependencyFiles;
    };

    DocumentAnalysis analyzeDocument(const std::string &filePath,
                                     const std::string &source,
                                     const AnalysisConfig &config);

    DocumentAnalysis analyzeLooseSource(const std::string &currentFile,
                                        const std::string &filePath,
                                        const std::string &source,
                                        bool collectLocals);

    // Function: wordAt
    // Area: language server integration and editor tooling.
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
    std::string wordAt(const std::string &source, const Position &position);
    std::vector<Location> findReferences(const DocumentAnalysis &analysis,
                                         const std::string &symbol);
    std::vector<Location> findDefinition(const DocumentAnalysis &analysis,
                                         const std::string &symbol,
                                         const std::string &filePath = {},
                                         const std::string *source = nullptr,
                                         const Position *position = nullptr);
    std::string hoverText(const DocumentAnalysis &analysis,
                          const std::string &symbol);
}
