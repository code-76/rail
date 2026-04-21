#pragma once

#include <optional>
#include <string>
#include <vector>

#include "rail/ast/ast.hpp"

namespace rail::sema::imports {

[[nodiscard]] bool isRailCorePath(const std::string &text);
[[nodiscard]] bool namespaceMatchesVisibleModule(const ast::Program &program, const std::string &ns, bool coreOnly);
[[nodiscard]] std::vector<std::string> bareVisibleNamespacesForFile(const ast::Program *program, const std::string &file);
[[nodiscard]] std::optional<std::string> moduleNameForFile(const ast::Program *program, const std::string &file);
[[nodiscard]] std::optional<std::string> namespaceAliasTargetForFile(const ast::Program *program, const std::string &alias, const std::string &file);
[[nodiscard]] std::optional<std::string> symbolAliasTargetForFile(const ast::Program *program, const std::string &alias, const std::string &file);

}
