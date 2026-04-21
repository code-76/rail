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
 *   Command-line interface parsing, help text generation, and user-facing compiler option validation.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * CLI implementation guide:
 *   - Implements user-facing command parsing, help text, and option normalization for the compiler executable.
 *   - Comments in this file focus on release UX and predictable flag handling rather than compilation internals.
 *   - Keep outputs stable where possible because scripts, tutorials, and editor integrations often depend on them.
 */

#include "rail/cli/command_line.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>

/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::cli
{
    namespace
    {
        constexpr const char *kRailVersion = "1.1.0";

        constexpr const char *RESET = "\033[0m";
        constexpr const char *BOLD = "\033[1m";
        constexpr const char *DIM = "\033[2m";
        constexpr const char *GREEN = "\033[32m";
        constexpr const char *YELLOW = "\033[33m";
        constexpr const char *BLUE = "\033[34m";
        constexpr const char *CYAN = "\033[36m";

        // Function: hostHardwareThreads
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] unsigned hostHardwareThreads()
        {
            const unsigned threads = std::thread::hardware_concurrency();
            return threads == 0 ? 1u : threads;
        }

        // Function: looksLikeLinkInput
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] bool looksLikeLinkInput(const std::string &arg)
        {
            const auto path = std::filesystem::path(arg);
            const auto ext = path.extension().string();
            return ext == ".so" || ext == ".dll" || ext == ".dylib" || ext == ".a" || ext == ".o" || ext == ".obj" || ext == ".lib";
        }

        // Function: defaultOutputFilename
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::string defaultOutputFilename(const CommandLineOptions &options)
        {
            const auto input = std::filesystem::path(options.inputPath);
            if (options.emitLLVM)
                return input.stem().string() + ".ll";
            if (options.emitObjectOnly)
                return input.stem().string() + ".o";
            if (options.emitShared)
            {
#if defined(_WIN32)
                return input.stem().string() + ".dll";
#elif defined(__APPLE__)
                return input.stem().string() + ".dylib";
#else
                return input.stem().string() + ".so";
#endif
            }
            if (options.createStaticArchive)
            {
                const auto archiveStem = input.stem().string().empty() ? std::string("rail") : input.stem().string();
                return "lib" + archiveStem + ".a";
            }
            return input.stem().string();
        }

        // Function: outputLooksLikeDirectory
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] bool outputLooksLikeDirectory(const std::string &rawOutput)
        {
            if (rawOutput.empty())
                return false;

            const auto path = std::filesystem::path(rawOutput);
            std::error_code ec;
            if (std::filesystem::exists(path, ec) && std::filesystem::is_directory(path, ec))
                return true;

            const char last = rawOutput.back();
            if (last == '/' || last == '\\')
                return true;

            if (!path.has_filename() || path.filename().empty())
                return true;

            return rawOutput == "build" || rawOutput == "./build";
        }

        // Function: lowercase
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::string lowercase(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch)
                           { return static_cast<char>(std::tolower(ch)); });
            return value;
        }

        // Function: tryParseCompileJobsValue
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::optional<unsigned> tryParseCompileJobsValue(const std::string &raw)
        {
            const std::string value = lowercase(raw);
            const unsigned threads = hostHardwareThreads();

            if (value == "all")
                return threads;
            if (value == "half")
                return std::max(1u, threads / 2u);
            if (value.empty() || !std::all_of(value.begin(), value.end(), [](unsigned char ch)
                                              { return std::isdigit(ch) != 0; }))
                return std::nullopt;

            const unsigned parsed = static_cast<unsigned>(std::stoul(value));
            if (parsed == 0)
                throw std::runtime_error("--target-cpu requires a value greater than zero");
            return parsed;
        }

        // Function: applyCpuOption
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        void applyCpuOption(CommandLineOptions &options, const std::string &raw)
        {
            if (raw.empty())
                throw std::runtime_error("missing value after --target-cpu");
            if (const auto jobs = tryParseCompileJobsValue(raw))
            {
                options.compileJobs = *jobs;
                return;
            }
            options.targetCpu = raw;
        }

        struct HelpRequest
        {
            bool matched{false};
            unsigned page{1};
        };

        [[nodiscard]] std::optional<unsigned> tryParsePositivePageNumber(const std::string &raw)
        {
            if (raw.empty() || !std::all_of(raw.begin(), raw.end(), [](unsigned char ch)
                                            { return std::isdigit(ch) != 0; }))
                return std::nullopt;
            const unsigned long parsed = std::stoul(raw);
            if (parsed == 0)
                return std::nullopt;
            return static_cast<unsigned>(parsed);
        }

        [[nodiscard]] HelpRequest parseHelpRequest(const std::string &arg)
        {
            const auto parseSuffix = [](const std::string &suffix) -> unsigned
            {
                if (suffix.empty())
                    return 1;
                if (suffix.front() != ':')
                    throw std::runtime_error("invalid help selector; use --help or --help:page=<n>");

                std::optional<unsigned> page;
                std::size_t cursor = 1;
                while (cursor < suffix.size())
                {
                    const auto equals = suffix.find('=', cursor);
                    if (equals == std::string::npos)
                        throw std::runtime_error("invalid help selector; expected key=value after ':'");
                    const auto next = suffix.find(':', equals + 1);
                    const std::string key = suffix.substr(cursor, equals - cursor);
                    const std::string value = next == std::string::npos
                                                  ? suffix.substr(equals + 1)
                                                  : suffix.substr(equals + 1, next - (equals + 1));
                    if (key.empty() || value.empty())
                        throw std::runtime_error("invalid help selector; expected non-empty key=value pair");
                    if (key == "page")
                    {
                        const auto parsedPage = tryParsePositivePageNumber(value);
                        if (!parsedPage)
                            throw std::runtime_error("invalid help page: " + value);
                        page = *parsedPage;
                    }
                    else
                    {
                        throw std::runtime_error("unknown help selector: " + key);
                    }

                    if (next == std::string::npos)
                        break;
                    cursor = next + 1;
                }
                return page.value_or(1u);
            };

            if (arg.rfind("--help", 0) == 0)
                return HelpRequest{true, parseSuffix(arg.substr(6))};
            if (arg.rfind("-h", 0) == 0)
                return HelpRequest{true, parseSuffix(arg.substr(2))};
            return HelpRequest{};
        }

        [[nodiscard]] bool pathLooksAbsolute(const std::string &value)
        {
            return !value.empty() && std::filesystem::path(value).is_absolute();
        }

        void addImportAliasPath(CommandLineOptions &options, const std::string &path)
        {
            if (path.empty())
                throw std::runtime_error("missing value after -I");
            if (pathLooksAbsolute(path))
            {
                options.nativeIncludeSearchPaths.push_back(path);
                options.nativeCompileArgs.push_back("-I" + path);
                return;
            }
            if (options.rootPath.empty())
                options.rootPath = path;
            options.importSearchPaths.push_back(path);
        }

        struct ParsedMachineFlag
        {
            bool matched{false};
            std::string featureToggle;
            std::string cpuOverride;
            std::string passthroughArg;
        };

        [[nodiscard]] ParsedMachineFlag parseMachineFlag(const std::string &arg)
        {
            if (arg.rfind("-m", 0) != 0 || arg.size() <= 2)
                return {};

            ParsedMachineFlag out;
            out.matched = true;
            const std::string body = arg.substr(2);
            const auto equals = body.find('=');
            if (equals == std::string::npos)
            {
                if (body.rfind("no-", 0) == 0 && body.size() > 3)
                    out.featureToggle = "-" + body.substr(3);
                else
                    out.featureToggle = "+" + body;
                return out;
            }

            const std::string key = lowercase(body.substr(0, equals));
            const std::string value = body.substr(equals + 1);
            if (value.empty())
                throw std::runtime_error("missing value after " + arg.substr(0, arg.find('=') + 1));
            if (key == "arch" || key == "cpu" || key == "tune")
                out.cpuOverride = value;
            else
                out.passthroughArg = arg;
            return out;
        }

        // Function: printHelp
        // Area: command-line configuration and entry handling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        void printHelp(unsigned page = 1)
        {
            if (page == 2)
            {
                std::cout
                    << BOLD << CYAN << "Rail Compiler" << RESET << " " << DIM << "(" << kRailVersion << " release)" << RESET << "\n"
                    << BOLD << BLUE << "Help page 2" << RESET << "\n\n"
                    << BOLD << "Native toolchain compatibility:" << RESET << "\n"
                    << "  " << YELLOW << "-I<absolute-path>" << RESET << "   Accept native include directories from external tooling such as pkg-config\n"
                    << "  " << YELLOW << "-isystem <path>" << RESET << "    Accept system include directories from external tooling\n"
                    << "  " << YELLOW << "-Dname[=value]" << RESET << "     Accept native preprocessor definitions for external-tool compatibility\n"
                    << "  " << YELLOW << "-Uname" << RESET << "             Accept native preprocessor undefines for external-tool compatibility\n"
                    << "  " << YELLOW << "-m<feature> / -mno-<feature>" << RESET << "  Map target feature toggles into LLVM target features\n"
                    << "  " << YELLOW << "-march=<cpu>, -mcpu=<cpu>, -mtune=<cpu>" << RESET << "  Feed native CPU selection into Rail target configuration\n"
                    << "  " << YELLOW << "-f..." << RESET << "               Accept native compile flags for external-tool compatibility\n"
                    << "  " << YELLOW << "-pthread" << RESET << "            Preserve pthread-aware linkage through the final native link step\n"
                    << "  " << YELLOW << "-Wl,..." << RESET << "            Forward raw linker options to the final native link step\n"
                    << "  " << YELLOW << "-Xlinker <arg>" << RESET << "       Forward one raw linker argument to the final native link step\n\n"
                    << BOLD << "Help navigation:" << RESET << "\n"
                    << "  " << YELLOW << "--help:page=<n>" << RESET << "    Open a specific help page\n"
                    << "  " << YELLOW << "-h:page=<n>" << RESET << "         Short form for help-page selection\n\n";
                return;
            }

            std::cout
                << BOLD << CYAN << "Rail Compiler" << RESET << " " << DIM << "(" << kRailVersion << " release)" << RESET << "\n\n"
                << BOLD << "Usage:" << RESET << "\n"
                << "  " << GREEN << "railc" << RESET << " <main.rr> [options]\n"
                << "  " << GREEN << "railc build" << RESET << " <main.rr> [options]\n"
                << "  " << GREEN << "railc run" << RESET << " <main.rr> [options]\n\n"
                << BOLD << BLUE << "Modes:" << RESET << "\n"
                << "  " << YELLOW << "debug" << RESET << "             Debug-friendly build profile (default)\n"
                << "  " << YELLOW << "release" << RESET << "           Release profile without debug symbols\n\n"
                << BOLD << BLUE << "Optimization:" << RESET << "\n"
                << "  " << YELLOW << "-O0" << RESET << "               Strip #[safe] methods and direct calls only\n"
                << "  " << YELLOW << "-O1" << RESET << "               Enable partial optimization\n"
                << "  " << YELLOW << "-O2" << RESET << "               Enable strong optimization\n"
                << "  " << YELLOW << "-O3" << RESET << "               Enable aggressive optimization\n"
                << "  " << YELLOW << "-Ox" << RESET << "               Enable maximum optimization and codegen aggressiveness\n"
                << "  " << YELLOW << "-fno" << RESET << "              Force lean fast-codegen policy (omit frame pointers, leaner sections)\n"
                << "  " << YELLOW << "-fstrip" << RESET << "           Strip the final binary after link\n"
                << "  " << YELLOW << "--target-cpu=<name|n|half|all>" << RESET << "  Target CPU name, or worker budget for parallelizable compile phases\n\n"
                << BOLD << BLUE << "Build:" << RESET << "\n"
                << "  " << YELLOW << "-o <path>" << RESET << "          Output path\n"
                << "  " << YELLOW << "--emit-llvm" << RESET << "        Emit LLVM IR (.ll)\n"
                << "  " << YELLOW << "-obj / -c" << RESET << "         Emit object file\n"
                << "  " << YELLOW << "--shared" << RESET << "           Build shared library (.so/.dll/.dylib)\n"
                << "  " << YELLOW << "-ar" << RESET << "               Archive object inputs into a static library (.a)\n"
                << "  " << YELLOW << "--root <path>" << RESET << "      Set project root for module discovery\n"
                << "  " << YELLOW << "-I<path>" << RESET << "            Add Rail import path; relative paths also act as a root alias when no root is set\n"
                << "  " << YELLOW << "--no-root" << RESET << "          Disable automatic project-root module discovery\n"
                << "  " << YELLOW << "--no-implicit" << RESET << "      Disable implicit use injection\n"
                << "  " << YELLOW << "-W<name>" << RESET << "           Enable gated #[warning(\"name\", \"message\")] diagnostics\n"
                << "  " << YELLOW << "-Werror" << RESET << "            Treat warnings as errors\n\n"
                << BOLD << BLUE << "Linking:" << RESET << "\n"
                << "  " << YELLOW << "-L<path>" << RESET << "           Add native linker search directory\n"
                << "  " << YELLOW << "-L <path>" << RESET << "          Add native linker search directory\n"
                << "  " << YELLOW << "-l<name>" << RESET << "          Link native system library (for example -lcairo, -lSDL2)\n"
                << "  " << YELLOW << "-fl<name>" << RESET << "          Force ~/.rail/shared/lib<name>.so for a Rail support library\n\n"
                << BOLD << BLUE << "General:" << RESET << "\n"
                << "  " << YELLOW << "--version, -v" << RESET << "     Show compiler version\n"
                << "  " << YELLOW << "--silence" << RESET << "        Silence legacy progress output (compat)\n"
                << "  " << YELLOW << "--verbose" << RESET << "        Emit detailed phase timings, LLVM verification, and richer fatal context\n"
                << "  " << YELLOW << "--license, -lic" << RESET << "   Show license\n"
                << "  " << YELLOW << "--author, -aut" << RESET << "    Show author (Code-76)\n\n"
                << BOLD << BLUE << "Examples:" << RESET << "\n"
                << "  " << YELLOW << "railc build main.rr -Ox release -fno --target-cpu=all" << RESET << "\n"
                << "  " << YELLOW << "railc run test.rr -O2 release -fstrip" << RESET << "\n"
                << "  " << YELLOW << "railc build app.rr utils.rr --root src -o cache/bin/app" << RESET << "\n\n"
                << BOLD << BLUE << "Notes:" << RESET << "\n"
                << "  " << YELLOW << "module/use" << RESET << "         Core implicit modules resolve from ~/.rail/core; ~/.rail/lib stays explicit via use\n"
                << "  " << YELLOW << "use module::name;" << RESET << "    use never accepts ./ or ../ paths\n"
                << "  " << YELLOW << "railc build a.rr b.rr" << RESET << "   Adds extra source files for module resolution\n"
                << "  " << YELLOW << "<file.so|.dll|.dylib|.a|.o>" << RESET << "  Add native object/library to link\n\n";
        }
    } // namespace

    // Function: quoteShell
    // Area: command-line configuration and entry handling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    std::string quoteShell(const std::string &value)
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

    // Function: parseCommandLine
    // Area: command-line configuration and entry handling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    CommandLineOptions parseCommandLine(int argc, char **argv)
    {
        CommandLineOptions options;
        bool preScannedArchiveMode = false;
        for (int scan = 1; scan < argc; ++scan)
        {
            if (std::string(argv[scan]) == "-ar")
            {
                preScannedArchiveMode = true;
                break;
            }
        }

        int startIndex = 1;
        if (argc > 1)
        {
            const std::string first = argv[1];
            if (first == "build")
            {
                options.mode = CommandMode::Build;
                startIndex = 2;
            }
            else if (first == "run")
            {
                options.mode = CommandMode::Run;
                startIndex = 2;
            }
        }

        for (int i = startIndex; i < argc; ++i)
        {
            const std::string arg = argv[i];

            if (const auto help = parseHelpRequest(arg); help.matched)
            {
                printHelp(help.page);
                std::exit(0);
            }

            if (arg == "--version" || arg == "-v")
            {
                std::cout << "Rail Programming Language version: Rail " << kRailVersion << "\n";
                std::exit(0);
            }

            if (arg == "--license" || arg == "-lic")
            {
                std::cout
                    << "Rail Programming Language\n"
                    << "Copyright (c) Rail Programming Language / Code-76\n"
                    << "License Apache 2.0 <http://www.apache.org/licenses/LICENSE-2.0>\n"
                    << "This software is distributed under the Apache License 2.0.\n"
                    << "See the license text for permissions, conditions, and limitations.\n\n"
                    << "Full license:\n"
                    << "https://github.com/rail-lang/rail/blob/main/LICENSE\n";
                std::exit(0);
            }

            if (arg == "--author" || arg == "-aut")
            {
                std::cout << "Rail Programming Language\nMade by: Code-76\n";
                std::exit(0);
            }

            if (arg == "debug")
            {
                options.buildProfile = BuildProfile::Debug;
                continue;
            }

            if (arg == "release")
            {
                options.buildProfile = BuildProfile::Release;
                continue;
            }

            if (arg == "--emit-llvm")
            {
                options.emitLLVM = true;
                continue;
            }

            if (arg == "-obj" || arg == "-c")
            {
                options.emitObjectOnly = true;
                continue;
            }

            if (arg == "--shared")
            {
                options.emitShared = true;
                continue;
            }

            if (arg == "-ar")
            {
                options.createStaticArchive = true;
                continue;
            }

            if (arg == "-fno")
            {
                options.fastNo = true;
                continue;
            }

            if (arg == "-fstrip")
            {
                options.stripOutput = true;
                continue;
            }

            if (arg == "-fl")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -fl");
                std::string library = argv[++i];
                if (!library.empty() && library[0] == '=')
                    library.erase(library.begin());
                if (library.empty())
                    throw std::runtime_error("missing value after -fl");
                options.forcedSharedRailLibraries.push_back(library);
                continue;
            }

            if (arg.rfind("-fl", 0) == 0 && arg.size() > 3)
            {
                std::string library = arg.substr(3);
                if (!library.empty() && library[0] == '=')
                    library.erase(library.begin());
                if (library.empty())
                    throw std::runtime_error("missing value after -fl");
                options.forcedSharedRailLibraries.push_back(library);
                continue;
            }

            if (arg == "--silence")
            {
                options.silenceProgress = true;
                continue;
            }

            if (arg == "--verbose")
            {
                options.verbose = true;
                continue;
            }

            if (arg == "--target-cpu")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after --target-cpu");
                applyCpuOption(options, argv[++i]);
                continue;
            }

            if (arg.rfind("--target-cpu=", 0) == 0)
            {
                applyCpuOption(options, arg.substr(13));
                continue;
            }

            if (arg == "-O")
                throw std::runtime_error("invalid optimization flag '-O'; hint: use -O0, -O1, -O2, -O3, or -Ox");

            if (arg == "-O0")
            {
                options.optimizationMode = OptimizationMode::O0;
                options.optimizationExplicit = true;
                options.stripSafe = true;
                continue;
            }

            if (arg == "-O1")
            {
                options.optimizationMode = OptimizationMode::O1;
                options.optimizationExplicit = true;
                options.stripSafe = true;
                continue;
            }

            if (arg == "-O2")
            {
                options.optimizationMode = OptimizationMode::O2;
                options.optimizationExplicit = true;
                options.stripSafe = true;
                continue;
            }

            if (arg == "-O3")
            {
                options.optimizationMode = OptimizationMode::O3;
                options.optimizationExplicit = true;
                options.stripSafe = true;
                continue;
            }

            if (arg == "-Ox" || arg == "-OX" || arg == "-Oa" || arg == "-OA")
            {
                options.optimizationMode = OptimizationMode::Ox;
                options.optimizationExplicit = true;
                options.stripSafe = true;
                continue;
            }

            if (arg == "-o")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -o");
                options.outputPath = argv[++i];
                continue;
            }

            if (arg.rfind("--root=", 0) == 0)
            {
                options.rootPath = arg.substr(7);
                if (options.rootPath.empty())
                    throw std::runtime_error("missing value after --root=");
                continue;
            }

            if (arg == "--root")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after --root");
                options.rootPath = argv[++i];
                continue;
            }

            if (arg == "--no-root")
            {
                options.noRoot = true;
                continue;
            }

            if (arg == "--no-implicit")
            {
                options.noImplicit = true;
                continue;
            }

            if (arg == "-I")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -I");
                addImportAliasPath(options, argv[++i]);
                continue;
            }

            if (arg.rfind("-I", 0) == 0 && arg.size() > 2)
            {
                std::string includePath = arg.substr(2);
                if (!includePath.empty() && includePath.front() == '=')
                    includePath.erase(includePath.begin());
                addImportAliasPath(options, includePath);
                continue;
            }

            if (arg == "-Werror")
            {
                options.warningsAsErrors = true;
                continue;
            }

            if (arg.rfind("-W", 0) == 0 && arg.size() > 2)
            {
                std::string warningName = arg.substr(2);
                if (!warningName.empty() && warningName[0] == '=')
                    warningName.erase(warningName.begin());
                if (warningName.empty())
                    throw std::runtime_error("missing value after -W");
                options.enabledWarnings.push_back(warningName);
                continue;
            }


            if (arg == "-L")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -L");
                std::string directory = argv[++i];
                if (directory.empty())
                    throw std::runtime_error("missing value after -L");
                options.librarySearchPaths.push_back(directory);
                continue;
            }

            if (arg.rfind("-L", 0) == 0 && arg.size() > 2)
            {
                std::string directory = arg.substr(2);
                if (!directory.empty() && directory[0] == '=')
                    throw std::runtime_error("unsupported option form: -L=...; use -L<path> or -L <path>");
                if (directory.empty())
                    throw std::runtime_error("missing value after -L");
                options.librarySearchPaths.push_back(directory);
                continue;
            }

            if (arg == "-pthread")
            {
                options.nativeCompileArgs.push_back(arg);
                options.extraLinkArgs.push_back("-lpthread");
                continue;
            }

            if (arg == "-Xlinker")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -Xlinker");
                options.extraLinkArgs.push_back(std::string("-Wl,") + argv[++i]);
                continue;
            }

            if (arg == "-isystem")
            {
                if (i + 1 >= argc)
                    throw std::runtime_error("missing value after -isystem");
                const std::string path = argv[++i];
                options.nativeIncludeSearchPaths.push_back(path);
                options.nativeCompileArgs.push_back("-isystem");
                options.nativeCompileArgs.push_back(path);
                continue;
            }

            if (arg.rfind("-isystem", 0) == 0 && arg.size() > 8)
            {
                const std::string path = arg.substr(8);
                if (path.empty())
                    throw std::runtime_error("missing value after -isystem");
                options.nativeIncludeSearchPaths.push_back(path);
                options.nativeCompileArgs.push_back(arg);
                continue;
            }

            if (arg.rfind("-D", 0) == 0 && arg.size() > 2)
            {
                options.nativeCompileArgs.push_back(arg);
                continue;
            }

            if (arg.rfind("-U", 0) == 0 && arg.size() > 2)
            {
                options.nativeCompileArgs.push_back(arg);
                continue;
            }

            if (const auto machineFlag = parseMachineFlag(arg); machineFlag.matched)
            {
                options.nativeCompileArgs.push_back(arg);
                if (!machineFlag.featureToggle.empty())
                    options.targetFeatureToggles.push_back(machineFlag.featureToggle);
                if (!machineFlag.cpuOverride.empty())
                    applyCpuOption(options, machineFlag.cpuOverride);
                continue;
            }

            if (arg.rfind("-f", 0) == 0 && arg.size() > 2)
            {
                options.nativeCompileArgs.push_back(arg);
                continue;
            }

            if (!arg.empty() && arg[0] == '-')
            {
                if (arg.rfind("-l", 0) == 0 && arg.size() > 2)
                {
                    options.extraLinkArgs.push_back(arg);
                    continue;
                }
                if (arg.rfind("-Wl,", 0) == 0)
                {
                    options.extraLinkArgs.push_back(arg);
                    continue;
                }
                throw std::runtime_error("unknown option: " + arg);
            }

            if (looksLikeLinkInput(arg))
            {
                if (preScannedArchiveMode || options.createStaticArchive)
                {
                    options.archiveInputs.push_back(arg);
                    continue;
                }
                if (options.inputPath.empty())
                {
                    options.inputPath = arg;
                    continue;
                }
                options.extraLinkArgs.push_back(arg);
                continue;
            }

            if (options.inputPath.empty())
            {
                options.inputPath = arg;
                continue;
            }

            const auto extraExt = std::filesystem::path(arg).extension().string();
            if (extraExt == ".rr")
            {
                options.explicitSourceFiles.push_back(arg);
                continue;
            }

            throw std::runtime_error("unrecognized positional input: " + arg);
        }

        if (options.createStaticArchive)
        {
            if (options.emitLLVM || options.emitObjectOnly || options.emitShared)
                throw std::runtime_error("-ar cannot be combined with --emit-llvm, -obj/-c, or --shared");
            if (options.archiveInputs.empty())
                throw std::runtime_error("-ar requires at least one object or archive input");
            if (options.outputPath.empty())
            {
                const auto firstInput = std::filesystem::path(options.archiveInputs.front());
                const auto stem = firstInput.stem().string().empty() ? std::string("rail") : firstInput.stem().string();
                options.outputPath = (std::filesystem::path("build") / ("lib" + stem + ".a")).string();
            }
        }
        else if (options.inputPath.empty())
            throw std::runtime_error("no input file provided");

        if (!options.rootPath.empty() && options.noRoot)
            throw std::runtime_error("--root and --no-root cannot be used together");

        if (options.outputPath.empty())
        {
            const auto input = std::filesystem::path(options.inputPath);
            if (options.emitLLVM)
                options.outputPath = (std::filesystem::path("build") / input.stem()).string() + ".ll";
            else if (options.emitObjectOnly)
                options.outputPath = (std::filesystem::path("build") / input.stem()).string() + ".o";
            else if (options.emitShared)
            {
#if defined(_WIN32)
                options.outputPath = (std::filesystem::path("build") / input.stem()).string() + ".dll";
#elif defined(__APPLE__)
                options.outputPath = (std::filesystem::path("build") / input.stem()).string() + ".dylib";
#else
                options.outputPath = (std::filesystem::path("build") / input.stem()).string() + ".so";
#endif
            }
            else if (options.mode == CommandMode::Build || options.mode == CommandMode::Run)
                options.outputPath = input.stem().string();
            else
                options.outputPath = (std::filesystem::path("build") / input.stem()).string();
        }
        else if (outputLooksLikeDirectory(options.outputPath))
        {
            if (options.createStaticArchive)
            {
                const auto firstInput = std::filesystem::path(options.archiveInputs.front());
                const auto stem = firstInput.stem().string().empty() ? std::string("rail") : firstInput.stem().string();
                options.outputPath = (std::filesystem::path(options.outputPath) / ("lib" + stem + ".a")).string();
            }
            else
            {
                options.outputPath = (std::filesystem::path(options.outputPath) / defaultOutputFilename(options)).string();
            }
        }

        if (options.compileJobs == 0)
            options.compileJobs = hostHardwareThreads();

        return options;
    }
}
