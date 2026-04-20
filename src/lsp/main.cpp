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
 *   Standalone entry point for rail-lsp over stdio JSON-RPC transport.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * LSP entry guide:
 *   - Bootstraps the Rail language server process and its runtime environment.
 *   - Comments describe startup sequencing and error boundaries so editor integration issues are easier to diagnose.
 *   - Keep startup behavior explicit because small changes here affect every Rail IDE session.
 */

#include <exception>
#include <iostream>

#include "rail/jsonrpc/connection.hpp"
#include "rail/lsp/server.hpp"

// Function: main
// Area: language server integration and editor tooling.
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
int main()
{
    try
    {
        rail::jsonrpc::Connection connection(std::cin, std::cout);
        rail::lsp::Server server(connection);
        return server.run();
    }
    catch (const std::exception &error)
    {
        std::cerr << "rail-lsp: fatal error: " << error.what() << '\n';
        return 1;
    }
}
