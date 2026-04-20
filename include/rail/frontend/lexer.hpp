/*
 * Rail Programming Language
 * Copyright (c) Code-76
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * This file is part of the official Rail Programming Language rolling-release
 * distribution maintained under the rail-lang organization.
 * Repository: https://github.com/rail-lang/rail
 * Website: https://rail-lang.xyz
 */

/*
 * Overview:
 *   Lexer interfaces and tokenization entry points.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Lexer interface guide:
 *   - Exposes the public surface for lexical analysis without leaking implementation details into callers.
 *   - The lexer is intentionally lightweight so the parser and LSP can tokenize quickly and deterministically.
 *   - Prefer preserving ordering guarantees and stable source locations when evolving this interface.
 */

#include <string>
#include <vector>

#include "rail/frontend/token.hpp"

namespace rail::frontend {

// Class: Lexer
// Area: frontend parsing and source loading.
// This class groups behavior that needs to stay coherent across compiler stages and public interfaces.
// Treat it as a boundary object: construction, methods, and internal state together define subsystem structure.
// Extend it carefully so ownership rules and observable behavior remain obvious to both readers and callers.
// Keep the public surface narrow when possible so unrelated compiler areas do not depend on incidental details.
// Review how this class interacts with diagnostics, caches, and source information before altering its layout.
// Readability matters here because this declaration documents architecture as much as it provides behavior.
// If this class sits on a hot path, preserve simple control and data flow so the host compiler can optimize it well.
// Field additions should come with a quick audit of invariants, defaults, and lifetime expectations.
class Lexer {
public:
    Lexer(std::string filePath, std::string source);

    [[nodiscard]] std::vector<Token> tokenize();

private:
    [[nodiscard]] bool atEnd() const noexcept;
    [[nodiscard]] char peek(std::size_t offset = 0) const noexcept;
    [[nodiscard]] char advance() noexcept;
    [[nodiscard]] bool match(char expected) noexcept;

    void skipWhitespaceAndComments();
    [[nodiscard]] Token makeToken(TokenKind kind, std::string lexeme, core::SourceLocation location) const;
    [[nodiscard]] Token lexIdentifierOrKeyword();
    [[nodiscard]] Token lexNumber();
    [[nodiscard]] Token lexString(bool isInterpolated = false);
    [[nodiscard]] Token lexChar();

    std::string filePath_;
    std::string source_;
    std::size_t index_ {0};
    std::size_t line_ {1};
    std::size_t column_ {1};
};

}
