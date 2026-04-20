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
 *   Source loading interfaces for project roots, imports, and file discovery.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Source loading guide:
 *   - Resolves user entry points, imports, and dependency closure construction for both the compiler and the LSP.
 *   - Caching is intentionally kept near the loader so repeated editor actions do not re-read the same files unnecessarily.
 *   - Path resolution rules should stay deterministic because they shape both build reproducibility and editor UX.
 */

#include <filesystem>
#include <optional>
#include <memory>
#include <unordered_set>
#include <vector>
#include <unordered_map>

#include "rail/ast/ast.hpp"

namespace rail::frontend {

// Struct: SourceLoaderOptions
// Area: frontend parsing and source loading.
// This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
// Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
// Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
// The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
// Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
// Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
// Consumers often assume stable naming and stable intent, so avoid turning this into a bag of unrelated state.
// For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
// This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
// Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
// Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
struct IndexedPublicSymbol
{
    enum class Kind
    {
        Callable,
        TypeLike,
    };

    std::string name;
    Kind kind{Kind::Callable};
};

struct SourceLoaderOptions
{
    std::vector<std::filesystem::path> importSearchPaths;
    std::vector<std::filesystem::path> explicitSourceFiles;
    std::optional<std::filesystem::path> projectRoot;
    std::optional<std::string> mainSourceOverride;
    bool noRoot{false};
    bool noImplicitUses{false};
    unsigned workerCount{0};
};

// Resolves entry files, imports, and dependency closure while keeping path policy centralized.
// Class: SourceLoader
// Area: frontend parsing and source loading.
// This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
// Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
// Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
// Prefer explicit helpers over storing ambiguous state that later maintenance would need to rediscover.
// Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
// Review how this class interacts with diagnostics, caches, and source information before altering its layout.
// Readability matters here because this declaration documents architecture as much as it provides behavior.
// If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
// Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
class SourceLoader {
public:
    // The loader is reusable in CLI and editor workflows where the same import graph may be revisited often.
    explicit SourceLoader(std::filesystem::path mainFile,
                      SourceLoaderOptions options = {});

    [[nodiscard]] std::unique_ptr<ast::Program> loadProgram();
    [[nodiscard]] std::vector<std::string> dependencyClosure() const;
    [[nodiscard]] std::vector<std::string> loadedFileList() const;

private:
    // Internal caches keep repeated file and path resolution work inexpensive.
    [[nodiscard]] std::unique_ptr<ast::Program> loadFile(const std::filesystem::path& path);
    void collectDependencyFiles(const std::filesystem::path& path, std::unordered_set<std::string>& closure) const;
    [[nodiscard]] std::unordered_set<std::string> collectDependencyFilesImpl(const std::filesystem::path& path,
                                                                             std::unordered_set<std::string>& active) const;
    std::filesystem::path resolveImportPath(const std::string& importName, bool global, const std::filesystem::path& importerDirectory) const;
    [[nodiscard]] const std::string &readFile(const std::filesystem::path& path) const;
    void ensureModuleIndexBuilt() const;
    void indexModuleFile(const std::filesystem::path& path) const;

    std::filesystem::path mainFile_;
    std::filesystem::path mainDirectory_;
    std::filesystem::path projectRoot_;
    std::vector<std::filesystem::path> importSearchPaths_;
    std::vector<std::filesystem::path> explicitSourceFiles_;
    std::unordered_set<std::string> loadedFiles_;
    std::unordered_set<std::string> activeFiles_;
    std::optional<std::string> mainSourceOverride_;
    bool noRoot_{false};
    bool noImplicitUses_{false};
    unsigned workerCount_{0};
    mutable bool moduleIndexBuilt_{false};
    mutable std::unordered_map<std::string, std::string> fileContentCache_;
    mutable std::unordered_map<std::string, std::filesystem::path> resolvedImportPathCache_;
    mutable std::unordered_map<std::string, std::vector<std::filesystem::path>> modulePathIndex_;
    mutable std::unordered_map<std::string, std::string> indexedModuleNamesByFile_;
    mutable std::unordered_map<std::string, std::vector<IndexedPublicSymbol>> indexedPublicSymbolsByModule_;
    mutable std::unordered_map<std::string, std::vector<std::string>> implicitCoreLeafModules_;
    mutable std::unordered_map<std::string, std::vector<std::string>> implicitCoreCallableModules_;
    mutable std::unordered_map<std::string, std::vector<std::string>> implicitCoreTypeModules_;
    mutable std::vector<std::string> activeLoadStack_;
    mutable std::unordered_map<std::string, std::shared_ptr<const ast::Program>> programCache_;
    mutable std::unordered_map<std::string, std::shared_ptr<const ast::Program>> inProgressProgramCache_;
    mutable std::unordered_map<std::string, std::vector<std::string>> dependencyClosureCache_;
};

}
