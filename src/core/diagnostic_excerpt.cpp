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
 *   Source excerpt loading helpers for line-oriented diagnostic rendering.
 */

#include "diagnostic_detail.hpp"

#include <fstream>
#include <utility>

namespace rail::core::detail
{
    // Function: loadSourceExcerpt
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
    SourceExcerpt loadSourceExcerpt(const SourceLocation &location)
    {
        SourceExcerpt excerpt;
        excerpt.lineNumber = location.line;

        if (location.file.empty() || location.line == 0)
            return excerpt;

        std::ifstream input(location.file);
        if (!input)
            return excerpt;

        std::string line;
        for (std::size_t currentLine = 1; std::getline(input, line); ++currentLine)
        {
            if (currentLine == location.line)
            {
                excerpt.lineText = std::move(line);
                excerpt.found = true;
                return excerpt;
            }
        }

        return excerpt;
    }
}
