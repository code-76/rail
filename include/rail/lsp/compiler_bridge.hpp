#pragma once

#include <memory>
#include <string>
#include <vector>

#include "rail/ast/ast.hpp"
#include "rail/core/diagnostic.hpp"
#include "rail/lsp/analysis.hpp"

namespace rail::lsp
{
    struct CompilerFrontEndResult
    {
        std::unique_ptr<rail::ast::Program> program;
        std::vector<rail::core::CapturedDiagnostic> diagnostics;
        std::vector<std::string> dependencyFiles;
    };

    [[nodiscard]] CompilerFrontEndResult runCompilerFrontEnd(const std::string &filePath,
                                                             const std::string &source,
                                                             const AnalysisConfig &config);
}
