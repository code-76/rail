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
 *   JSON-RPC transport primitives used by the language server communication layer.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * JSON-RPC guide:
 *   - Implements message framing and connection-side request/response flow for the language server stack.
 *   - Comments emphasize reliability under editor-driven message patterns and incremental reads.
 *   - This code should remain boring, explicit, and well-documented because protocol bugs are costly to debug.
 */

#include "rail/jsonrpc/connection.hpp"

#include <cctype>
#include <string>
#include <utility>

namespace rail::jsonrpc
{
    Connection::Connection(std::istream &input, std::ostream &output)
        // Function: input_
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
        : input_(input), output_(output)
    {
    }

    // Function: Connection::readMessage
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
    std::optional<llvm::json::Value> Connection::readMessage(std::string &errorMessage)
    {
        std::size_t contentLength = 0;
        bool sawHeader = false;

        for (;;)
        {
            std::string line;
            if (!std::getline(input_, line))
                return std::nullopt;
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty())
                break;

            sawHeader = true;
            constexpr std::string_view prefix = "Content-Length:";
            if (line.rfind(prefix, 0) == 0)
            {
                auto value = line.substr(prefix.size());
                while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                    value.erase(value.begin());
                try
                {
                    contentLength = static_cast<std::size_t>(std::stoul(value));
                }
                catch (...)
                {
                    errorMessage = "invalid Content-Length header";
                    return std::nullopt;
                }
            }
        }

        if (!sawHeader)
            return std::nullopt;
        if (contentLength == 0)
        {
            errorMessage = "missing Content-Length header";
            return std::nullopt;
        }

        std::string body(contentLength, '\0');
        input_.read(body.data(), static_cast<std::streamsize>(contentLength));
        if (static_cast<std::size_t>(input_.gcount()) != contentLength)
        {
            errorMessage = "unexpected EOF while reading JSON-RPC body";
            return std::nullopt;
        }

        return parse(body, errorMessage);
    }

    // Function: Connection::writeMessage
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
    void Connection::writeMessage(const llvm::json::Value &message)
    {
        const auto payload = serialize(message);
        std::lock_guard lock(writeMutex_);
        output_ << "Content-Length: " << payload.size() << "\r\n\r\n";
        output_ << payload;
        output_.flush();
    }

    // Function: Connection::writeNotification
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
    void Connection::writeNotification(std::string method, llvm::json::Value params)
    {
        writeMessage(llvm::json::Value(makeNotification(std::move(method), std::move(params))));
    }

    // Function: Connection::writeResponse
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
    void Connection::writeResponse(const llvm::json::Value &id, llvm::json::Value result)
    {
        writeMessage(llvm::json::Value(makeResponse(id, std::move(result))));
    }

    // Function: Connection::writeError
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
    void Connection::writeError(const llvm::json::Value &id, const Error &error)
    {
        writeMessage(llvm::json::Value(makeErrorResponse(id, error)));
    }
}
