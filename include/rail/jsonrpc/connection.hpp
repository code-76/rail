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
 *   Transport-level JSON-RPC connection abstractions.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * JSON-RPC connection guide:
 *   - Wraps transport-neutral JSON-RPC messaging used by the Rail language server.
 *   - The intent is to keep framing and message lifecycle code isolated from Rail-specific editor logic.
 *   - Documentation in this layer helps maintain protocol correctness under editor concurrency and partial reads.
 */

#include <istream>
#include <mutex>
#include <optional>
#include <ostream>

#include <llvm/Support/JSON.h>

#include "rail/jsonrpc/types.hpp"

namespace rail::jsonrpc
{
    // Class: Connection
    // Area: JSON-RPC transport and message framing.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    class Connection
    {
    public:
        Connection(std::istream &input, std::ostream &output);

        std::optional<llvm::json::Value> readMessage(std::string &errorMessage);
        void writeMessage(const llvm::json::Value &message);
        void writeNotification(std::string method, llvm::json::Value params);
        void writeResponse(const llvm::json::Value &id, llvm::json::Value result);
        void writeError(const llvm::json::Value &id, const Error &error);

    private:
        std::istream &input_;
        std::ostream &output_;
        std::mutex writeMutex_;
    };
}
