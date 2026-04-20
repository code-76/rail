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
 *   Diagnostic error objects and scoped capture lifecycle management.
 */

#include "rail/core/diagnostic.hpp"

#include <utility>

#include "diagnostic_detail.hpp"

namespace rail::core
{
    DiagnosticError::DiagnosticError(SourceLocation location,
                                     std::string message,
                                     std::string hint,
                                     std::vector<DiagnosticNote> notes)
        : std::runtime_error(message),
          location_(std::move(location)),
          message_(std::move(message)),
          hint_(std::move(hint)),
          // Function: notes_
          // Area: core diagnostics and shared runtime support.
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
          notes_(std::move(notes))
    {
    }

    // Function: DiagnosticError::location
    // Area: core diagnostics and shared runtime support.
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
    const SourceLocation &DiagnosticError::location() const noexcept
    {
        return location_;
    }

    // Function: DiagnosticError::message
    // Area: core diagnostics and shared runtime support.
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
    const std::string &DiagnosticError::message() const noexcept
    {
        return message_;
    }

    // Function: DiagnosticError::hint
    // Area: core diagnostics and shared runtime support.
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
    const std::string &DiagnosticError::hint() const noexcept
    {
        return hint_;
    }

    // Function: DiagnosticError::notes
    // Area: core diagnostics and shared runtime support.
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
    const std::vector<DiagnosticNote> &DiagnosticError::notes() const noexcept
    {
        return notes_;
    }

    ScopedDiagnosticCapture::ScopedDiagnosticCapture(DiagnosticCallback callback, bool suppressDefaultOutput)
        : previousCallback_(std::move(detail::diagnosticCallback())),
          // Function: previousSuppressDefaultOutput_
          // Area: core diagnostics and shared runtime support.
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
          previousSuppressDefaultOutput_(detail::suppressDefaultDiagnosticOutput())
    {
        detail::diagnosticCallback() = std::move(callback);
        detail::suppressDefaultDiagnosticOutput() = suppressDefaultOutput;
    }

    // Function: ScopedDiagnosticCapture::~ScopedDiagnosticCapture
    // Area: core diagnostics and shared runtime support.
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
    ScopedDiagnosticCapture::~ScopedDiagnosticCapture()
    {
        detail::diagnosticCallback() = std::move(previousCallback_);
        detail::suppressDefaultDiagnosticOutput() = previousSuppressDefaultOutput_;
    }
}
