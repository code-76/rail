#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "rail/ast/ast.hpp"
#include "rail/frontend/source_loader.hpp"

namespace rail::frontend::imports {

[[nodiscard]] std::string moduleLeafName(const std::string &moduleName);
void mergeImportGraph(ast::ImportGraph &dest, const ast::ImportGraph &src);
void addNamespaceVisibility(ast::ImportGraph &graph, const std::string &targetFile, const std::string &qualifiedNamespace, bool isPublic);
void addVisibleModule(ast::ImportGraph &graph, const std::string &targetFile, const std::string &qualifiedModule, bool isPublic);
void addNamespaceAlias(ast::ImportGraph &graph, const std::string &targetFile, const std::string &aliasName, const std::string &moduleName, bool isPublic);
void addSymbolAlias(ast::ImportGraph &graph, const std::string &targetFile, const std::string &aliasName, const std::string &target, bool isPublic);
void addVisibleFile(ast::ImportGraph &graph, const std::string &targetFile, const std::string &visibleFile, bool isPublic);
void exportIndexedSymbolsForFile(ast::ImportGraph &graph,
                                 const std::unordered_map<std::string, std::vector<IndexedPublicSymbol>> &indexedPublicSymbolsByModule,
                                 const std::string &targetFile,
                                 const std::string &moduleName,
                                 bool callableOnly,
                                 bool isPublic);
void exportDeclaredSymbolsForFile(ast::ImportGraph &graph,
                                  const std::string &targetFile,
                                  const ast::Program &program,
                                  const std::string &sourceFile,
                                  bool callableOnly,
                                  bool isPublic);
void copyPublicImportSurface(ast::ImportGraph &graph,
                             const std::string &targetFile,
                             const ast::Program &importedProgram,
                             const std::string &sourceFile);

}
