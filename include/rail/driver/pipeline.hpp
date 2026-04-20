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

#pragma once

#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <string>
#include <iostream>

#include "rail/ast/ast.hpp"
#include "rail/cli/command_line.hpp"
#include "rail/codegen/codegen.hpp"
#include "rail/frontend/source_loader.hpp"
#include "rail/sema/analyzer.hpp"

namespace rail::driver
{
    using Clock = std::chrono::steady_clock;

    class BuildTrace
    {
    public:
        explicit BuildTrace(bool enabled = false);

        void setVerbose(bool enabled);
        [[nodiscard]] bool verbose() const;

        void note(const std::string &message) const;
        void begin(const std::string &phase);
        void finish(const std::string &phase, Clock::time_point start) const;
        void finishBuild() const;

        [[nodiscard]] const std::string &currentPhase() const;
        [[nodiscard]] Clock::time_point buildStart() const;

    private:
        bool verbose_{false};
        std::string currentPhase_;
        Clock::time_point buildStart_{Clock::now()};
    };

    class ScopedPhase
    {
    public:
        ScopedPhase(BuildTrace &trace, std::string phase);
        ~ScopedPhase();

        ScopedPhase(const ScopedPhase &) = delete;
        ScopedPhase &operator=(const ScopedPhase &) = delete;

    private:
        BuildTrace &trace_;
        std::string phase_;
        Clock::time_point start_;
        int uncaughtAtStart_{0};
    };

    struct LoadedProgram
    {
        std::unique_ptr<rail::frontend::SourceLoader> loader;
        std::unique_ptr<rail::ast::Program> program;
        std::size_t loadedFileCount{0};
    };

    [[nodiscard]] rail::frontend::SourceLoaderOptions makeSourceLoaderOptions(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] LoadedProgram loadProgram(const rail::cli::CommandLineOptions &cli, BuildTrace &trace);

    void configureAnalyzer(rail::sema::Analyzer &analyzer, const rail::cli::CommandLineOptions &cli);
    void runSemanticAnalysis(rail::sema::Analyzer &analyzer, rail::ast::Program &program, BuildTrace &trace);

    [[nodiscard]] rail::codegen::CompileOptions makeCompileOptions(const rail::cli::CommandLineOptions &cli);
    void runCodeGeneration(rail::codegen::CodeGenerator &codegen,
                           rail::ast::Program &program,
                           const rail::codegen::CompileOptions &options,
                           BuildTrace &trace);
}
