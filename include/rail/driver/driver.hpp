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

#include <cstddef>
#include <memory>
#include <stdexcept>

#include "rail/ast/ast.hpp"
#include "rail/cli/command_line.hpp"
#include "rail/codegen/codegen.hpp"
#include "rail/core/diagnostic.hpp"
#include "rail/driver/pipeline.hpp"
#include "rail/frontend/source_loader.hpp"
#include "rail/sema/analyzer.hpp"

namespace rail::driver
{
    class Driver
    {
    public:
        Driver() = default;

        int run(int argc, char **argv);

    private:
        void parseCommandLine(int argc, char **argv);
        void configureEnvironment();
        void logInvocation() const;
        void loadSources();
        void configureSemanticAnalysis();
        void analyzeProgram();
        void prepareCodeGeneration();
        void generateProgram();
        int finalizeBuild();
        int executeArchiveFlow();
        int executeConfiguredFlow();

        int handleDiagnostic(const rail::core::DiagnosticError &error) const;
        int handleLookupError(const std::out_of_range &error) const;
        int handleStdException(const std::exception &error) const;

        rail::cli::CommandLineOptions cli_{};
        BuildTrace trace_{};
        std::unique_ptr<rail::frontend::SourceLoader> loader_;
        std::unique_ptr<rail::ast::Program> program_;
        rail::sema::Analyzer analyzer_;
        rail::codegen::CodeGenerator codegen_;
        rail::codegen::CompileOptions compileOptions_{};
        std::size_t loadedFileCount_{0};
    };

    [[nodiscard]] int runMain(int argc, char **argv);
}
