#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace rail::ast {

struct ImportDirective {
    std::string name;
    bool isGlobal{false};
};

struct UseDirective {
    std::string name;
    bool isGlobal{false};
    bool importAll{false};
    bool isPublic{false};
    bool isImplicit{false};
    std::vector<std::string> symbols;
    std::string alias;
};

struct ParsedImportDirectives {
    std::vector<ImportDirective> imports;
    std::vector<UseDirective> uses;
    std::vector<std::string> usingNamespaces;
    std::string moduleName;
    std::string strippedSource;
};

struct ImportGraph {
    std::unordered_map<std::string, std::vector<std::string>> usingNamespacesByFile;
    std::unordered_map<std::string, std::vector<std::string>> visibleModulesByFile;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> namespaceAliasesByFile;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> symbolAliasesByFile;
    std::unordered_map<std::string, std::string> moduleNamesByFile;
    std::unordered_map<std::string, std::vector<std::string>> privateImportVisibleFilesByFile;
    std::unordered_map<std::string, std::vector<std::string>> publicUsingNamespacesByFile;
    std::unordered_map<std::string, std::vector<std::string>> publicVisibleModulesByFile;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> publicNamespaceAliasesByFile;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> publicSymbolAliasesByFile;
    std::unordered_map<std::string, std::vector<std::string>> publicImportVisibleFilesByFile;

    void clear()
    {
        usingNamespacesByFile.clear();
        namespaceAliasesByFile.clear();
        visibleModulesByFile.clear();
        symbolAliasesByFile.clear();
        moduleNamesByFile.clear();
        privateImportVisibleFilesByFile.clear();
        publicUsingNamespacesByFile.clear();
        publicNamespaceAliasesByFile.clear();
        publicVisibleModulesByFile.clear();
        publicSymbolAliasesByFile.clear();
        publicImportVisibleFilesByFile.clear();
    }
};

}
