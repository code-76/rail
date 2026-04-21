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

#include "rail/driver/driver.hpp"

#include <iostream>
#include <string>
#include <utility>

#include "rail/driver/modes.hpp"
#include "rail/driver/pipeline.hpp"

namespace rail::driver
{
    int Driver::run(int argc, char **argv)
    {
        try
        {
            parseCommandLine(argc, argv);
            configureEnvironment();
            logInvocation();
            return executeConfiguredFlow();
        }
        catch (const rail::core::DiagnosticError &error)
        {
            return handleDiagnostic(error);
        }
        catch (const std::out_of_range &error)
        {
            return handleLookupError(error);
        }
        catch (const std::exception &error)
        {
            return handleStdException(error);
        }
    }

    void Driver::parseCommandLine(int argc, char **argv)
    {
        cli_ = rail::cli::parseCommandLine(argc, argv);
        trace_.setVerbose(cli_.verbose);
    }

    void Driver::configureEnvironment()
    {
        configureProcessEnvironment(cli_);
    }

    void Driver::logInvocation() const
    {
        if (!trace_.verbose())
            return;

        trace_.note(describeInvocation(cli_));
        trace_.note(describeInputOutput(cli_));
    }

    void Driver::loadSources()
    {
        auto loaded = rail::driver::loadProgram(cli_, trace_);
        loader_ = std::move(loaded.loader);
        program_ = std::move(loaded.program);
        loadedFileCount_ = loaded.loadedFileCount;

        if (trace_.verbose())
            trace_.note("loaded-files=" + std::to_string(loadedFileCount_));
    }

    void Driver::configureSemanticAnalysis()
    {
        rail::driver::configureAnalyzer(analyzer_, cli_);
    }

    void Driver::analyzeProgram()
    {
        if (!program_)
            throw std::runtime_error("compiler driver attempted semantic analysis without a loaded program");
        rail::driver::runSemanticAnalysis(analyzer_, *program_, trace_);
    }

    void Driver::prepareCodeGeneration()
    {
        compileOptions_ = rail::driver::makeCompileOptions(cli_);
    }

    void Driver::generateProgram()
    {
        if (!program_)
            throw std::runtime_error("compiler driver attempted code generation without a loaded program");
        rail::driver::runCodeGeneration(codegen_, *program_, compileOptions_, trace_);
    }

    int Driver::finalizeBuild()
    {
        if (outputMustBeExecutable(cli_))
        {
            ScopedPhase phase(trace_, "running output");
            if (runBuiltOutput(cli_) != 0)
                return 1;
        }

        trace_.finishBuild();
        return 0;
    }

    int Driver::executeArchiveFlow()
    {
        {
            ScopedPhase phase(trace_, "creating static archive");
            const int result = createStaticArchive(cli_);
            if (result != 0)
                return result;
        }
        trace_.finishBuild();
        return 0;
    }

    int Driver::executeConfiguredFlow()
    {
        if (shouldCreateStaticArchive(cli_))
            return executeArchiveFlow();
        loadSources();
        configureSemanticAnalysis();
        analyzeProgram();
        prepareCodeGeneration();
        generateProgram();
        return finalizeBuild();
    }

    int Driver::handleDiagnostic(const rail::core::DiagnosticError &error) const
    {
        rail::core::printDiagnostic(std::cerr, error);
        if (trace_.verbose() && !trace_.currentPhase().empty())
            std::cerr << "rail: failed while " << trace_.currentPhase() << '\n';
        return 1;
    }

    int Driver::handleLookupError(const std::out_of_range &error) const
    {
        std::cerr << "rail: internal lookup error: " << error.what() << "\n";
        std::cerr << "Hint: a compiler lookup missed a registered symbol, type layout, field, or function during compilation.\n";
        if (trace_.verbose() && !trace_.currentPhase().empty())
            std::cerr << "rail: failed while " << trace_.currentPhase() << '\n';
        return 1;
    }

    int Driver::handleStdException(const std::exception &error) const
    {
        std::cerr << "rail: fatal error: " << error.what() << "\n";
        if (trace_.verbose() && !trace_.currentPhase().empty())
            std::cerr << "rail: failed while " << trace_.currentPhase() << '\n';
        std::cerr << "Hint: rerun with --verbose to print phase timings, LLVM verification, and richer failure context.\n";
        return 1;
    }

    int runMain(int argc, char **argv)
    {
        Driver driver;
        return driver.run(argc, argv);
    }
}
