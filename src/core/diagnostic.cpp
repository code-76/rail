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
 *   Public diagnostic entry points for formatting, warnings, and fatal errors.
 */

#include "rail/core/diagnostic.hpp"

#include <iostream>
#include <utility>

#include "diagnostic_detail.hpp"

namespace rail::core
{
    void printDiagnostic(std::ostream &stream,
                         const SourceLocation &location,
                         const std::string &severity,
                         const std::string &message,
                         const std::string &hint,
                         const std::vector<DiagnosticNote> &notes)
    {
        detail::printHeader(stream, location, severity, message);
        detail::printExcerpt(stream, location);
        if (!hint.empty())
            stream << "\033[1m\033[36mhint\033[0m: " << hint << '\n';
        detail::printNotes(stream, notes);
    }

    // Function: printDiagnostic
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
    void printDiagnostic(std::ostream &stream, const DiagnosticError &error)
    {
        printDiagnostic(stream, error.location(), "error", error.message(), error.hint(), error.notes());
    }

    void emitWarning(const SourceLocation &location,
                     const std::string &message,
                     const std::string &hint,
                     const std::vector<DiagnosticNote> &notes)
    {
        if (detail::diagnosticCallback())
            detail::diagnosticCallback()(CapturedDiagnostic{location, "warning", message, hint, notes});
        if (!detail::suppressDefaultDiagnosticOutput())
            printDiagnostic(std::cerr, location, "warning", message, hint, notes);
    }

    [[noreturn]] void throwDiagnostic(const SourceLocation &location,
                                      const std::string &message,
                                      const std::string &hint,
                                      std::vector<DiagnosticNote> notes)
    {
        throw DiagnosticError(location, message, std::move(hint), std::move(notes));
    }
}
