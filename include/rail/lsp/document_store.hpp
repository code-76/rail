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
 *   Document cache abstractions used by the Rail language server.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Document store guide:
 *   - Owns in-memory editor buffers and version tracking for the language server.
 *   - A reliable document cache is essential because LSP diagnostics frequently operate on unsaved content.
 *   - Keep data ownership obvious so editor updates remain cheap and safe.
 */

#include <optional>
#include <string>
#include <unordered_map>

namespace rail::lsp
{
    // Struct: Document
    // Area: language server integration and editor tooling.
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
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    struct Document
    {
        std::string uri;
        std::string path;
        std::string text;
        int version{0};
    };

    // Class: DocumentStore
    // Area: language server integration and editor tooling.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    class DocumentStore
    {
    public:
        void open(std::string uri, std::string path, std::string text, int version);
        void update(const std::string &uri, std::string text, int version);
        void close(const std::string &uri);
        [[nodiscard]] const Document *find(const std::string &uri) const;
        [[nodiscard]] const std::unordered_map<std::string, Document> &all() const noexcept;

    private:
        std::unordered_map<std::string, Document> documents_;
    };
}
