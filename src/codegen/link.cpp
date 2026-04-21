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
 *   Link command construction, native library resolution, and final binary production helpers.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Linking guide:
 *   - Owns the final assembly of native artifacts and linker argument construction.
 *   - Comments focus on reproducibility and platform-facing behavior because linking is where user environments diverge most.
 *   - Any new linker rule should be documented near the code that materializes it.
 */

#include "unit.hpp"
#include "detail.hpp"

#include <llvm/ADT/StringMap.h>

/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::codegen
{
    namespace
    {
        [[nodiscard]] std::string buildHostTargetFeatures()
        {
            auto features = llvm::sys::getHostCPUFeatures();
            std::string out;
            bool first = true;
            for (const auto &feature : features)
            {
                if (!first)
                    out.push_back(',');
                out.push_back(feature.getValue() ? '+' : '-');
                out += feature.getKey().str();
                first = false;
            }
            return out;
        }

        [[nodiscard]] llvm::CodeGenOptLevel toLLVMCodeGenOptLevel(OptimizationMode mode)
        {
            switch (mode)
            {
            case OptimizationMode::O1:
                return llvm::CodeGenOptLevel::Less;
            case OptimizationMode::O2:
                return llvm::CodeGenOptLevel::Default;
            case OptimizationMode::O3:
            case OptimizationMode::Ox:
                return llvm::CodeGenOptLevel::Aggressive;
            case OptimizationMode::None:
            case OptimizationMode::O0:
            default:
                return llvm::CodeGenOptLevel::None;
            }
        }

        [[nodiscard]] bool isAtLeastO2(OptimizationMode mode)
        {
            return mode == OptimizationMode::O2 || mode == OptimizationMode::O3 || mode == OptimizationMode::Ox;
        }

        [[nodiscard]] std::unique_ptr<llvm::TargetMachine> createTunedTargetMachine(const llvm::Target &target,
                                                                                     const llvm::Triple &triple,
                                                                                     bool positionIndependent,
                                                                                     OptimizationMode optimizationMode,
                                                                                     BuildProfile buildProfile,
                                                                                     bool fastNo,
                                                                                     bool stripOutput,
                                                                                     const std::string &requestedCpu)
        {
            llvm::TargetOptions options;
            const bool useLeanSections = buildProfile == BuildProfile::Release || fastNo || stripOutput;
            if (useLeanSections)
            {
                options.FunctionSections = 1;
                options.DataSections = 1;
                options.UniqueSectionNames = 1;
            }
            if (buildProfile == BuildProfile::Release || fastNo)
            {
                options.EnableIPRA = isAtLeastO2(optimizationMode) ? 1 : 0;
                if (optimizationMode == OptimizationMode::Ox || optimizationMode == OptimizationMode::O3)
                    options.LoopAlignment = 32u;
                else
                    options.LoopAlignment = 0u;
            }
            const auto relocModel = positionIndependent ? std::optional<llvm::Reloc::Model>(llvm::Reloc::PIC_) : std::nullopt;

            std::string cpu = requestedCpu;
            std::string features;
            if (cpu.empty() || cpu == "native" || cpu == "host")
            {
                cpu = llvm::sys::getHostCPUName().str();
                if (cpu.empty())
                    cpu = "generic";
                if (cpu != "generic")
                    features = buildHostTargetFeatures();
            }
            else if (cpu == "generic")
            {
                features.clear();
            }
            return std::unique_ptr<llvm::TargetMachine>(
                target.createTargetMachine(triple, cpu, features, options, relocModel, std::nullopt, toLLVMCodeGenOptLevel(optimizationMode)));
        }
    }

    void CodeGenerator::emitObjectFile(const std::string &path, bool positionIndependent)
    {
        const auto outputPath = std::filesystem::path(path);
        if (!outputPath.parent_path().empty())
        {
            std::error_code directoryError;
            std::filesystem::create_directories(outputPath.parent_path(), directoryError);
            if (directoryError)
            {
                core::throwDiagnostic(core::SourceLocation{}, "failed to create object output directory: " + directoryError.message());
            }
        }

        if (!targetMachine_)
        {
            core::throwDiagnostic(core::SourceLocation{}, "target machine not initialized for object emission");
        }

        if (positionIndependent != emitShared_)
        {
            std::string error;
            const llvm::Target *target = llvm::TargetRegistry::lookupTarget(module_->getTargetTriple(), error);
            if (target == nullptr)
                core::throwDiagnostic(core::SourceLocation{}, "failed to resolve LLVM target: " + error);
            targetMachine_ = createTunedTargetMachine(*target,
                                                     module_->getTargetTriple(),
                                                     positionIndependent,
                                                     optimizationMode_,
                                                     buildProfile_,
                                                     fastNo_,
                                                     stripOutput_,
                                                     targetCpu_);
            emitShared_ = positionIndependent;
        }

        module_->setDataLayout(targetMachine_->createDataLayout());

        std::error_code fileError;
        llvm::raw_fd_ostream out(path, fileError, llvm::sys::fs::OF_None);
        if (fileError)
        {
            core::throwDiagnostic(core::SourceLocation{}, "failed to open object output file: " + fileError.message());
        }

        llvm::legacy::PassManager passManager;
        if (targetMachine_->addPassesToEmitFile(passManager, out, nullptr, llvm::CodeGenFileType::ObjectFile))
        {
            core::throwDiagnostic(core::SourceLocation{}, "target machine cannot emit object files for this target");
        }
        passManager.run(*module_);
        out.flush();
    }
    namespace
    {
        [[nodiscard]] std::string quoteShellArg(const std::string &value)
        {
            std::string out = "\"";
            for (const char c : value)
            {
                if (c == '\\' || c == '"')
                    out.push_back('\\');
                out.push_back(c);
            }
            out.push_back('"');
            return out;
        }

        [[nodiscard]] std::vector<std::filesystem::path> defaultElfSearchDirs()
        {
            return {
                "/usr/lib", "/usr/lib64", "/lib", "/lib64",
                "/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu",
                "/usr/lib/aarch64-linux-gnu", "/lib/aarch64-linux-gnu",
                "/usr/lib/riscv64-linux-gnu", "/lib/riscv64-linux-gnu"};
        }

        [[nodiscard]] std::filesystem::path findFirstExisting(const std::vector<std::filesystem::path> &candidates)
        {
            std::error_code ec;
            for (const auto &candidate : candidates)
            {
                if (!candidate.empty() && std::filesystem::exists(candidate, ec))
                    return candidate;
                ec.clear();
            }
            return {};
        }

        [[nodiscard]] std::filesystem::path findRuntimeObject(const std::string &name)
        {
            std::vector<std::filesystem::path> candidates;
            for (const auto &dir : defaultElfSearchDirs())
                candidates.push_back(dir / name);
            return findFirstExisting(candidates);
        }

        [[nodiscard]] std::filesystem::path findDynamicLinker(const std::string &triple)
        {
            std::vector<std::filesystem::path> candidates;
            if (triple.find("x86_64") != std::string::npos)
            {
                candidates = {"/lib64/ld-linux-x86-64.so.2", "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2", "/lib/ld-linux-x86-64.so.2"};
            }
            else if (triple.find("aarch64") != std::string::npos)
            {
                candidates = {"/lib/ld-linux-aarch64.so.1", "/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1"};
            }
            else if (triple.find("riscv64") != std::string::npos)
            {
                candidates = {"/lib/ld-linux-riscv64-lp64d.so.1", "/lib/riscv64-linux-gnu/ld-linux-riscv64-lp64d.so.1"};
            }
            else if (triple.find("i386") != std::string::npos || triple.find("i686") != std::string::npos)
            {
                candidates = {"/lib/ld-linux.so.2", "/lib/i386-linux-gnu/ld-linux.so.2"};
            }
            return findFirstExisting(candidates);
        }

        [[nodiscard]] std::string pkgConfigLibsOnly(const std::string &package)
        {
            const std::string command = "pkg-config --libs " + package + " 2>/dev/null";
            FILE *pipe = popen(command.c_str(), "r");
            if (pipe == nullptr)
                return {};
            std::string out;
            char buffer[256];
            while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
                out += buffer;
            pclose(pipe);
            while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back())))
                out.pop_back();
            return out;
        }

        [[nodiscard]] std::string normalizeLdArg(const std::string &arg)
        {
            if (arg.rfind("-Wl,", 0) != 0)
                return arg;
            std::string out;
            std::stringstream ss(arg.substr(4));
            std::string item;
            bool first = true;
            while (std::getline(ss, item, ','))
            {
                if (item.empty())
                    continue;
                if (!first)
                    out += ' ';
                out += item;
                first = false;
            }
            return out;
        }
    }

    std::string CodeGenerator::buildExtraLinkFlags(const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const
    {
        std::string flags;
        std::vector<std::string> groupedStaticArchives;
        const auto appendLinkInput = [&](const std::string &input)
        {
            if (input.empty())
                return;
            const auto path = std::filesystem::path(input);
            if (isStaticArchiveLinkInputExtension(path))
            {
                groupedStaticArchives.push_back(quoteShellArg(input));
                return;
            }
            flags += " " + quoteShellArg(input);
        };

        for (const auto &searchPath : librarySearchPaths)
        {
            if (searchPath.empty())
                continue;
            flags += " -L" + quoteShellArg(searchPath);
        }

        const bool releaseLike = buildProfile_ == BuildProfile::Release || fastNo_ || stripOutput_;
        if (releaseLike)
        {
            flags += " --gc-sections --as-needed";
            if (optimizationMode_ == OptimizationMode::O2 || optimizationMode_ == OptimizationMode::O3 || optimizationMode_ == OptimizationMode::Ox)
                flags += " -O2";
            if (stripOutput_)
                flags += " --build-id=none";
        }

        const auto railSupportPlan = discoverRailSupportLinkPlan(usedExternCSymbols_, forcedSharedRailLibraries);
        if (railSupportPlan.usesSharedRailLibs)
        {
            const auto sharedDir = railSharedSearchDir();
            if (!sharedDir.empty())
            {
                flags += " -L" + quoteShellArg(sharedDir.string());
#if !defined(_WIN32)
                flags += " -rpath " + quoteShellArg(sharedDir.string());
                flags += " -rpath-link " + quoteShellArg(sharedDir.string());
#endif
            }
        }
        for (const auto &input : railSupportPlan.linkInputs)
            appendLinkInput(input.string());

        for (const auto &arg : extraLinkArgs)
        {
            const auto normalized = normalizeLdArg(arg);
            if (normalized.empty())
                continue;
            const bool rawLinkerFlag = normalized.rfind("-l", 0) == 0 || normalized.rfind("-L", 0) == 0 || normalized.rfind("-rpath", 0) == 0 || normalized[0] == '-';
            if (rawLinkerFlag)
            {
                flags += " ";
                flags += normalized;
                continue;
            }
            appendLinkInput(normalized);
        }

        if (!groupedStaticArchives.empty())
        {
            flags += " --start-group";
            for (const auto &archive : groupedStaticArchives)
                flags += " " + archive;
            flags += " --end-group";
        }
        return flags;
    }

    void CodeGenerator::linkExecutable(const std::string &objectPath, const std::string &outputPath, const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const
    {
#if defined(_WIN32) || defined(__APPLE__)
        core::throwDiagnostic(core::SourceLocation{}, "ld-based linking is currently supported only on ELF targets");
#else
        const auto crt1 = findRuntimeObject("crt1.o");
        const auto crti = findRuntimeObject("crti.o");
        const auto crtn = findRuntimeObject("crtn.o");
        const auto dynamicLinker = findDynamicLinker(module_->getTargetTriple().str());
        if (crt1.empty() || crti.empty() || crtn.empty() || dynamicLinker.empty())
            core::throwDiagnostic(core::SourceLocation{}, "failed to resolve ELF runtime objects for ld link step");

        const std::string command =
            std::string("ld -o ") + quoteShellArg(outputPath) +
            " " + quoteShellArg(crt1.string()) +
            " " + quoteShellArg(crti.string()) +
            " " + quoteShellArg(objectPath) +
            buildExtraLinkFlags(extraLinkArgs, forcedSharedRailLibraries, librarySearchPaths) +
            " -dynamic-linker " + quoteShellArg(dynamicLinker.string()) +
            " -lc -lm " + quoteShellArg(crtn.string());
        if (std::system(command.c_str()) != 0)
            core::throwDiagnostic(core::SourceLocation{}, "link step failed: " + command);
#endif
    }

    void CodeGenerator::linkSharedLibrary(const std::string &objectPath, const std::string &outputPath, const std::vector<std::string> &extraLinkArgs, const std::vector<std::string> &forcedSharedRailLibraries, const std::vector<std::string> &librarySearchPaths) const
    {
#if defined(_WIN32) || defined(__APPLE__)
        core::throwDiagnostic(core::SourceLocation{}, "ld-based shared linking is currently supported only on ELF targets");
#else
        const std::string soname = std::filesystem::path(outputPath).filename().string();
        const std::string command =
            std::string("ld -shared -o ") + quoteShellArg(outputPath) +
            " " + quoteShellArg(objectPath) +
            buildExtraLinkFlags(extraLinkArgs, forcedSharedRailLibraries, librarySearchPaths) +
            " -soname " + quoteShellArg(soname) +
            " -lc -lm";
        if (std::system(command.c_str()) != 0)
            core::throwDiagnostic(core::SourceLocation{}, "shared link step failed: " + command);
#endif
    }

}