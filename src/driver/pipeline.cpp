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
 * Repository: https://github.com/code-76/rail
 */

#include "rail/driver/pipeline.hpp"

#include <utility>

#include "rail/driver/modes.hpp"

namespace rail::driver
{
    BuildTrace::BuildTrace(bool enabled)
        : verbose_(enabled)
    {
    }

    void BuildTrace::setVerbose(bool enabled)
    {
        verbose_ = enabled;
        buildStart_ = Clock::now();
        currentPhase_.clear();
    }

    bool BuildTrace::verbose() const
    {
        return verbose_;
    }

    void BuildTrace::note(const std::string &message) const
    {
        if (!verbose_)
            return;
        std::cerr << "rail: " << message << '\n';
    }

    void BuildTrace::begin(const std::string &phase)
    {
        currentPhase_ = phase;
        if (!verbose_)
            return;
        std::cerr << "rail: " << phase << "..." << '\n';
    }

    void BuildTrace::finish(const std::string &phase, Clock::time_point start) const
    {
        if (!verbose_)
            return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        std::cerr << "rail: " << phase << " done in " << elapsed << " ms" << '\n';
    }

    void BuildTrace::finishBuild() const
    {
        if (!verbose_)
            return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - buildStart_).count();
        std::cerr << "rail: build completed in " << elapsed << " ms" << '\n';
    }

    const std::string &BuildTrace::currentPhase() const
    {
        return currentPhase_;
    }

    Clock::time_point BuildTrace::buildStart() const
    {
        return buildStart_;
    }

    ScopedPhase::ScopedPhase(BuildTrace &trace, std::string phase)
        : trace_(trace),
          phase_(std::move(phase)),
          start_(Clock::now()),
          uncaughtAtStart_(std::uncaught_exceptions())
    {
        trace_.begin(phase_);
    }

    ScopedPhase::~ScopedPhase()
    {
        if (std::uncaught_exceptions() == uncaughtAtStart_)
            trace_.finish(phase_, start_);
    }

    rail::frontend::SourceLoaderOptions makeSourceLoaderOptions(const rail::cli::CommandLineOptions &cli)
    {
        rail::frontend::SourceLoaderOptions options;
        options.noRoot = cli.noRoot;
        options.noImplicitUses = cli.noImplicit;

        if (!cli.rootPath.empty())
            options.projectRoot = std::filesystem::path(cli.rootPath);

        for (const auto &path : cli.importSearchPaths)
            options.importSearchPaths.emplace_back(path);

        for (const auto &path : cli.explicitSourceFiles)
            options.explicitSourceFiles.emplace_back(path);

        options.workerCount = cli.compileJobs;
        return options;
    }

    LoadedProgram loadProgram(const rail::cli::CommandLineOptions &cli, BuildTrace &trace)
    {
        LoadedProgram loaded;
        loaded.loader = std::make_unique<rail::frontend::SourceLoader>(cli.inputPath, makeSourceLoaderOptions(cli));

        {
            ScopedPhase phase(trace, "loading sources");
            loaded.program = loaded.loader->loadProgram();
            loaded.loadedFileCount = loaded.loader->loadedFileList().size();
        }

        return loaded;
    }

    void configureAnalyzer(rail::sema::Analyzer &analyzer, const rail::cli::CommandLineOptions &cli)
    {
        analyzer.setSharedBuild(cli.emitShared);
        analyzer.setEntryPointRequired(!cli.emitObjectOnly);
        analyzer.setEnabledWarnings(cli.enabledWarnings);
        analyzer.setWarningsAsErrors(cli.warningsAsErrors);
        analyzer.setStripSafe(cli.stripSafe);
    }

    void runSemanticAnalysis(rail::sema::Analyzer &analyzer, rail::ast::Program &program, BuildTrace &trace)
    {
        ScopedPhase phase(trace, "semantic analysis");
        analyzer.analyze(program);
    }

    rail::codegen::CompileOptions makeCompileOptions(const rail::cli::CommandLineOptions &cli)
    {
        return rail::codegen::CompileOptions{
            cli.inputPath,
            cli.outputPath,
            cli.emitLLVM,
            cli.emitObjectOnly,
            cli.emitShared,
            cli.extraLinkArgs,
            cli.forcedSharedRailLibraries,
            cli.librarySearchPaths,
            cli.targetFeatureToggles,
            toCodegenOptimizationMode(cli),
            toCodegenBuildProfile(cli),
            cli.optimizationExplicit && cli.optimizationMode == rail::cli::OptimizationMode::Ox,
            cli.fastNo,
            cli.stripOutput,
            shouldEmitDebugSymbols(cli),
            cli.compileJobs,
            cli.targetCpu,
            cli.verbose,
        };
    }

    void runCodeGeneration(rail::codegen::CodeGenerator &codegen,
                           rail::ast::Program &program,
                           const rail::codegen::CompileOptions &options,
                           BuildTrace &trace)
    {
        ScopedPhase phase(trace, "code generation");
        codegen.compile(program, options);
    }
}
