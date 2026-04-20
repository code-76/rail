#include "rail/frontend/imports/graph.hpp"

#include <algorithm>

namespace rail::frontend::imports {
namespace {
void pushUnique(std::vector<std::string> &dest, const std::string &value)
{
    if (value.empty())
        return;
    if (std::find(dest.begin(), dest.end(), value) == dest.end())
        dest.push_back(value);
}

[[nodiscard]] bool isImportSelectableDeclaration(const ast::Decl &decl)
{
    if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
        return !fn->isPrivate;
    if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
        return !ext->isPrivate;
    if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
        return !klass->isPrivate;
    if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
        return !tmpl->isPrivate;
    if (const auto *enm = dynamic_cast<const ast::EnumDecl *>(&decl))
        return !enm->isPrivate;
    if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
        return !alias->isPrivate;
    if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
        return !global->isPrivate;
    return false;
}

[[nodiscard]] std::string declName(const ast::Decl &decl)
{
    if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
        return fn->name;
    if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
        return ext->name;
    if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
        return klass->name;
    if (const auto *tmpl = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
        return tmpl->name;
    if (const auto *enm = dynamic_cast<const ast::EnumDecl *>(&decl))
        return enm->name;
    if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
        return alias->name;
    if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
        return global->name;
    return {};
}

template <typename T>
void mergeVectorMap(std::unordered_map<std::string, std::vector<T>> &dest,
                    const std::unordered_map<std::string, std::vector<T>> &src)
{
    for (const auto &[fileName, values] : src)
    {
        auto &out = dest[fileName];
        for (const auto &value : values)
        {
            if (std::find(out.begin(), out.end(), value) == out.end())
                out.push_back(value);
        }
    }
}

void mergeAliasMap(std::unordered_map<std::string, std::unordered_map<std::string, std::string>> &dest,
                   const std::unordered_map<std::string, std::unordered_map<std::string, std::string>> &src)
{
    for (const auto &[fileName, aliases] : src)
    {
        auto &out = dest[fileName];
        for (const auto &[alias, target] : aliases)
            out[alias] = target;
    }
}
} // namespace

std::string moduleLeafName(const std::string &moduleName)
{
    const auto pos = moduleName.rfind("::");
    return pos == std::string::npos ? moduleName : moduleName.substr(pos + 2);
}

void mergeImportGraph(ast::ImportGraph &dest, const ast::ImportGraph &src)
{
    mergeVectorMap(dest.usingNamespacesByFile, src.usingNamespacesByFile);
    mergeAliasMap(dest.namespaceAliasesByFile, src.namespaceAliasesByFile);
    mergeVectorMap(dest.visibleModulesByFile, src.visibleModulesByFile);
    mergeAliasMap(dest.symbolAliasesByFile, src.symbolAliasesByFile);
    for (const auto &[fileName, moduleName] : src.moduleNamesByFile)
        dest.moduleNamesByFile.emplace(fileName, moduleName);
    mergeVectorMap(dest.privateImportVisibleFilesByFile, src.privateImportVisibleFilesByFile);
    mergeVectorMap(dest.publicUsingNamespacesByFile, src.publicUsingNamespacesByFile);
    mergeAliasMap(dest.publicNamespaceAliasesByFile, src.publicNamespaceAliasesByFile);
    mergeVectorMap(dest.publicVisibleModulesByFile, src.publicVisibleModulesByFile);
    mergeAliasMap(dest.publicSymbolAliasesByFile, src.publicSymbolAliasesByFile);
    mergeVectorMap(dest.publicImportVisibleFilesByFile, src.publicImportVisibleFilesByFile);
}

void addNamespaceVisibility(ast::ImportGraph &graph, const std::string &targetFile, const std::string &qualifiedNamespace, bool isPublic)
{
    if (qualifiedNamespace.empty())
        return;
    auto &dest = isPublic ? graph.publicUsingNamespacesByFile[targetFile] : graph.usingNamespacesByFile[targetFile];
    pushUnique(dest, qualifiedNamespace);
    std::size_t split = 0;
    while ((split = qualifiedNamespace.find("::", split)) != std::string::npos)
    {
        const auto prefix = qualifiedNamespace.substr(0, split);
        if (!prefix.empty())
            pushUnique(dest, prefix);
        split += 2;
    }
}


void addVisibleModule(ast::ImportGraph &graph, const std::string &targetFile, const std::string &qualifiedModule, bool isPublic)
{
    if (qualifiedModule.empty())
        return;
    auto &dest = isPublic ? graph.publicVisibleModulesByFile[targetFile] : graph.visibleModulesByFile[targetFile];
    pushUnique(dest, qualifiedModule);
}

void addNamespaceAlias(ast::ImportGraph &graph, const std::string &targetFile, const std::string &aliasName, const std::string &moduleName, bool isPublic)
{
    if (aliasName.empty())
        return;
    auto &dest = isPublic ? graph.publicNamespaceAliasesByFile[targetFile] : graph.namespaceAliasesByFile[targetFile];
    dest[aliasName] = moduleName;
}

void addSymbolAlias(ast::ImportGraph &graph, const std::string &targetFile, const std::string &aliasName, const std::string &target, bool isPublic)
{
    if (aliasName.empty() || target.empty())
        return;
    auto &dest = isPublic ? graph.publicSymbolAliasesByFile[targetFile] : graph.symbolAliasesByFile[targetFile];
    dest[aliasName] = target;
}

void addVisibleFile(ast::ImportGraph &graph, const std::string &targetFile, const std::string &visibleFile, bool isPublic)
{
    auto &dest = isPublic ? graph.publicImportVisibleFilesByFile[targetFile] : graph.privateImportVisibleFilesByFile[targetFile];
    pushUnique(dest, visibleFile);
}

void exportIndexedSymbolsForFile(ast::ImportGraph &graph,
                                 const std::unordered_map<std::string, std::vector<IndexedPublicSymbol>> &indexedPublicSymbolsByModule,
                                 const std::string &targetFile,
                                 const std::string &moduleName,
                                 bool callableOnly,
                                 bool isPublic)
{
    if (moduleName.empty())
        return;
    const auto indexedIt = indexedPublicSymbolsByModule.find(moduleName);
    if (indexedIt == indexedPublicSymbolsByModule.end())
        return;

    auto &dest = isPublic ? graph.publicSymbolAliasesByFile[targetFile] : graph.symbolAliasesByFile[targetFile];
    for (const auto &entry : indexedIt->second)
    {
        if (entry.name.empty())
            continue;
        if (callableOnly && entry.kind != IndexedPublicSymbol::Kind::Callable)
            continue;
        const std::string symbolTarget = moduleName + "::" + entry.name;
        if (const auto existing = dest.find(entry.name); existing != dest.end())
        {
            if (existing->second != symbolTarget)
                dest.erase(existing);
            continue;
        }
        dest[entry.name] = symbolTarget;
    }
}

void exportDeclaredSymbolsForFile(ast::ImportGraph &graph,
                                  const std::string &targetFile,
                                  const ast::Program &program,
                                  const std::string &sourceFile,
                                  bool callableOnly,
                                  bool isPublic)
{
    if (targetFile.empty() || sourceFile.empty())
        return;

    auto &dest = isPublic ? graph.publicSymbolAliasesByFile[targetFile] : graph.symbolAliasesByFile[targetFile];
    const auto record = [&](const std::string &aliasName, const std::string &symbolTarget)
    {
        if (aliasName.empty() || symbolTarget.empty())
            return;
        if (const auto existing = dest.find(aliasName); existing != dest.end())
        {
            if (existing->second != symbolTarget)
                dest.erase(existing);
            return;
        }
        dest[aliasName] = symbolTarget;
    };

    for (const auto &decl : program.declarations)
    {
        if (!decl || decl->location.file != sourceFile || !isImportSelectableDeclaration(*decl))
            continue;

        if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
        {
            const auto split = fn->name.rfind("::");
            const std::string aliasName = split == std::string::npos ? fn->name : fn->name.substr(split + 2);
            record(aliasName, fn->name);
            continue;
        }
        if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(decl.get()))
        {
            const auto split = ext->name.rfind("::");
            const std::string aliasName = split == std::string::npos ? ext->name : ext->name.substr(split + 2);
            record(aliasName, ext->name);
            continue;
        }
        if (callableOnly)
            continue;
        if (const auto qualifiedName = declName(*decl); !qualifiedName.empty())
        {
            const auto split = qualifiedName.rfind("::");
            const std::string aliasName = split == std::string::npos ? qualifiedName : qualifiedName.substr(split + 2);
            record(aliasName, qualifiedName);
        }
    }
}

void copyPublicImportSurface(ast::ImportGraph &graph,
                             const std::string &targetFile,
                             const ast::Program &importedProgram,
                             const std::string &sourceFile)
{
    if (const auto it = importedProgram.imports.publicUsingNamespacesByFile.find(sourceFile); it != importedProgram.imports.publicUsingNamespacesByFile.end())
        for (const auto &ns : it->second)
            addNamespaceVisibility(graph, targetFile, ns, false);

    if (const auto it = importedProgram.imports.publicNamespaceAliasesByFile.find(sourceFile); it != importedProgram.imports.publicNamespaceAliasesByFile.end())
        for (const auto &[alias, targetNs] : it->second)
            addNamespaceAlias(graph, targetFile, alias, targetNs, false);

    if (const auto it = importedProgram.imports.publicSymbolAliasesByFile.find(sourceFile); it != importedProgram.imports.publicSymbolAliasesByFile.end())
        for (const auto &[alias, symbolTarget] : it->second)
            addSymbolAlias(graph, targetFile, alias, symbolTarget, false);
}

}
