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
 *   Shared JSON-RPC protocol type declarations.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * JSON-RPC type guide:
 *   - Defines reusable message and result types shared by the JSON-RPC subsystem.
 *   - Keeping these structures documented makes request/response evolution easier to audit.
 *   - Prefer adding explicit fields and comments here over loose, unstructured payload handling.
 */

#include <optional>
#include <string>

#include <llvm/Support/JSON.h>

namespace rail::jsonrpc
{
    // Struct: Error
    // Area: JSON-RPC transport and message framing.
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
    struct Error
    {
        int code{0};
        std::string message;
        llvm::json::Value data;
    };

    // Function: serialize
    // Area: JSON-RPC transport and message framing.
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
    std::string serialize(const llvm::json::Value &value);
    // Function: parse
    // Area: JSON-RPC transport and message framing.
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
    std::optional<llvm::json::Value> parse(std::string_view text, std::string &errorMessage);

    llvm::json::Object makeRequest(std::string method,
                                   llvm::json::Value params,
                                   llvm::json::Value id);
    llvm::json::Object makeNotification(std::string method,
                                        llvm::json::Value params);
    llvm::json::Object makeResponse(llvm::json::Value id,
                                    llvm::json::Value result);
    llvm::json::Object makeErrorResponse(llvm::json::Value id,
                                         const Error &error);
}
