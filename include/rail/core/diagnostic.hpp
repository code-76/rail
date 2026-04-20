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
 *   Diagnostic APIs for consistent compiler and tooling messages.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Diagnostics guide:
 *   - Defines the diagnostic reporting primitives used across parsing, analysis, and code generation.
 *   - Consistency in formatting here directly affects compiler UX, LSP quality, and automated tooling integration.
 *   - Prefer adding structured metadata rather than hard-coding new output formats in individual subsystems.
 */

#include <functional>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <vector>

#include "rail/core/source_location.hpp"

namespace rail::core
{
    // Struct: DiagnosticNote
    // Area: core diagnostics and shared runtime support.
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
    struct DiagnosticNote
    {
        SourceLocation location{};
        std::string message;
    };


    // Struct: CapturedDiagnostic
    // Area: core diagnostics and shared runtime support.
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
    struct CapturedDiagnostic
    {
        SourceLocation location{};
        std::string severity;
        std::string message;
        std::string hint;
        std::vector<DiagnosticNote> notes;
    };

    using DiagnosticCallback = std::function<void(const CapturedDiagnostic &)>;

    // Class: ScopedDiagnosticCapture
    // Area: core diagnostics and shared runtime support.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    class ScopedDiagnosticCapture
    {
    public:
        ScopedDiagnosticCapture(DiagnosticCallback callback, bool suppressDefaultOutput = true);
        ~ScopedDiagnosticCapture();

        ScopedDiagnosticCapture(const ScopedDiagnosticCapture &) = delete;
        ScopedDiagnosticCapture &operator=(const ScopedDiagnosticCapture &) = delete;

    private:
        DiagnosticCallback previousCallback_;
        bool previousSuppressDefaultOutput_{false};
    };

    // Class: DiagnosticError
    // Area: core diagnostics and shared runtime support.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    class DiagnosticError : public std::runtime_error
    {
    public:
        DiagnosticError(SourceLocation location,
                        std::string message,
                        std::string hint = {},
                        std::vector<DiagnosticNote> notes = {});

        [[nodiscard]] const SourceLocation &location() const noexcept;
        [[nodiscard]] const std::string &message() const noexcept;
        [[nodiscard]] const std::string &hint() const noexcept;
        [[nodiscard]] const std::vector<DiagnosticNote> &notes() const noexcept;

    private:
        SourceLocation location_;
        std::string message_;
        std::string hint_;
        std::vector<DiagnosticNote> notes_;
    };

    void emitWarning(const SourceLocation &location,
                     const std::string &message,
                     const std::string &hint = {},
                     const std::vector<DiagnosticNote> &notes = {});

    [[noreturn]] void throwDiagnostic(const SourceLocation &location,
                                      const std::string &message,
                                      const std::string &hint = {},
                                      std::vector<DiagnosticNote> notes = {});

    void printDiagnostic(std::ostream &stream,
                         const SourceLocation &location,
                         const std::string &severity,
                         const std::string &message,
                         const std::string &hint = {},
                         const std::vector<DiagnosticNote> &notes = {});

    // Function: printDiagnostic
    // Area: core diagnostics and shared runtime support.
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
    void printDiagnostic(std::ostream &stream, const DiagnosticError &error);
}
