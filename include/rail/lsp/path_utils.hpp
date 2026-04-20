#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rail::lsp
{
    [[nodiscard]] std::string lspLowerCopy(std::string text);
    [[nodiscard]] std::string lspReadFileText(const std::string &path);
    [[nodiscard]] std::string lspNormalizePath(const std::string &path);
    [[nodiscard]] std::string lspExtractDeclaredModuleName(const std::string &source);
    [[nodiscard]] std::string lspDeriveModuleNameFromPath(const std::filesystem::path &path,
                                                       const std::filesystem::path &root);
    [[nodiscard]] std::vector<std::string> lspNamespacePrefixes(const std::string &qualified);
    [[nodiscard]] std::vector<std::string> lspLoadVoidImportPaths(const std::filesystem::path &manifestPath);
    [[nodiscard]] std::optional<std::filesystem::path> lspFindVoidManifest(const std::filesystem::path &start);
}
