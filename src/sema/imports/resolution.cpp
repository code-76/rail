#include "rail/sema/imports/resolution.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <unordered_set>

namespace rail::sema::imports {

bool isRailCorePath(const std::string &text)
{
    if (text.empty())
        return false;
    const char *home = std::getenv("HOME");
    if (home == nullptr || std::string(home).empty())
        return false;

    const auto exactRoot = (std::filesystem::path(home) / ".rail" / "core").lexically_normal().string();
    auto rootPrefix = exactRoot;
    if (!rootPrefix.empty() && rootPrefix.back() != std::filesystem::path::preferred_separator)
        rootPrefix.push_back(std::filesystem::path::preferred_separator);

    const auto normalized = std::filesystem::path(text).lexically_normal().string();
    return normalized == exactRoot || normalized.rfind(rootPrefix, 0) == 0;
}

bool namespaceMatchesVisibleModule(const ast::Program &program,
                                   const std::string &ns,
                                   bool coreOnly)
{
    if (ns.empty())
        return false;

    for (const auto &[sourceFile, moduleName] : program.imports.moduleNamesByFile)
    {
        if (moduleName != ns)
            continue;
        if (!coreOnly || isRailCorePath(sourceFile))
            return true;
    }
    return false;
}

std::vector<std::string> bareVisibleNamespacesForFile(const ast::Program *program,
                                                      const std::string &file)
{
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;

    const auto pushUnique = [&](const std::string &ns)
    {
        if (ns.empty() || !seen.insert(ns).second)
            return;
        result.push_back(ns);
    };

    if (program == nullptr)
        return result;

    if (const auto it = program->imports.moduleNamesByFile.find(file); it != program->imports.moduleNamesByFile.end())
        pushUnique(it->second);

    if (const auto it = program->imports.visibleModulesByFile.find(file); it != program->imports.visibleModulesByFile.end())
    {
        for (const auto &ns : it->second)
            pushUnique(ns);
    }

    if (result.empty())
    {
        if (const auto it = program->imports.usingNamespacesByFile.find(file); it != program->imports.usingNamespacesByFile.end())
        {
            for (const auto &ns : it->second)
            {
                if (namespaceMatchesVisibleModule(*program, ns, true))
                    pushUnique(ns);
            }
        }
    }

    return result;
}

std::optional<std::string> moduleNameForFile(const ast::Program *program, const std::string &file)
{
    if (program == nullptr)
        return std::nullopt;
    if (const auto it = program->imports.moduleNamesByFile.find(file); it != program->imports.moduleNamesByFile.end())
        return it->second;
    return std::nullopt;
}

std::optional<std::string> namespaceAliasTargetForFile(const ast::Program *program, const std::string &alias, const std::string &file)
{
    if (program == nullptr)
        return std::nullopt;
    if (const auto it = program->imports.namespaceAliasesByFile.find(file); it != program->imports.namespaceAliasesByFile.end())
        if (const auto aliasIt = it->second.find(alias); aliasIt != it->second.end())
            return aliasIt->second;
    return std::nullopt;
}

std::optional<std::string> symbolAliasTargetForFile(const ast::Program *program, const std::string &alias, const std::string &file)
{
    if (program == nullptr)
        return std::nullopt;
    if (const auto it = program->imports.symbolAliasesByFile.find(file); it != program->imports.symbolAliasesByFile.end())
        if (const auto aliasIt = it->second.find(alias); aliasIt != it->second.end())
            return aliasIt->second;
    return std::nullopt;
}

}
