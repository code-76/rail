#include "rail/lsp/workspace_index.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#include "rail/lsp/path_utils.hpp"

namespace rail::lsp
{
    void rebuildWorkspaceIndex(WorkspaceIndex &index,
                               const std::vector<std::string> &roots,
                               const DocumentStore &documents)
    {
        index = WorkspaceIndex{};
        index.roots = roots;

        std::unordered_map<std::string, std::string> openTextByPath;
        for (const auto &[uri, openDocument] : documents.all())
        {
            (void)uri;
            const auto normalized = lspNormalizePath(openDocument.path);
            if (!normalized.empty())
                openTextByPath[normalized] = openDocument.text;
        }

        std::unordered_set<std::string> seenModules;
        std::unordered_set<std::string> seenNamespaces;

        auto indexFile = [&](const std::filesystem::path &path, const std::filesystem::path &root)
        {
            const auto normalized = lspNormalizePath(path.string());
            const auto textIt = openTextByPath.find(normalized);
            const auto text = textIt != openTextByPath.end() ? textIt->second : lspReadFileText(normalized);
            if (text.empty())
                return;

            auto moduleName = lspExtractDeclaredModuleName(text);
            if (moduleName.empty())
                moduleName = lspDeriveModuleNameFromPath(path, root);
            if (moduleName.empty() || !seenModules.insert(moduleName).second)
                return;

            index.modules.push_back(WorkspaceModuleEntry{moduleName, normalized});
            index.moduleToFile.emplace(moduleName, normalized);
            for (const auto &ns : lspNamespacePrefixes(moduleName))
            {
                if (seenNamespaces.insert(ns).second)
                    index.namespaces.push_back(ns);
            }
        };

        for (const auto &rootText : roots)
        {
            if (rootText.empty())
                continue;
            std::error_code ec;
            std::filesystem::path rootPath(rootText);
            if (!std::filesystem::exists(rootPath, ec))
                continue;

            if (std::filesystem::is_regular_file(rootPath, ec))
            {
                if (rootPath.extension() == ".rr")
                    indexFile(rootPath, rootPath.parent_path());
                continue;
            }

            std::filesystem::recursive_directory_iterator it(rootPath, ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                const auto &entry = *it;
                const auto name = entry.path().filename().string();
                if (entry.is_directory(ec))
                {
                    if (name == ".git" || name == ".cache" || name == "build" || name == "bin")
                        it.disable_recursion_pending();
                    continue;
                }
                if (!entry.is_regular_file(ec) || entry.path().extension() != ".rr")
                    continue;
                indexFile(entry.path(), rootPath);
            }
        }

        std::sort(index.modules.begin(), index.modules.end(), [](const WorkspaceModuleEntry &lhs, const WorkspaceModuleEntry &rhs)
                  { return lspLowerCopy(lhs.moduleName) < lspLowerCopy(rhs.moduleName); });
        std::sort(index.namespaces.begin(), index.namespaces.end(), [](const std::string &lhs, const std::string &rhs)
                  { return lspLowerCopy(lhs) < lspLowerCopy(rhs); });
        index.dirty = false;
    }
}
