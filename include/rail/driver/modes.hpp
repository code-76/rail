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

#include <string>

#include "rail/cli/command_line.hpp"
#include "rail/codegen/codegen.hpp"

namespace rail::driver
{
    void configureProcessEnvironment(const rail::cli::CommandLineOptions &cli);

    [[nodiscard]] std::string describeInvocation(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] std::string describeInputOutput(const rail::cli::CommandLineOptions &cli);

    [[nodiscard]] rail::codegen::OptimizationMode toCodegenOptimizationMode(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] rail::codegen::BuildProfile toCodegenBuildProfile(const rail::cli::CommandLineOptions &cli);

    [[nodiscard]] bool outputMustBeExecutable(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] bool shouldEmitDebugSymbols(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] bool shouldRunOutput(const rail::cli::CommandLineOptions &cli);
    [[nodiscard]] bool shouldCreateStaticArchive(const rail::cli::CommandLineOptions &cli);

    [[nodiscard]] std::string executableCommand(const std::string &outputPath);
    [[nodiscard]] int runBuiltOutput(const rail::cli::CommandLineOptions &cli);
    int createStaticArchive(const rail::cli::CommandLineOptions &cli);
}
