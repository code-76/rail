#pragma once

#include <optional>
#include <string>
#include <vector>

#include "rail/ast/imports.hpp"
#include "rail/core/source_location.hpp"

namespace rail::frontend::imports {

[[nodiscard]] std::optional<std::vector<ast::UseDirective>> parseUseDirectiveLine(const std::string &scanLine,
                                                                                   const core::SourceLocation &location);

}
