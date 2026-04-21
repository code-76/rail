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
 *   Command-line option model and parser entry points for the Rail compiler.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * CLI interface guide:
 *   - Keeps command-line parsing and user-facing option handling isolated from compiler internals.
 *   - This separation makes it easier to evolve UX, help text, and build flags without leaking CLI concerns into semantic or codegen layers.
 *   - Public comments here are intentionally oriented toward maintainers who touch release packaging and tooling integration.
 */

#include <string>
#include <vector>

namespace rail::cli
{
    enum class CommandMode
    {
        Legacy,
        Build,
        Run,
    };

    enum class OptimizationMode
    {
        None,
        O0,
        O1,
        O2,
        O3,
        Ox,
    };

    enum class BuildProfile
    {
        Debug,
        Release,
    };

    // Struct: CommandLineOptions
    // Area: command-line configuration and entry handling.
    // This struct carries data in a form that adjacent compiler stages can consume without hidden translation steps.
    // Keep field meaning, default state, and ownership expectations easy to audit when the representation evolves.
    // Simple value semantics are preferred here because they make the type cheaper to move, inspect, and reason about.
    // The declaration below is part of the local data contract for parsing, analysis, tooling, or lowering in this subsystem.
    // For AST and semantic nodes especially, small layout changes can ripple into completion, diagnostics, and lowering.
    // This comment block is longer on purpose because data shapes usually outlive the algorithm that first introduced them.
    // Keep cross-subsystem structs explicit and boring rather than clever; that pays back quickly during maintenance.
    // Read nearby helpers before changing layout details, because the current field interpretation is often encoded there.
    // The goal is to make future edits safer by documenting why the shape exists, not just by naming the type.
    // Prefer preserving a straightforward memory model so both humans and tools can inspect this type confidently.
    // Adding fields should trigger a quick review of initialization, copying, diagnostics, and any serialization-like usage.
    struct CommandLineOptions
    {
        CommandMode mode{CommandMode::Legacy};
        std::string inputPath;
        std::string outputPath;
        bool emitLLVM{false};
        bool emitObjectOnly{false};
        bool emitShared{false};
        bool createStaticArchive{false};
        std::vector<std::string> archiveInputs;
        std::vector<std::string> extraLinkArgs;
        std::vector<std::string> forcedSharedRailLibraries;
        std::vector<std::string> librarySearchPaths;
        std::vector<std::string> importSearchPaths;
        std::vector<std::string> nativeIncludeSearchPaths;
        std::vector<std::string> nativeCompileArgs;
        std::vector<std::string> targetFeatureToggles;
        std::vector<std::string> explicitSourceFiles;
        std::string rootPath;
        bool noRoot{false};
        bool noImplicit{false};
        std::vector<std::string> enabledWarnings;
        bool warningsAsErrors{false};
        OptimizationMode optimizationMode{OptimizationMode::None};
        bool optimizationExplicit{false};
        BuildProfile buildProfile{BuildProfile::Debug};
        bool fastNo{false};
        bool stripOutput{false};
        unsigned compileJobs{0};
        std::string targetCpu;
        bool stripSafe{false};
        bool silenceProgress{false};
        bool verbose{false};
    };

    // Function: parseCommandLine
    // Area: command-line configuration and entry handling.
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
    [[nodiscard]] CommandLineOptions parseCommandLine(int argc, char **argv);
    // Function: quoteShell
    // Area: command-line configuration and entry handling.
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
    [[nodiscard]] std::string quoteShell(const std::string &value);
}
