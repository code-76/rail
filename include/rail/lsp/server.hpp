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
 *   Public language server interface and top-level request handling declarations.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * LSP server guide:
 *   - Defines the request handling surface for Rail editor integrations.
 *   - The server coordinates document state, protocol mapping, and compiler-powered insights while keeping transport details contained.
 *   - Clear comments here help maintain responsiveness and feature parity across editors.
 */

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rail/jsonrpc/connection.hpp"
#include "rail/lsp/analysis.hpp"
#include "rail/lsp/document_store.hpp"
#include "rail/lsp/workspace_index.hpp"

namespace rail::lsp
{
    // Class: Server
    // Area: language server integration and editor tooling.
    // This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
    // Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
    // Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
    // Readability matters here because this declaration documents architecture as much as it provides behavior.
    // If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
    // Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
    // Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
    // Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
    // Review how this class interacts with diagnostics, caches, and source information before altering its layout.
    class Server
    {
    public:
        explicit Server(jsonrpc::Connection &connection);
        int run();

    private:
        struct CachedAnalysis
        {
            int version{-1};
            DocumentAnalysis analysis;
        };

        void handleMessage(const llvm::json::Value &message);
        void handleRequest(const llvm::json::Object &object,
                           const std::string &method,
                           const llvm::json::Value &id);
        void handleNotification(const llvm::json::Object &object,
                                const std::string &method);

        void publishDiagnostics(const Document &document);
        void clearDiagnostics(const std::string &uri);
        AnalysisConfig analysisConfigFor(const Document &document) const;
        const DocumentAnalysis &analysisFor(const Document &document);
        void invalidateAnalysis(const std::string &uri);
        void invalidateWorkspaceIndex();
        void clearPublishedDependencyDiagnostics(const std::string &ownerUri);
        void ensureWorkspaceIndex(const Document &document) const;
        [[nodiscard]] std::vector<CompletionItem> completionItemsFor(const Document &document, const Position &position);

        [[nodiscard]] llvm::json::Object initializeResult() const;
        [[nodiscard]] std::vector<std::string> effectiveImportPaths(const std::string &filePath) const;

        jsonrpc::Connection &connection_;
        DocumentStore documents_;
        std::vector<std::string> configuredImportPaths_;
        std::string workspaceRoot_;
        mutable std::unordered_map<std::string, std::vector<std::string>> manifestImportPathCache_;
        mutable WorkspaceIndex workspaceIndex_;
        std::unordered_map<std::string, CachedAnalysis> analysisCache_;
        std::unordered_map<std::string, std::unordered_set<std::string>> publishedDiagnosticsByOwner_;
        bool initialized_{false};
        bool shutdownRequested_{false};
        int exitCode_{0};
    };
}
