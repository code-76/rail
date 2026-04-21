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

#include "rail/driver/modes.hpp"

#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <sstream>

#include <unistd.h>

#include "rail/cli/command_line.hpp"

namespace rail::driver
{
    void configureProcessEnvironment(const rail::cli::CommandLineOptions &cli)
    {
        ::setenv("RAIL_SILENCE_PROGRESS", "1", 1);
        if (cli.verbose)
        {
            ::setenv("RAIL_VERBOSE", "1", 1);
            if (std::getenv("RAIL_VERIFY_IR") == nullptr)
                ::setenv("RAIL_VERIFY_IR", "1", 1);
        }
        else
        {
            ::unsetenv("RAIL_VERBOSE");
        }
    }

    std::string describeInvocation(const rail::cli::CommandLineOptions &cli)
    {
        return "mode=" + std::to_string(static_cast<int>(cli.mode)) +
               ", opt=" + std::to_string(static_cast<int>(cli.optimizationMode)) +
               ", profile=" + std::to_string(static_cast<int>(cli.buildProfile)) +
               ", jobs=" + std::to_string(cli.compileJobs) +
               ", target-cpu=" + (cli.targetCpu.empty() ? std::string("native") : cli.targetCpu);
    }

    std::string describeInputOutput(const rail::cli::CommandLineOptions &cli)
    {
        if (cli.createStaticArchive)
            return "archive-inputs=" + std::to_string(cli.archiveInputs.size()) + ", output=" + cli.outputPath;
        return "input=" + cli.inputPath + ", output=" + cli.outputPath;
    }

    rail::codegen::OptimizationMode toCodegenOptimizationMode(const rail::cli::CommandLineOptions &cli)
    {
        using CliMode = rail::cli::OptimizationMode;
        using CgMode = rail::codegen::OptimizationMode;

        const auto mode = cli.optimizationExplicit ? cli.optimizationMode : CliMode::None;
        switch (mode)
        {
        case CliMode::O0: return CgMode::O0;
        case CliMode::O1: return CgMode::O1;
        case CliMode::O2: return CgMode::O2;
        case CliMode::O3: return CgMode::O3;
        case CliMode::Ox: return CgMode::Ox;
        case CliMode::None:
        default: return CgMode::None;
        }
    }

    rail::codegen::BuildProfile toCodegenBuildProfile(const rail::cli::CommandLineOptions &cli)
    {
        return cli.buildProfile == rail::cli::BuildProfile::Release ? rail::codegen::BuildProfile::Release
                                                                    : rail::codegen::BuildProfile::Debug;
    }

    bool outputMustBeExecutable(const rail::cli::CommandLineOptions &cli)
    {
        return cli.mode == rail::cli::CommandMode::Run;
    }

    bool shouldEmitDebugSymbols(const rail::cli::CommandLineOptions &cli)
    {
        return cli.mode != rail::cli::CommandMode::Run &&
               cli.buildProfile != rail::cli::BuildProfile::Release;
    }

    bool shouldRunOutput(const rail::cli::CommandLineOptions &cli)
    {
        return cli.mode == rail::cli::CommandMode::Run;
    }

    bool shouldCreateStaticArchive(const rail::cli::CommandLineOptions &cli)
    {
        return cli.createStaticArchive;
    }

    std::string executableCommand(const std::string &outputPath)
    {
        std::filesystem::path path(outputPath);
        if (path.is_relative() && path.parent_path().empty())
            return std::string("./") + path.string();
        return rail::cli::quoteShell(path.string());
    }

    int runBuiltOutput(const rail::cli::CommandLineOptions &cli)
    {
        if (!shouldRunOutput(cli))
            return 0;
        if (cli.emitLLVM || cli.emitObjectOnly || cli.emitShared || cli.createStaticArchive)
            throw std::runtime_error("rail run requires an executable output");
        return std::system(executableCommand(cli.outputPath).c_str());
    }

    int createStaticArchive(const rail::cli::CommandLineOptions &cli)
    {
        if (!shouldCreateStaticArchive(cli))
            return 0;
        std::filesystem::path output(cli.outputPath);
        if (output.has_parent_path())
            std::filesystem::create_directories(output.parent_path());

        std::ostringstream command;
        command << "ar rcs " << rail::cli::quoteShell(output.string());
        for (const auto &input : cli.archiveInputs)
            command << ' ' << rail::cli::quoteShell(input);

        if (std::system(command.str().c_str()) != 0)
            throw std::runtime_error("static archive step failed: " + command.str());
        return 0;
    }
}
