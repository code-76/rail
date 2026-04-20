#include "rail/lsp/compiler_bridge.hpp"

#include <filesystem>
#include <utility>

#include "rail/frontend/source_loader.hpp"

namespace rail::lsp
{
    CompilerFrontEndResult runCompilerFrontEnd(const std::string &filePath,
                                               const std::string &source,
                                               const AnalysisConfig &config)
    {
        CompilerFrontEndResult result;

        rail::frontend::SourceLoaderOptions options;
        options.noImplicitUses = config.noImplicitUses;
        if (!config.projectRoot.empty())
            options.projectRoot = std::filesystem::path(config.projectRoot);
        for (const auto &path : config.importSearchPaths)
            options.importSearchPaths.emplace_back(path);
        options.mainSourceOverride = source;
        options.workerCount = 1;

        rail::core::ScopedDiagnosticCapture capture([&](const rail::core::CapturedDiagnostic &diagnostic)
                                                    {
                                                        result.diagnostics.push_back(diagnostic);
                                                    });

        rail::frontend::SourceLoader loader(filePath, std::move(options));
        try
        {
            result.program = loader.loadProgram();
            result.dependencyFiles = loader.dependencyClosure();
            if (result.dependencyFiles.empty())
                result.dependencyFiles = loader.loadedFileList();
        }
        catch (const rail::core::DiagnosticError &error)
        {
            result.diagnostics.push_back(rail::core::CapturedDiagnostic{error.location(),
                                                                        "error",
                                                                        error.message(),
                                                                        error.hint(),
                                                                        error.notes()});
            if (result.dependencyFiles.empty())
                result.dependencyFiles = loader.loadedFileList();
        }

        return result;
    }
}
