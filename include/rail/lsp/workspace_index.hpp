#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "rail/lsp/document_store.hpp"

namespace rail::lsp
{
    struct WorkspaceModuleEntry
    {
        std::string moduleName;
        std::string filePath;
    };

    struct WorkspaceIndex
    {
        std::vector<WorkspaceModuleEntry> modules;
        std::vector<std::string> namespaces;
        std::unordered_map<std::string, std::string> moduleToFile;
        std::vector<std::string> roots;
        bool dirty{true};
    };

    void rebuildWorkspaceIndex(WorkspaceIndex &index,
                               const std::vector<std::string> &roots,
                               const DocumentStore &documents);
}
