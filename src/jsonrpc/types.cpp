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
 *   Shared JSON-RPC value conversion and protocol object helpers.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * JSON-RPC guide:
 *   - Provides the concrete type conversion utilities used by the JSON-RPC layer.
 *   - Comments here are meant to keep protocol evolution disciplined and reviewable.
 *   - Prefer documenting assumptions close to serialization code rather than in distant callers.
 */

#include "rail/jsonrpc/types.hpp"

#include <utility>

namespace rail::jsonrpc
{
    // Function: serialize
    // Area: JSON-RPC transport and message framing.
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
    std::string serialize(const llvm::json::Value &value)
    {
        std::string out;
        llvm::raw_string_ostream stream(out);
        stream << value;
        stream.flush();
        return out;
    }

    // Function: parse
    // Area: JSON-RPC transport and message framing.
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
    std::optional<llvm::json::Value> parse(std::string_view text, std::string &errorMessage)
    {
        auto parsed = llvm::json::parse(text);
        if (!parsed)
        {
            errorMessage = llvm::toString(parsed.takeError());
            return std::nullopt;
        }
        return std::move(*parsed);
    }

    llvm::json::Object makeRequest(std::string method,
                                   llvm::json::Value params,
                                   llvm::json::Value id)
    {
        llvm::json::Object object;
        object["jsonrpc"] = "2.0";
        object["method"] = std::move(method);
        object["params"] = std::move(params);
        object["id"] = std::move(id);
        return object;
    }

    llvm::json::Object makeNotification(std::string method,
                                        llvm::json::Value params)
    {
        llvm::json::Object object;
        object["jsonrpc"] = "2.0";
        object["method"] = std::move(method);
        object["params"] = std::move(params);
        return object;
    }

    llvm::json::Object makeResponse(llvm::json::Value id,
                                    llvm::json::Value result)
    {
        llvm::json::Object object;
        object["jsonrpc"] = "2.0";
        object["id"] = std::move(id);
        object["result"] = std::move(result);
        return object;
    }

    llvm::json::Object makeErrorResponse(llvm::json::Value id,
                                         const Error &error)
    {
        llvm::json::Object errorObject;
        errorObject["code"] = error.code;
        errorObject["message"] = error.message;
        errorObject["data"] = error.data;

        llvm::json::Object object;
        object["jsonrpc"] = "2.0";
        object["id"] = std::move(id);
        object["error"] = std::move(errorObject);
        return object;
    }
}
