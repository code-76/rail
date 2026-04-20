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
 *   Import resolution, source discovery, and multi-file program loading for Rail projects.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * Implementation guide:
 *   - This file resolves real files behind imports and builds the dependency closure used by compilation and the editor.
 *   - Caching behavior is documented here because import responsiveness directly shapes perceived compiler and LSP speed.
 *   - Keep path normalization conservative and explicit so project builds remain reproducible across environments.
 */

#include "rail/frontend/source_loader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iterator>
#include <regex>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "rail/core/diagnostic.hpp"
#include "rail/frontend/lexer.hpp"
#include "rail/frontend/parser.hpp"
#include "rail/frontend/imports/directives.hpp"
#include "rail/frontend/imports/graph.hpp"
#include "rail/ast/ast.hpp"
#include "lexer_detail.hpp"

/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::frontend
{

// Source loading is performance-sensitive in both builds and the language server, so the implementation favors explicit caching.
    namespace
    {
        // Function: trim
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::string trim(std::string text)
        {
            auto notSpace = [](unsigned char ch)
            { return !std::isspace(ch); };
            text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
            text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
            return text;
        }

        // Function: splitSymbols
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::vector<std::string> splitSymbols(const std::string &text, const core::SourceLocation &location)
        {
            std::vector<std::string> result;
            std::stringstream input(text);
            std::string item;
            while (std::getline(input, item, ','))
            {
                auto symbol = trim(item);
                if (symbol.empty())
                    core::throwDiagnostic(location, "empty symbol in use list");
                result.push_back(std::move(symbol));
            }
            return result;
        }

        [[nodiscard]] bool isIdentifierStartChar(char ch)
        {
            const auto uch = static_cast<unsigned char>(ch);
            return std::isalpha(uch) || ch == '_';
        }

        [[nodiscard]] bool isIdentifierContinueChar(char ch)
        {
            const auto uch = static_cast<unsigned char>(ch);
            return std::isalnum(uch) || ch == '_';
        }

        [[nodiscard]] bool isIdentifierText(const std::string &text)
        {
            if (text.empty() || !isIdentifierStartChar(text.front()))
                return false;
            for (std::size_t i = 1; i < text.size(); ++i)
            {
                if (!isIdentifierContinueChar(text[i]))
                    return false;
            }
            return true;
        }

        [[nodiscard]] bool isPathQualifiedModuleName(const std::string &name)
        {
            return name.rfind("./", 0) == 0 || name.rfind("../", 0) == 0 || (!name.empty() && name.front() == '/') || name.find('/') != std::string::npos || name.find('\\') != std::string::npos;
        }

        [[nodiscard]] std::string extractDeclaredModuleName(const std::string &source)
        {
            static const std::regex moduleDirective(R"(^\s*module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;\s*$)");
            std::stringstream input(source);
            std::string line;
            while (std::getline(input, line))
            {
                std::smatch match;
                if (std::regex_match(line, match, moduleDirective))
                    return match[1].str();
            }
            return {};
        }

        [[nodiscard]] std::unordered_set<std::string> collectPublicTraitNames(const std::string &source)
        {
            std::unordered_set<std::string> traits;
            static const std::regex traitRegex(R"((^|
)[ 	]*pub\s+trait\s+([A-Za-z_][A-Za-z0-9_]*)(?:<[^{}
]*>)?\s*\{)");
            for (std::sregex_iterator it(source.begin(), source.end(), traitRegex), end; it != end; ++it)
                traits.insert((*it)[2].str());
            return traits;
        }

        [[nodiscard]] bool hasImplicitCoreModuleCandidate(const std::vector<std::filesystem::path> &candidates)
        {
            if (candidates.empty())
                return false;
            const char *home = std::getenv("HOME");
            if (!home || std::string(home).empty())
                return false;

            auto coreRoot = (std::filesystem::path(home) / ".rail" / "core").lexically_normal().string();
            if (!coreRoot.empty() && coreRoot.back() != std::filesystem::path::preferred_separator)
                coreRoot.push_back(std::filesystem::path::preferred_separator);
            const auto exactRoot = (std::filesystem::path(home) / ".rail" / "core").lexically_normal().string();
            for (const auto &candidate : candidates)
            {
                const auto text = candidate.lexically_normal().string();
                if (text == exactRoot || text.rfind(coreRoot, 0) == 0)
                    return true;
            }
            return false;
        }

        [[nodiscard]] bool isImplicitCoreResolvedPath(const std::filesystem::path &candidate)
        {
            if (candidate.empty())
                return false;
            return hasImplicitCoreModuleCandidate(std::vector<std::filesystem::path>{candidate});
        }

        struct ImplicitUseScanData
        {
            std::unordered_set<std::string> namespaceLeaves;
            std::unordered_set<std::string> callLikeSymbols;
            std::unordered_set<std::string> typeContextSymbols;
            std::unordered_set<std::string> localTopLevelDecls;
        };

        [[nodiscard]] std::unordered_set<std::string> extractTopLevelDeclNames(const std::string &source)
        {
            std::unordered_set<std::string> out;
            bool inLineComment = false;
            bool inBlockComment = false;
            bool inString = false;
            char stringQuote = '\0';
            int braceDepth = 0;
            std::vector<std::string> tokens;
            tokens.reserve(6);

            const auto pushToken = [&](const std::string &identifier)
            {
                if (identifier.empty())
                    return;
                tokens.push_back(identifier);
                if (tokens.size() > 6)
                    tokens.erase(tokens.begin());
                if (braceDepth != 0 || tokens.size() < 2)
                    return;

                const auto back = [&](std::size_t offset) -> const std::string &
                {
                    return tokens[tokens.size() - 1 - offset];
                };

                const auto &currentName = back(0);
                const auto &previousKind = back(1);
                if (previousKind == "fn" || previousKind == "struct" || previousKind == "enum" || previousKind == "trait" || previousKind == "type")
                {
                    out.insert(currentName);
                    return;
                }

                if (tokens.size() >= 3)
                {
                    const auto &older = back(2);
                    if ((older == "pub" || older == "extern" || older == "unsafe") &&
                        (previousKind == "fn" || previousKind == "struct" || previousKind == "enum" || previousKind == "trait" || previousKind == "type"))
                    {
                        out.insert(currentName);
                    }
                }
            };

            for (std::size_t i = 0; i < source.size(); ++i)
            {
                const char ch = source[i];
                if (inLineComment)
                {
                    if (ch == '\n')
                        inLineComment = false;
                    continue;
                }
                if (inBlockComment)
                {
                    if (i + 1 < source.size() && ch == '*' && source[i + 1] == '/')
                    {
                        inBlockComment = false;
                        ++i;
                    }
                    continue;
                }
                if (inString)
                {
                    if (ch == '\\')
                    {
                        ++i;
                        continue;
                    }
                    if (ch == stringQuote)
                        inString = false;
                    continue;
                }
                if (i + 1 < source.size() && ch == '/' && source[i + 1] == '/')
                {
                    inLineComment = true;
                    ++i;
                    continue;
                }
                if (i + 1 < source.size() && ch == '/' && source[i + 1] == '*')
                {
                    inBlockComment = true;
                    ++i;
                    continue;
                }
                if (ch == '"' || ch == '\'')
                {
                    inString = true;
                    stringQuote = ch;
                    continue;
                }
                if (ch == '{')
                {
                    ++braceDepth;
                    continue;
                }
                if (ch == '}')
                {
                    if (braceDepth > 0)
                        --braceDepth;
                    continue;
                }
                if (!isIdentifierStartChar(ch))
                    continue;
                std::string identifier;
                identifier.push_back(ch);
                std::size_t j = i + 1;
                while (j < source.size() && isIdentifierContinueChar(source[j]))
                {
                    identifier.push_back(source[j]);
                    ++j;
                }
                pushToken(identifier);
                i = j - 1;
            }

            return out;
        }

        [[nodiscard]] ImplicitUseScanData collectImplicitUseScanData(const std::string &source)
        {
            ImplicitUseScanData out;
            out.localTopLevelDecls = extractTopLevelDeclNames(source);

            const auto skipSpace = [&](std::size_t &index)
            {
                while (index < source.size() && std::isspace(static_cast<unsigned char>(source[index])))
                    ++index;
            };

            const auto skipStringLiteral = [&](std::size_t &index, char quote)
            {
                ++index;
                while (index < source.size())
                {
                    if (source[index] == '\\')
                    {
                        index += std::min<std::size_t>(2, source.size() - index);
                        continue;
                    }
                    if (source[index] == quote)
                    {
                        ++index;
                        break;
                    }
                    ++index;
                }
            };

            const auto captureTypeSpan = [&](std::size_t start)
            {
                std::size_t index = start;
                skipSpace(index);
                int angleDepth = 0;
                int bracketDepth = 0;
                int parenDepth = 0;
                while (index < source.size())
                {
                    const char ch = source[index];
                    if (ch == '/' && index + 1 < source.size())
                    {
                        if (source[index + 1] == '/')
                        {
                            index += 2;
                            while (index < source.size() && source[index] != '\n')
                                ++index;
                            continue;
                        }
                        if (source[index + 1] == '*')
                        {
                            index += 2;
                            while (index + 1 < source.size() && !(source[index] == '*' && source[index + 1] == '/'))
                                ++index;
                            if (index + 1 < source.size())
                                index += 2;
                            continue;
                        }
                    }
                    if (ch == '"' || ch == '\'')
                    {
                        skipStringLiteral(index, ch);
                        continue;
                    }
                    if (isIdentifierStartChar(ch))
                    {
                        const std::size_t identStart = index;
                        ++index;
                        while (index < source.size() && isIdentifierContinueChar(source[index]))
                            ++index;
                        const auto typeName = source.substr(identStart, index - identStart);
                        if (!out.localTopLevelDecls.contains(typeName) &&
                            detail::keywordKind(typeName) == TokenKind::Identifier)
                        {
                            out.typeContextSymbols.insert(typeName);
                        }
                        continue;
                    }

                    if (ch == '<')
                        ++angleDepth;
                    else if (ch == '>')
                    {
                        if (angleDepth > 0)
                            --angleDepth;
                    }
                    else if (ch == '[')
                        ++bracketDepth;
                    else if (ch == ']')
                    {
                        if (bracketDepth > 0)
                            --bracketDepth;
                    }
                    else if (ch == '(')
                        ++parenDepth;
                    else if (ch == ')')
                    {
                        if (parenDepth == 0 && angleDepth == 0 && bracketDepth == 0)
                            break;
                        if (parenDepth > 0)
                            --parenDepth;
                    }
                    else if (angleDepth == 0 && bracketDepth == 0 && parenDepth == 0)
                    {
                        if (ch == ';' || ch == '=' || ch == '{' || ch == ',')
                            break;
                    }
                    ++index;
                }
            };

            std::size_t index = 0;
            while (index < source.size())
            {
                const char ch = source[index];
                if (ch == '/' && index + 1 < source.size())
                {
                    if (source[index + 1] == '/')
                    {
                        index += 2;
                        while (index < source.size() && source[index] != '\n')
                            ++index;
                        continue;
                    }
                    if (source[index + 1] == '*')
                    {
                        index += 2;
                        while (index + 1 < source.size() && !(source[index] == '*' && source[index + 1] == '/'))
                            ++index;
                        if (index + 1 < source.size())
                            index += 2;
                        continue;
                    }
                }
                if (ch == '"' || ch == '\'')
                {
                    skipStringLiteral(index, ch);
                    continue;
                }
                if (ch == ':' && (index + 1 >= source.size() || source[index + 1] != ':'))
                {
                    captureTypeSpan(index + 1);
                    ++index;
                    continue;
                }
                if (ch == '-' && index + 1 < source.size() && source[index + 1] == '>')
                {
                    captureTypeSpan(index + 2);
                    index += 2;
                    continue;
                }
                if (!isIdentifierStartChar(ch))
                {
                    ++index;
                    continue;
                }

                const std::size_t identStart = index;
                ++index;
                while (index < source.size() && isIdentifierContinueChar(source[index]))
                    ++index;
                const std::string identifier = source.substr(identStart, index - identStart);
                if (identifier == "as")
                {
                    captureTypeSpan(index);
                    continue;
                }
                if (detail::keywordKind(identifier) != TokenKind::Identifier)
                    continue;

                std::size_t lookahead = index;
                skipSpace(lookahead);
                if (lookahead + 1 < source.size() && source[lookahead] == ':' && source[lookahead + 1] == ':')
                {
                    if (!out.localTopLevelDecls.contains(identifier))
                        out.namespaceLeaves.insert(identifier);
                    continue;
                }
                if (!out.localTopLevelDecls.contains(identifier) && lookahead < source.size())
                {
                    auto templateCallLookahead = lookahead;
                    const auto advancesToCallParen = [&](std::size_t &cursor) -> bool
                    {
                        if (cursor >= source.size())
                            return false;
                        if (source[cursor] == '(')
                            return true;
                        if (source[cursor] != '<')
                            return false;

                        int depth = 0;
                        while (cursor < source.size())
                        {
                            const char templateChar = source[cursor];
                            if (templateChar == '/' && cursor + 1 < source.size())
                            {
                                if (source[cursor + 1] == '/')
                                {
                                    cursor += 2;
                                    while (cursor < source.size() && source[cursor] != '\n')
                                        ++cursor;
                                    continue;
                                }
                                if (source[cursor + 1] == '*')
                                {
                                    cursor += 2;
                                    while (cursor + 1 < source.size() && !(source[cursor] == '*' && source[cursor + 1] == '/'))
                                        ++cursor;
                                    if (cursor + 1 < source.size())
                                        cursor += 2;
                                    continue;
                                }
                            }
                            if (templateChar == '"' || templateChar == '\'')
                            {
                                skipStringLiteral(cursor, templateChar);
                                continue;
                            }
                            if (templateChar == '<')
                            {
                                ++depth;
                                ++cursor;
                                continue;
                            }
                            if (templateChar == '>')
                            {
                                if (depth > 0)
                                    --depth;
                                ++cursor;
                                if (depth == 0)
                                    break;
                                continue;
                            }
                            ++cursor;
                        }

                        if (depth != 0)
                            return false;
                        skipSpace(cursor);
                        return cursor < source.size() && source[cursor] == '(';
                    };

                    if (advancesToCallParen(templateCallLookahead))
                        out.callLikeSymbols.insert(identifier);
                }
            }

            return out;
        }

        [[nodiscard]] std::vector<IndexedPublicSymbol> extractPublicDeclNames(const std::string &source)
        {
            std::vector<IndexedPublicSymbol> out;
            std::unordered_set<std::string> seen;

            const auto push = [&](std::string name, IndexedPublicSymbol::Kind kind)
            {
                const std::string identity = name + "|" + std::to_string(static_cast<int>(kind));
                if (!name.empty() && seen.insert(identity).second)
                    out.push_back(IndexedPublicSymbol{std::move(name), kind});
            };

            const auto skipTrivia = [&](std::size_t &index)
            {
                while (index < source.size())
                {
                    if (std::isspace(static_cast<unsigned char>(source[index])))
                    {
                        ++index;
                        continue;
                    }
                    if (index + 1 < source.size() && source[index] == '/' && source[index + 1] == '/')
                    {
                        index += 2;
                        while (index < source.size() && source[index] != '\n')
                            ++index;
                        continue;
                    }
                    if (index + 1 < source.size() && source[index] == '/' && source[index + 1] == '*')
                    {
                        index += 2;
                        while (index + 1 < source.size() && !(source[index] == '*' && source[index + 1] == '/'))
                            ++index;
                        if (index + 1 < source.size())
                            index += 2;
                        continue;
                    }
                    break;
                }
            };

            const auto parseIdentifier = [&](std::size_t &index) -> std::string
            {
                if (index >= source.size() || !isIdentifierStartChar(source[index]))
                    return {};
                std::string identifier;
                identifier.push_back(source[index++]);
                while (index < source.size() && isIdentifierContinueChar(source[index]))
                    identifier.push_back(source[index++]);
                return identifier;
            };

            const auto parseQualifiedLeafName = [&](std::size_t &index) -> std::string
            {
                skipTrivia(index);
                std::string leaf = parseIdentifier(index);
                if (leaf.empty())
                    return {};

                while (true)
                {
                    const auto checkpoint = index;
                    skipTrivia(index);
                    if (index + 1 >= source.size() || source[index] != ':' || source[index + 1] != ':')
                    {
                        index = checkpoint;
                        break;
                    }
                    index += 2;
                    skipTrivia(index);
                    std::string segment = parseIdentifier(index);
                    if (segment.empty())
                    {
                        index = checkpoint;
                        break;
                    }
                    leaf = std::move(segment);
                }

                return leaf;
            };

            bool inLineComment = false;
            bool inBlockComment = false;
            bool inString = false;
            char stringQuote = '\0';
            int braceDepth = 0;

            for (std::size_t i = 0; i < source.size(); ++i)
            {
                const char ch = source[i];
                if (inLineComment)
                {
                    if (ch == '\n')
                        inLineComment = false;
                    continue;
                }
                if (inBlockComment)
                {
                    if (i + 1 < source.size() && ch == '*' && source[i + 1] == '/')
                    {
                        inBlockComment = false;
                        ++i;
                    }
                    continue;
                }
                if (inString)
                {
                    if (ch == '\\')
                    {
                        ++i;
                        continue;
                    }
                    if (ch == stringQuote)
                        inString = false;
                    continue;
                }
                if (i + 1 < source.size() && ch == '/' && source[i + 1] == '/')
                {
                    inLineComment = true;
                    ++i;
                    continue;
                }
                if (i + 1 < source.size() && ch == '/' && source[i + 1] == '*')
                {
                    inBlockComment = true;
                    ++i;
                    continue;
                }
                if (ch == '"' || ch == '\'')
                {
                    inString = true;
                    stringQuote = ch;
                    continue;
                }
                if (ch == '{')
                {
                    ++braceDepth;
                    continue;
                }
                if (ch == '}')
                {
                    if (braceDepth > 0)
                        --braceDepth;
                    continue;
                }
                if (braceDepth != 0 || !isIdentifierStartChar(ch))
                    continue;

                std::size_t cursor = i;
                std::string first = parseIdentifier(cursor);
                if (first != "pub")
                {
                    i = cursor - 1;
                    continue;
                }

                skipTrivia(cursor);
                while (true)
                {
                    const auto checkpoint = cursor;
                    std::string modifier = parseIdentifier(cursor);
                    if (modifier == "unsafe")
                    {
                        skipTrivia(cursor);
                        continue;
                    }
                    if (modifier == "extern")
                    {
                        skipTrivia(cursor);
                        if (cursor < source.size() && (source[cursor] == '"' || source[cursor] == '\''))
                        {
                            const char quote = source[cursor++];
                            while (cursor < source.size())
                            {
                                if (source[cursor] == '\\')
                                {
                                    cursor += std::min<std::size_t>(2, source.size() - cursor);
                                    continue;
                                }
                                if (source[cursor] == quote)
                                {
                                    ++cursor;
                                    break;
                                }
                                ++cursor;
                            }
                            skipTrivia(cursor);
                        }
                        continue;
                    }
                    cursor = checkpoint;
                    break;
                }

                std::string kindText = parseIdentifier(cursor);

                if (kindText.empty())
                {
                    i = cursor > 0 ? cursor - 1 : i;
                    continue;
                }

                const bool callable = kindText == "fn";
                const bool typeLike = kindText == "struct" || kindText == "enum" || kindText == "trait" || kindText == "type";
                if (!callable && !typeLike)
                {
                    i = cursor - 1;
                    continue;
                }

                std::string name = parseQualifiedLeafName(cursor);
                if (name.empty())
                {
                    i = cursor > 0 ? cursor - 1 : i;
                    continue;
                }

                push(name, callable ? IndexedPublicSymbol::Kind::Callable : IndexedPublicSymbol::Kind::TypeLike);
                i = cursor > 0 ? cursor - 1 : i;
            }

            return out;
        }

        [[nodiscard]] bool containsIndexedPublicSymbol(const std::vector<IndexedPublicSymbol> &symbols,
                                                         const IndexedPublicSymbol &candidate)
        {
            return std::any_of(symbols.begin(), symbols.end(), [&](const IndexedPublicSymbol &entry)
                               { return entry.name == candidate.name && entry.kind == candidate.kind; });
        }

        void appendUniqueString(std::vector<std::string> &dest, const std::string &value)
        {
            if (value.empty())
                return;
            if (std::find(dest.begin(), dest.end(), value) == dest.end())
                dest.push_back(value);
        }

        void appendImplicitCoreModuleUses(ast::ParsedImportDirectives &parsed,
                                          const std::unordered_map<std::string, std::vector<std::string>> &implicitCoreLeafModules,
                                          const std::unordered_map<std::string, std::vector<std::string>> &implicitCoreCallableModules,
                                          const std::unordered_map<std::string, std::vector<std::string>> &implicitCoreTypeModules)
        {
            const auto scan = collectImplicitUseScanData(parsed.strippedSource);

            std::unordered_set<std::string> explicitUses;
            explicitUses.reserve(parsed.uses.size());
            std::unordered_set<std::string> explicitModuleTargets;
            for (const auto &use : parsed.uses)
            {
                explicitUses.insert(use.name);
                if (use.importAll || use.name.rfind("::") == std::string::npos)
                    explicitModuleTargets.insert(use.name);
            }

            std::unordered_set<std::string> added;
            std::unordered_set<std::string> plannedModuleTargets = explicitModuleTargets;
            std::vector<ast::UseDirective> implicitUses;

            const auto addImplicitUse = [&](const std::string &targetName, bool moduleTarget)
            {
                if (targetName.empty() || targetName == parsed.moduleName)
                    return;
                if (!parsed.moduleName.empty() && targetName.rfind(parsed.moduleName + "::", 0) == 0)
                    return;
                if (explicitUses.contains(targetName) || !added.insert(targetName).second)
                    return;
                ast::UseDirective entry;
                entry.name = targetName;
                entry.isGlobal = true;
                entry.importAll = false;
                entry.isImplicit = true;
                implicitUses.push_back(std::move(entry));
                if (moduleTarget)
                    plannedModuleTargets.insert(targetName);
            };

            const auto addImplicitModuleUsesFromIndex = [&](const auto &index, const auto &symbols)
            {
                for (const auto &symbol : symbols)
                {
                    const auto it = index.find(symbol);
                    if (it == index.end())
                        continue;
                    for (const auto &moduleName : it->second)
                        addImplicitUse(moduleName, true);
                }
            };

            const auto addImplicitSymbolUsesFromIndex = [&](const auto &index, const auto &symbols)
            {
                for (const auto &symbol : symbols)
                {
                    if (core::parseBuiltinType(symbol).kind != core::BuiltinTypeKind::Unknown)
                        continue;
                    const auto it = index.find(symbol);
                    if (it == index.end())
                        continue;
                    for (const auto &moduleName : it->second)
                    {
                        if (plannedModuleTargets.contains(moduleName))
                            continue;
                        addImplicitUse(moduleName + "::" + symbol, false);
                    }
                }
            };

            addImplicitModuleUsesFromIndex(implicitCoreLeafModules, scan.namespaceLeaves);
            addImplicitSymbolUsesFromIndex(implicitCoreTypeModules, scan.namespaceLeaves);
            addImplicitSymbolUsesFromIndex(implicitCoreCallableModules, scan.callLikeSymbols);
            addImplicitSymbolUsesFromIndex(implicitCoreTypeModules, scan.typeContextSymbols);

            parsed.uses.insert(parsed.uses.end(), implicitUses.begin(), implicitUses.end());
        }

        // Implicit core-module discovery is resolved generically from the indexed ~/.rail/core tree.
        // There are intentionally no hardcoded std module names here.

        // Function: blankPreservingLayout
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::string blankPreservingLayout(std::string text)
        {
            for (char &ch : text)
            {
                if (ch == '\n' || ch == '\r' || ch == '\t')
                    continue;
                ch = ' ';
            }
            return text;
        }

        // Function: isPrimitiveImplBaseName
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] bool isPrimitiveImplBaseName(const std::string &rawTypeName)
        {
            const auto genericStart = rawTypeName.find('<');
            const std::string baseName = genericStart == std::string::npos ? rawTypeName : rawTypeName.substr(0, genericStart);
            return baseName == "void" || baseName == "bool" || baseName == "int" || baseName == "short" || baseName == "long" ||
                   baseName == "uint" || baseName == "double" || baseName == "float" || baseName == "char" || baseName == "byte";
        }

        // Function: rewriteBareSelfParameter
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::string rewriteBareSelfParameter(std::string segment, const std::string &typeName)
        {
            const auto openParen = segment.find('(');
            if (openParen == std::string::npos)
                return segment;

            std::size_t depth = 1;
            std::size_t closeParen = openParen + 1;
            while (closeParen < segment.size() && depth > 0)
            {
                if (segment[closeParen] == '(') ++depth;
                else if (segment[closeParen] == ')') --depth;
                ++closeParen;
            }
            if (depth != 0 || closeParen <= openParen + 1)
                return segment;

            const std::string params = segment.substr(openParen + 1, (closeParen - 1) - (openParen + 1));
            static const std::regex bareSelfPattern(R"(^([ 	
]*)(self|this)([ 	
]*)(,|$))");
            std::smatch match;
            if (!std::regex_search(params, match, bareSelfPattern))
                return segment;

            std::string rewrittenParams = params;
            rewrittenParams.replace(static_cast<std::size_t>(match.position(0)),
                                    static_cast<std::size_t>(match.length(0)),
                                    match[1].str() + match[2].str() + ": " + typeName + match[3].str() + match[4].str());
            segment.replace(openParen + 1, (closeParen - 1) - (openParen + 1), rewrittenParams);
            return segment;
        }

        // Function: transformImplBlockContent
        // Area: frontend parsing and source loading.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        // Keep message wording and recovery points intentional when the body below can raise user-facing diagnostics.
        [[nodiscard]] std::string transformImplBlockContent(const std::string &content, const std::string &typeName, const std::string &filePath, std::size_t implStartLine, bool forcePublic = false)
        {
            (void)filePath;
            (void)implStartLine;
            const auto templatePos = typeName.find('<');
            const std::string baseTypeName = templatePos == std::string::npos ? typeName : typeName.substr(0, templatePos);
            const std::string implTemplateSuffix = templatePos == std::string::npos ? std::string{} : typeName.substr(templatePos);

            std::string out;
            std::size_t pos = 0;
            while (pos < content.size())
            {
                const auto fnPos = content.find("fn", pos);
                if (fnPos == std::string::npos)
                {
                    out += content.substr(pos);
                    break;
                }

                const bool standaloneFn =
                    (fnPos == 0 || !(std::isalnum(static_cast<unsigned char>(content[fnPos - 1])) || content[fnPos - 1] == '_')) &&
                    (fnPos + 2 >= content.size() || std::isspace(static_cast<unsigned char>(content[fnPos + 2])));
                if (!standaloneFn)
                {
                    out += content.substr(pos, fnPos - pos + 2);
                    pos = fnPos + 2;
                    continue;
                }

                out += content.substr(pos, fnPos - pos);

                std::size_t nameStart = fnPos + 2;
                while (nameStart < content.size() && std::isspace(static_cast<unsigned char>(content[nameStart])))
                    ++nameStart;
                std::size_t nameEnd = nameStart;
                while (nameEnd < content.size() && (std::isalnum(static_cast<unsigned char>(content[nameEnd])) || content[nameEnd] == '_'))
                    ++nameEnd;
                if (nameEnd == nameStart)
                {
                    out += content.substr(fnPos, 2);
                    pos = fnPos + 2;
                    continue;
                }

                std::size_t headerParen = content.find('(', nameEnd);
                if (headerParen == std::string::npos)
                {
                    out += content.substr(fnPos);
                    break;
                }
                std::size_t depth = 1;
                std::size_t headerParenEnd = headerParen + 1;
                while (headerParenEnd < content.size() && depth > 0)
                {
                    if (content[headerParenEnd] == '(') ++depth;
                    else if (content[headerParenEnd] == ')') --depth;
                    ++headerParenEnd;
                }
                if (depth != 0)
                {
                    out += content.substr(fnPos);
                    break;
                }

                std::size_t bodyOpen = content.find('{', headerParenEnd);
                std::size_t semi = content.find(';', headerParenEnd);
                std::size_t segmentEnd = std::string::npos;
                if (bodyOpen == std::string::npos || (semi != std::string::npos && semi < bodyOpen))
                {
                    segmentEnd = semi == std::string::npos ? content.size() : semi + 1;
                }
                else
                {
                    depth = 1;
                    std::size_t cursor = bodyOpen + 1;
                    while (cursor < content.size() && depth > 0)
                    {
                        if (content[cursor] == '{') ++depth;
                        else if (content[cursor] == '}') --depth;
                        ++cursor;
                    }
                    segmentEnd = cursor;
                }

                std::string segment = content.substr(fnPos, segmentEnd - fnPos);
                segment.replace(0, nameEnd - fnPos, "fn " + baseTypeName + "::" + content.substr(nameStart, nameEnd - nameStart) + implTemplateSuffix);
                if (forcePublic && segment.rfind("fn ", 0) == 0)
                    segment.insert(0, "pub ");
                segment = rewriteBareSelfParameter(std::move(segment), typeName);

                segment = std::regex_replace(segment,
                                             std::regex(R"(\b([A-Za-z_][A-Za-z0-9_]*)\s*\.\s*__fmt_write\s*\(\s*\)\s*;)") ,
                                             typeName + "::print_string($1);\n");
                segment = std::regex_replace(segment,
                                             std::regex(R"(\b([A-Za-z_][A-Za-z0-9_]*)\s*\.\s*__fmt_write_err\s*\(\s*\)\s*;)") ,
                                             typeName + "::error_string($1);\n");

                out += segment;
                pos = segmentEnd;
            }
            return out;
        }

        [[nodiscard]] std::string transformTraitDeclarations(const std::string &source)
        {
            std::string out;
            std::size_t pos = 0;
            while (pos < source.size())
            {
                static const std::regex traitStart(R"((^|\n)([ \t]*)(?:pub\s+)?trait\s+([A-Za-z_][A-Za-z0-9_]*(?:<[^{}\n]*>)?)\s*\{)");
                std::smatch match;
                auto begin = source.cbegin() + static_cast<std::ptrdiff_t>(pos);
                if (!std::regex_search(begin, source.cend(), match, traitStart))
                {
                    out += source.substr(pos);
                    break;
                }

                const std::size_t absStart = pos + static_cast<std::size_t>(match.position(0));
                const std::size_t openBrace = pos + static_cast<std::size_t>(match.position(0) + match.length(0) - 1);
                out += source.substr(pos, absStart - pos);

                std::size_t depth = 1;
                std::size_t cursor = openBrace + 1;
                while (cursor < source.size() && depth > 0)
                {
                    if (source[cursor] == '{') ++depth;
                    else if (source[cursor] == '}') --depth;
                    ++cursor;
                }
                if (depth != 0)
                {
                    out += source.substr(absStart);
                    break;
                }

                out += blankPreservingLayout(source.substr(absStart, cursor - absStart));
                pos = cursor;
            }
            return out;
        }

        [[nodiscard]] std::string transformTraitImplBlocks(const std::string &source, const std::string &filePath)
        {
            const auto publicTraits = collectPublicTraitNames(source);
            std::string out;
            std::size_t pos = 0;
            while (pos < source.size())
            {
                // Allow trait impl targets to use pointer-qualified types such as
                // `char*`, `int*`, `Foo<T>*`, and repeated pointer depth.
                static const std::regex implStart(R"((^|\n)([ \t]*)impl\s+([A-Za-z_][A-Za-z0-9_]*(?:<[^{}\n]*>)?)\s+for\s+([A-Za-z_][A-Za-z0-9_:]*(?:<[^{}\n]*>)?(?:\s*\*)*)\s*\{)");
                std::smatch match;
                auto begin = source.cbegin() + static_cast<std::ptrdiff_t>(pos);
                if (!std::regex_search(begin, source.cend(), match, implStart))
                {
                    out += source.substr(pos);
                    break;
                }

                const std::size_t absStart = pos + static_cast<std::size_t>(match.position(0));
                const std::size_t openBrace = pos + static_cast<std::size_t>(match.position(0) + match.length(0) - 1);
                out += source.substr(pos, absStart - pos);

                std::size_t depth = 1;
                std::size_t cursor = openBrace + 1;
                while (cursor < source.size() && depth > 0)
                {
                    if (source[cursor] == '{') ++depth;
                    else if (source[cursor] == '}') --depth;
                    ++cursor;
                }
                if (depth != 0)
                {
                    out += source.substr(absStart);
                    break;
                }

                const std::string traitName = match[3].str();
                const std::string traitBaseName = [&]() -> std::string
                {
                    const auto genericStart = traitName.find('<');
                    return genericStart == std::string::npos ? traitName : traitName.substr(0, genericStart);
                }();
                const std::string typeName = match[4].str();
                const std::string content = source.substr(openBrace + 1, (cursor - 1) - (openBrace + 1));
                out += blankPreservingLayout(source.substr(absStart, openBrace + 1 - absStart));
                out += transformImplBlockContent(content,
                                                 typeName,
                                                 filePath,
                                                 1 + std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(absStart), '\n'),
                                                 publicTraits.contains(traitBaseName));
                out.push_back(' ');
                pos = cursor;
            }
            return out;
        }

        [[nodiscard]] std::string transformImplBlocks(const std::string &source, const std::string &filePath)
        {
            std::string out;
            std::size_t pos = 0;
            while (pos < source.size())
            {
                // Plain impl blocks also accept pointer-qualified targets so the
                // textual impl rewriter stays consistent with trait impl parsing.
                static const std::regex implStart(R"((^|\n)([ \t]*)impl\s+([A-Za-z_][A-Za-z0-9_:]*(?:<[^{}\n]*>)?(?:\s*\*)*)\s*\{)");
                std::smatch match;
                auto begin = source.cbegin() + static_cast<std::ptrdiff_t>(pos);
                if (!std::regex_search(begin, source.cend(), match, implStart))
                {
                    out += source.substr(pos);
                    break;
                }

                const std::size_t absStart = pos + static_cast<std::size_t>(match.position(0));
                const std::size_t openBrace = pos + static_cast<std::size_t>(match.position(0) + match.length(0) - 1);
                out += source.substr(pos, absStart - pos);

                std::size_t depth = 1;
                std::size_t cursor = openBrace + 1;
                while (cursor < source.size() && depth > 0)
                {
                    if (source[cursor] == '{') ++depth;
                    else if (source[cursor] == '}') --depth;
                    ++cursor;
                }
                if (depth != 0)
                {
                    out += source.substr(absStart);
                    break;
                }

                const std::string typeName = match[3].str();
                if (isPrimitiveImplBaseName(typeName))
                {
                    const auto line = 1 + std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(absStart), '\n');
                    core::throwDiagnostic(core::SourceLocation{filePath, static_cast<std::size_t>(line), 1}, "invalid primitive impl block; primitive implementations must target a trait for " + typeName);
                }
                const std::string content = source.substr(openBrace + 1, (cursor - 1) - (openBrace + 1));
                out += blankPreservingLayout(source.substr(absStart, openBrace + 1 - absStart));
                out += transformImplBlockContent(content, typeName, filePath, 1 + std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(absStart), '\n'));
                out.push_back(' ');
                pos = cursor;
            }
            return out;
        }

        [[nodiscard]] std::string transformStructFieldSyntax(const std::string &source)
        {
            std::string out;
            std::size_t pos = 0;
            while (pos < source.size())
            {
                static const std::regex structStart(R"((^|\n)([ \t]*)(?:pub\s+)?struct\s+[A-Za-z_][A-Za-z0-9_]*(?:<[^\n\{>]*>)?\s*\{)");
                std::smatch match;
                auto begin = source.cbegin() + static_cast<std::ptrdiff_t>(pos);
                if (!std::regex_search(begin, source.cend(), match, structStart))
                {
                    out += source.substr(pos);
                    break;
                }

                const std::size_t absStart = pos + static_cast<std::size_t>(match.position(0));
                const std::size_t openBrace = pos + static_cast<std::size_t>(match.position(0) + match.length(0) - 1);
                out += source.substr(pos, openBrace + 1 - pos);

                std::size_t depth = 1;
                std::size_t cursor = openBrace + 1;
                while (cursor < source.size() && depth > 0)
                {
                    if (source[cursor] == '{') ++depth;
                    else if (source[cursor] == '}') --depth;
                    ++cursor;
                }
                if (depth != 0)
                {
                    out += source.substr(openBrace + 1);
                    break;
                }

                const std::string content = source.substr(openBrace + 1, (cursor - 1) - (openBrace + 1));
                std::stringstream input(content);
                std::string line;
                while (std::getline(input, line))
                {
                    const std::string trimmed = trim(line);
                    if (!trimmed.empty())
                    {
                        const bool alreadyQualified = trimmed.rfind("let ", 0) == 0 || trimmed.rfind("const ", 0) == 0 || trimmed.rfind("pub let ", 0) == 0 || trimmed.rfind("pub const ", 0) == 0 || trimmed.rfind("fn ", 0) == 0 || trimmed.rfind("pub fn ", 0) == 0 || trimmed.rfind("#[", 0) == 0;
                        if (!alreadyQualified)
                        {
                            static const std::regex bareField(R"(^([ \t]*)(pub\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*:\s*([^;]+);\s*$)");
                            std::smatch fieldMatch;
                            if (std::regex_match(line, fieldMatch, bareField))
                                line = fieldMatch[1].str() + fieldMatch[2].str() + "let " + fieldMatch[3].str() + ": " + fieldMatch[4].str() + ";";
                        }
                    }
                    out += line;
                    out.push_back('\n');
                }
                out += "}";
                pos = cursor;
            }
            return out;
        }

        [[nodiscard]] std::string transformIntrinsicDeclarations(const std::string &source)
        {
            std::string out = source;
            // Keep rail.system.syscall3 as a declaration-only intrinsic and
            // lower it directly in LLVM codegen. Rewriting it into a synthetic
            // Rail function body routes the call through the generic asm
            // statement pipeline, which is too indirect for a low-level syscall
            // primitive and can freeze runtime entropy sources that depend on
            // exact register constraints and side-effect modeling.

            static const std::regex llvmMallocDecl(
                R"(\#\[intrinsic\("rail\.llvm\.malloc"\)\]\s*(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(([^)]*)\)\s*:\s*([^;]+);)"
            );
            out = std::regex_replace(
                out,
                llvmMallocDecl,
                R"($1extern "C" fn $2($3): $4;)"
            );

            static const std::regex llvmFreeDecl(
                R"(\#\[intrinsic\("rail\.llvm\.free"\)\]\s*(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(([^)]*)\)\s*:\s*([^;]+);)"
            );
            out = std::regex_replace(
                out,
                llvmFreeDecl,
                R"($1extern "C" fn $2($3): $4;)"
            );

            static const std::regex llvmMemcpyDecl(
                R"RAIL(\#\[intrinsic\("(?:rail\.llvm\.memcpy|llvm\.memcpy\.p0\.p0\.i(?:32|64))"\)\]\s*(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(([^)]*)\)\s*:\s*([^;]+);)RAIL"
            );
            out = std::regex_replace(
                out,
                llvmMemcpyDecl,
                R"($1extern "C" fn $2($3): $4;)"
            );

            static const std::regex nativeStrlenDecl(
                R"(\#\[intrinsic\("rail\.types\.nvstrlen"\)\]\s*(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*char\*\s*\)\s*:\s*int\s*;)"
            );
            out = std::regex_replace(
                out,
                nativeStrlenDecl,
                R"($1extern "C" fn $2($3: char*): int;)"
            );

            static const std::regex nativeStrptrDecl(
                R"(\#\[intrinsic\("rail\.types\.nvstrptr"\)\]\s*(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*:\s*char\*\s*\)\s*:\s*char\*\s*;)"
            );
            out = std::regex_replace(
                out,
                nativeStrptrDecl,
                R"($1fn $2($3: char*): char* { return $3; })"
            );

            return out;
        }

        [[nodiscard]] std::string normalizeModernBuiltinSyntax(const std::string &source)
        {
            return source;
        }

        [[nodiscard]] ast::ParsedImportDirectives parseDirectives(const std::string &source, const std::string &filePath)
        {
            static const std::regex importDirective(R"rail(^\s*@import\s*\(\s*"([^"]+)"\s*\)\s*(?:[A-Za-z_][A-Za-z0-9_]*)?\s*$)rail");
            static const std::regex fromDirective(R"rail(^\s*@from\s*\(\s*"([^"]+)"\s*\)\s*\{\s*([^}]*)\s*\}\s*$)rail");
            static const std::regex moduleDirective(R"(^\s*module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;\s*$)");
            static const std::regex usingNamespace(R"(^\s*using\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;\s*$)");

            ast::ParsedImportDirectives parsed;
            std::stringstream input(source);
            std::string line;
            bool inBlockComment = false;
            std::size_t lineNumber = 0;

            while (std::getline(input, line))
            {
                ++lineNumber;
                std::string scanLine;
                scanLine.reserve(line.size());

                for (std::size_t i = 0; i < line.size();)
                {
                    if (inBlockComment)
                    {
                        if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '/')
                        {
                            inBlockComment = false;
                            i += 2;
                        }
                        else
                        {
                            ++i;
                        }
                        continue;
                    }

                    if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '*')
                    {
                        inBlockComment = true;
                        i += 2;
                        continue;
                    }

                    if (i + 1 < line.size() && line[i] == '/' && line[i + 1] == '/')
                        break;

                    scanLine.push_back(line[i]);
                    ++i;
                }

                std::smatch match;
                const auto location = core::SourceLocation{filePath, static_cast<std::size_t>(lineNumber), 1};
                const auto trimmed = trim(scanLine);
                if (trimmed.rfind("@import", 0) == 0 || trimmed.rfind("@from", 0) == 0)
                    core::throwDiagnostic(location, "invalid import directive syntax");
                if (trimmed.rfind("@builtin", 0) == 0)
                    core::throwDiagnostic(location, "invalid builtin directive syntax");

                if (std::regex_match(scanLine, match, importDirective))
                {
                    const auto importName = match[1].str();
                    const bool isLocal = importName.rfind("./", 0) == 0 || importName.rfind("../", 0) == 0 || (!importName.empty() && importName[0] == '/');
                    parsed.imports.push_back({importName, !isLocal});
                    parsed.strippedSource.push_back('\n');
                    continue;
                }

                if (std::regex_match(scanLine, match, fromDirective))
                {
                    ast::UseDirective entry;
                    entry.name = match[1].str();
                    entry.isGlobal = true;
                    const auto selectors = trim(match[2].str());
                    entry.importAll = selectors == "*";
                    if (!entry.importAll)
                        entry.symbols = splitSymbols(selectors, location);
                    parsed.uses.push_back(std::move(entry));
                    parsed.strippedSource.push_back('\n');
                    continue;
                }

                if (std::regex_match(scanLine, match, moduleDirective))
                {
                    parsed.moduleName = match[1].str();
                    parsed.strippedSource.push_back('\n');
                    continue;
                }
                if (const auto useEntries = imports::parseUseDirectiveLine(scanLine, location); useEntries.has_value())
                {
                    for (const auto &useEntry : *useEntries)
                    {
                        if (isPathQualifiedModuleName(useEntry.name))
                            core::throwDiagnostic(location, "'use' resolves modules, not filesystem paths");
                        parsed.uses.push_back(useEntry);
                    }
                    parsed.strippedSource.push_back('\n');
                    continue;
                }

                if (std::regex_match(scanLine, match, usingNamespace))
                {
                    parsed.usingNamespaces.push_back(match[1].str());
                    parsed.strippedSource.push_back('\n');
                    continue;
                }

                parsed.strippedSource += line;
                parsed.strippedSource.push_back('\n');
            }

            parsed.strippedSource = transformStructFieldSyntax(parsed.strippedSource);
            parsed.strippedSource = transformTraitDeclarations(parsed.strippedSource);
            parsed.strippedSource = transformTraitImplBlocks(parsed.strippedSource, filePath);
            parsed.strippedSource = transformImplBlocks(parsed.strippedSource, filePath);
            parsed.strippedSource = transformIntrinsicDeclarations(parsed.strippedSource);
            parsed.strippedSource = normalizeModernBuiltinSyntax(parsed.strippedSource);
            return parsed;
        }

        void applyModuleQualifier(ast::Decl &decl, const std::string &moduleName)
        {
            if (moduleName.empty())
                return;
            auto qualifyFunctionLike = [&](std::string &name)
            {
                if (name.empty() || name == "main")
                    return;
                if (name.rfind(moduleName + "::", 0) == 0)
                    return;
                name = moduleName + "::" + name;
            };
            auto qualifyTypeLike = [&](std::string &name)
            {
                if (name.empty() || name.find("::") != std::string::npos)
                    return;
                name = moduleName + "::" + name;
            };

            if (auto *fn = dynamic_cast<ast::FunctionDecl *>(&decl))
            {
                qualifyFunctionLike(fn->name);
                return;
            }
            if (auto *ext = dynamic_cast<ast::ExternDecl *>(&decl))
            {
                qualifyFunctionLike(ext->name);
                return;
            }
            if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(&decl))
            {
                qualifyFunctionLike(global->name);
                return;
            }
            if (auto *klass = dynamic_cast<ast::ClassDecl *>(&decl))
            {
                qualifyTypeLike(klass->name);
                return;
            }
            if (auto *templ = dynamic_cast<ast::TypeTemplateDecl *>(&decl))
            {
                qualifyTypeLike(templ->name);
                return;
            }
            if (auto *enm = dynamic_cast<ast::EnumDecl *>(&decl))
            {
                qualifyTypeLike(enm->name);
                return;
            }
            if (auto *alias = dynamic_cast<ast::TypeAliasDecl *>(&decl))
                qualifyTypeLike(alias->name);
        }

        [[nodiscard]] std::string declName(const ast::Decl &decl)
        {
            if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
            {
                return fn->name;
            }
            if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
            {
                return ext->name;
            }
            if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
            {
                return global->name;
            }
            if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
            {
                return klass->name;
            }
            if (const auto *en = dynamic_cast<const ast::EnumDecl *>(&decl))
            {
                return en->name;
            }
            if (const auto *typeAlias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
            {
                return typeAlias->name;
            }
            if (const auto *templ = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
            {
                return templ->name;
            }
            return {};
        }


        void privatizeImportedDependency(ast::Decl &decl)
        {
            (void)decl;
        }

        [[nodiscard]] bool isImportSelectableDeclaration(const ast::Decl &decl)
        {
            if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
                return !fn->isPrivate;
            if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
                return !ext->isPrivate;
            if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
                return !global->isPrivate;
            if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
                return !klass->isPrivate;
            if (const auto *enm = dynamic_cast<const ast::EnumDecl *>(&decl))
                return !enm->isPrivate;
            if (const auto *typeAlias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
                return !typeAlias->isPrivate;
            if (const auto *templ = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
                return !templ->isPrivate;
            return true;
        }
    } // namespace

    [[nodiscard]] bool sameDeclarationIdentity(const ast::Decl &lhs, const ast::Decl &rhs)
    {
        const auto lhsName = declName(lhs);
        const auto rhsName = declName(rhs);

        if (lhsName.empty() || rhsName.empty())
            return false;
        if (lhsName != rhsName || lhs.location.file != rhs.location.file || typeid(lhs) != typeid(rhs))
            return false;

        const auto declarationOverloadKey = [](const std::string &name, const std::vector<ast::Parameter> &parameters)
        {
            std::string out = name;
            out += "(";
            for (std::size_t i = 0; i < parameters.size(); ++i)
            {
                if (i != 0)
                    out += ",";
                if (parameters[i].isVariadic)
                    out += "...";
                else
                    out += core::toString(parameters[i].type);
            }
            out += ")";
            return out;
        };

        if (const auto *lhsFn = dynamic_cast<const ast::FunctionDecl *>(&lhs))
        {
            const auto *rhsFn = dynamic_cast<const ast::FunctionDecl *>(&rhs);
            if (rhsFn == nullptr)
                return false;
            return declarationOverloadKey(lhsFn->name, lhsFn->parameters) ==
                   declarationOverloadKey(rhsFn->name, rhsFn->parameters);
        }
        if (const auto *lhsExtern = dynamic_cast<const ast::ExternDecl *>(&lhs))
        {
            const auto *rhsExtern = dynamic_cast<const ast::ExternDecl *>(&rhs);
            if (rhsExtern == nullptr)
                return false;
            return declarationOverloadKey(lhsExtern->name, lhsExtern->parameters) ==
                   declarationOverloadKey(rhsExtern->name, rhsExtern->parameters);
        }

        return true;
    }

    void setDeclarationPrivacy(ast::Decl &decl, bool isPrivate)
    {
        if (auto *fn = dynamic_cast<ast::FunctionDecl *>(&decl))
        {
            fn->isPrivate = isPrivate;
            return;
        }
        if (auto *ext = dynamic_cast<ast::ExternDecl *>(&decl))
        {
            ext->isPrivate = isPrivate;
            return;
        }
        if (auto *global = dynamic_cast<ast::GlobalVarDecl *>(&decl))
        {
            global->isPrivate = isPrivate;
            return;
        }
        if (auto *klass = dynamic_cast<ast::ClassDecl *>(&decl))
        {
            klass->isPrivate = isPrivate;
            return;
        }
        if (auto *enm = dynamic_cast<ast::EnumDecl *>(&decl))
        {
            enm->isPrivate = isPrivate;
            return;
        }
        if (auto *alias = dynamic_cast<ast::TypeAliasDecl *>(&decl))
        {
            alias->isPrivate = isPrivate;
            return;
        }
        if (auto *templ = dynamic_cast<ast::TypeTemplateDecl *>(&decl))
        {
            templ->isPrivate = isPrivate;
        }
    }

    [[nodiscard]] bool isDeclarationPrivate(const ast::Decl &decl)
    {
        if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
            return fn->isPrivate;
        if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
            return ext->isPrivate;
        if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
            return global->isPrivate;
        if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
            return klass->isPrivate;
        if (const auto *enm = dynamic_cast<const ast::EnumDecl *>(&decl))
            return enm->isPrivate;
        if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
            return alias->isPrivate;
        if (const auto *templ = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
            return templ->isPrivate;
        return false;
    }

    [[nodiscard]] std::string declarationIdentityKey(const ast::Decl &decl)
    {
        const auto name = declName(decl);
        if (name.empty())
            return {};

        std::string key;
        key.reserve(name.size() + decl.location.file.size() + 32);
        key += decl.location.file;
        key += '|';
        key += typeid(decl).name();
        key += '|';
        key += name;

        const auto appendParameters = [&](const std::vector<ast::Parameter> &parameters)
        {
            key += '(';
            for (std::size_t i = 0; i < parameters.size(); ++i)
            {
                if (i != 0)
                    key += ',';
                if (parameters[i].isVariadic)
                    key += "...";
                else
                    key += core::toString(parameters[i].type);
            }
            key += ')';
        };

        if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
            appendParameters(fn->parameters);
        else if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
            appendParameters(ext->parameters);
        return key;
    }

    void mergeDeclaration(ast::Program &program,
                          std::unordered_map<std::string, std::size_t> &declarationIndex,
                          std::unique_ptr<ast::Decl> candidate)
    {
        if (!candidate)
            return;

        const auto identity = declarationIdentityKey(*candidate);
        if (!identity.empty())
        {
            if (const auto it = declarationIndex.find(identity); it != declarationIndex.end())
            {
                auto &existing = program.declarations[it->second];
                if (existing && isDeclarationPrivate(*existing) && !isDeclarationPrivate(*candidate))
                    setDeclarationPrivacy(*existing, false);
                return;
            }
            declarationIndex.emplace(identity, program.declarations.size());
        }

        program.declarations.push_back(std::move(candidate));
    }


    [[nodiscard]] core::TypeRef cloneTypeRef(const core::TypeRef &type)
    {
        core::TypeRef out = type;
        if (type.elementType)
            out.elementType = std::make_shared<core::TypeRef>(cloneTypeRef(*type.elementType));
        if (type.keyType)
            out.keyType = std::make_shared<core::TypeRef>(cloneTypeRef(*type.keyType));
        if (type.valueType)
            out.valueType = std::make_shared<core::TypeRef>(cloneTypeRef(*type.valueType));
        out.genericArguments.clear();
        out.genericArguments.reserve(type.genericArguments.size());
        for (const auto &arg : type.genericArguments)
            out.genericArguments.push_back(cloneTypeRef(arg));
        return out;
    }

    [[nodiscard]] std::unique_ptr<ast::Expr> cloneExpr(const ast::Expr &expr);
    [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmt(const ast::Stmt &stmt);
    [[nodiscard]] std::unique_ptr<ast::Decl> cloneDecl(const ast::Decl &decl);

    [[nodiscard]] ast::Parameter cloneParameter(const ast::Parameter &parameter)
    {
        ast::Parameter out = parameter;
        out.type = cloneTypeRef(parameter.type);
        return out;
    }

    [[nodiscard]] ast::FieldDecl cloneField(const ast::FieldDecl &field)
    {
        ast::FieldDecl out = field;
        out.type = cloneTypeRef(field.type);
        if (field.initializer != nullptr)
            out.initializer = cloneExpr(*field.initializer).release();
        return out;
    }

    [[nodiscard]] ast::MemberFunctionDecl cloneMemberFunction(const ast::MemberFunctionDecl &method)
    {
        ast::MemberFunctionDecl out;
        out.name = method.name;
        out.returnType = cloneTypeRef(method.returnType);
        out.returnsSelf = method.returnsSelf;
        out.isStatic = method.isStatic;
        out.isPrivate = method.isPrivate;
        out.isExtern = method.isExtern;
        out.abi = method.abi;
        out.location = method.location;
        out.annotations = method.annotations;
        out.parameters.reserve(method.parameters.size());
        for (const auto &parameter : method.parameters)
            out.parameters.push_back(cloneParameter(parameter));
        if (method.body)
            out.body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*method.body).release()));
        return out;
    }

    [[nodiscard]] std::unique_ptr<ast::Expr> cloneExpr(const ast::Expr &expr)
    {
        if (const auto *integer = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr))
            return std::make_unique<ast::IntegerLiteralExpr>(*integer);
        if (const auto *dbl = dynamic_cast<const ast::DoubleLiteralExpr *>(&expr))
            return std::make_unique<ast::DoubleLiteralExpr>(*dbl);
        if (const auto *boolean = dynamic_cast<const ast::BoolLiteralExpr *>(&expr))
            return std::make_unique<ast::BoolLiteralExpr>(*boolean);
        if (const auto *stringLiteral = dynamic_cast<const ast::StringLiteralExpr *>(&expr))
            return std::make_unique<ast::StringLiteralExpr>(*stringLiteral);
        if (const auto *interpolated = dynamic_cast<const ast::InterpolatedStringExpr *>(&expr))
        {
            auto out = std::make_unique<ast::InterpolatedStringExpr>();
            out->location = interpolated->location;
            out->inferredType = cloneTypeRef(interpolated->inferredType);
            out->textSegments = interpolated->textSegments;
            for (const auto &item : interpolated->expressions)
                out->expressions.push_back(cloneExpr(*item));
            return out;
        }
        if (const auto *character = dynamic_cast<const ast::CharLiteralExpr *>(&expr))
            return std::make_unique<ast::CharLiteralExpr>(*character);
        if (const auto *nullLiteral = dynamic_cast<const ast::NullLiteralExpr *>(&expr))
            return std::make_unique<ast::NullLiteralExpr>(*nullLiteral);
        if (const auto *cast = dynamic_cast<const ast::CastExpr *>(&expr))
        {
            auto out = std::make_unique<ast::CastExpr>();
            out->location = cast->location;
            out->inferredType = cloneTypeRef(cast->inferredType);
            out->targetType = cloneTypeRef(cast->targetType);
            out->operand = cloneExpr(*cast->operand);
            return out;
        }
        if (const auto *array = dynamic_cast<const ast::ArrayLiteralExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArrayLiteralExpr>();
            out->location = array->location;
            out->inferredType = cloneTypeRef(array->inferredType);
            for (const auto &element : array->elements)
                out->elements.push_back(cloneExpr(*element));
            return out;
        }
        if (const auto *entry = dynamic_cast<const ast::MapEntryLiteralExpr *>(&expr))
        {
            auto out = std::make_unique<ast::MapEntryLiteralExpr>();
            out->location = entry->location;
            out->inferredType = cloneTypeRef(entry->inferredType);
            out->key = cloneExpr(*entry->key);
            if (entry->value)
                out->value = cloneExpr(*entry->value);
            return out;
        }
        if (const auto *map = dynamic_cast<const ast::MapLiteralExpr *>(&expr))
        {
            auto out = std::make_unique<ast::MapLiteralExpr>();
            out->location = map->location;
            out->inferredType = cloneTypeRef(map->inferredType);
            for (const auto &entry : map->entries)
                out->entries.push_back(std::unique_ptr<ast::MapEntryLiteralExpr>(static_cast<ast::MapEntryLiteralExpr *>(cloneExpr(*entry).release())));
            return out;
        }
        if (const auto *variable = dynamic_cast<const ast::VariableExpr *>(&expr))
            return std::make_unique<ast::VariableExpr>(*variable);
        if (const auto *paren = dynamic_cast<const ast::ParenExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ParenExpr>();
            out->location = paren->location;
            out->inferredType = cloneTypeRef(paren->inferredType);
            out->preferVariadicCount = paren->preferVariadicCount;
            out->operand = cloneExpr(*paren->operand);
            return out;
        }
        if (const auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr))
        {
            auto out = std::make_unique<ast::UnaryExpr>();
            out->location = unary->location;
            out->inferredType = cloneTypeRef(unary->inferredType);
            out->op = unary->op;
            out->operand = cloneExpr(*unary->operand);
            return out;
        }
        if (const auto *binary = dynamic_cast<const ast::BinaryExpr *>(&expr))
        {
            auto out = std::make_unique<ast::BinaryExpr>();
            out->location = binary->location;
            out->inferredType = cloneTypeRef(binary->inferredType);
            out->op = binary->op;
            out->left = cloneExpr(*binary->left);
            out->right = cloneExpr(*binary->right);
            return out;
        }
        if (const auto *ternary = dynamic_cast<const ast::TernaryExpr *>(&expr))
        {
            auto out = std::make_unique<ast::TernaryExpr>();
            out->location = ternary->location;
            out->inferredType = cloneTypeRef(ternary->inferredType);
            out->condition = cloneExpr(*ternary->condition);
            out->thenExpr = cloneExpr(*ternary->thenExpr);
            out->elseExpr = cloneExpr(*ternary->elseExpr);
            return out;
        }
        if (const auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr))
        {
            auto out = std::make_unique<ast::IfExpr>();
            out->location = ifExpr->location;
            out->inferredType = cloneTypeRef(ifExpr->inferredType);
            out->condition = cloneExpr(*ifExpr->condition);
            out->thenExpr = cloneExpr(*ifExpr->thenExpr);
            if (ifExpr->elseExpr)
                out->elseExpr = cloneExpr(*ifExpr->elseExpr);
            return out;
        }
        if (const auto *call = dynamic_cast<const ast::CallExpr *>(&expr))
        {
            auto out = std::make_unique<ast::CallExpr>();
            out->location = call->location;
            out->inferredType = cloneTypeRef(call->inferredType);
            out->callee = call->callee;
            out->templateArguments.reserve(call->templateArguments.size());
            for (const auto &arg : call->templateArguments)
                out->templateArguments.push_back(cloneTypeRef(arg));
            for (const auto &arg : call->arguments)
                out->arguments.push_back(cloneExpr(*arg));
            return out;
        }
        if (const auto *index = dynamic_cast<const ast::IndexExpr *>(&expr))
        {
            auto out = std::make_unique<ast::IndexExpr>();
            out->location = index->location;
            out->inferredType = cloneTypeRef(index->inferredType);
            out->object = cloneExpr(*index->object);
            out->index = cloneExpr(*index->index);
            return out;
        }
        if (const auto *sizeExpr = dynamic_cast<const ast::SizeExpr *>(&expr))
        {
            auto out = std::make_unique<ast::SizeExpr>();
            out->location = sizeExpr->location;
            out->inferredType = cloneTypeRef(sizeExpr->inferredType);
            out->object = cloneExpr(*sizeExpr->object);
            return out;
        }
        if (const auto *push = dynamic_cast<const ast::ArrayPushExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArrayPushExpr>();
            out->location = push->location;
            out->inferredType = cloneTypeRef(push->inferredType);
            out->array = cloneExpr(*push->array);
            out->value = cloneExpr(*push->value);
            if (push->index)
                out->index = cloneExpr(*push->index);
            return out;
        }
        if (const auto *insert = dynamic_cast<const ast::ArrayInsertExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArrayInsertExpr>();
            out->location = insert->location;
            out->inferredType = cloneTypeRef(insert->inferredType);
            out->array = cloneExpr(*insert->array);
            out->index = cloneExpr(*insert->index);
            out->value = cloneExpr(*insert->value);
            return out;
        }
        if (const auto *setExpr = dynamic_cast<const ast::ArraySetExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArraySetExpr>();
            out->location = setExpr->location;
            out->inferredType = cloneTypeRef(setExpr->inferredType);
            out->array = cloneExpr(*setExpr->array);
            out->index = cloneExpr(*setExpr->index);
            out->value = cloneExpr(*setExpr->value);
            return out;
        }
        if (const auto *remove = dynamic_cast<const ast::ArrayRemoveExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArrayRemoveExpr>();
            out->location = remove->location;
            out->inferredType = cloneTypeRef(remove->inferredType);
            out->array = cloneExpr(*remove->array);
            out->index = cloneExpr(*remove->index);
            return out;
        }
        if (const auto *pop = dynamic_cast<const ast::ArrayPopExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ArrayPopExpr>();
            out->location = pop->location;
            out->inferredType = cloneTypeRef(pop->inferredType);
            out->array = cloneExpr(*pop->array);
            return out;
        }
        if (const auto *variadicIndex = dynamic_cast<const ast::VariadicIndexExpr *>(&expr))
        {
            auto out = std::make_unique<ast::VariadicIndexExpr>(variadicIndex->name, cloneExpr(*variadicIndex->index));
            out->location = variadicIndex->location;
            out->inferredType = cloneTypeRef(variadicIndex->inferredType);
            return out;
        }
        if (const auto *variadicSize = dynamic_cast<const ast::VariadicSizeExpr *>(&expr))
        {
            auto out = std::make_unique<ast::VariadicSizeExpr>(variadicSize->name);
            out->location = variadicSize->location;
            out->inferredType = cloneTypeRef(variadicSize->inferredType);
            return out;
        }
        if (const auto *variadicForward = dynamic_cast<const ast::VariadicForwardExpr *>(&expr))
        {
            auto out = std::make_unique<ast::VariadicForwardExpr>(variadicForward->name);
            out->location = variadicForward->location;
            out->inferredType = cloneTypeRef(variadicForward->inferredType);
            return out;
        }
        if (const auto *member = dynamic_cast<const ast::MemberExpr *>(&expr))
        {
            auto out = std::make_unique<ast::MemberExpr>();
            out->location = member->location;
            out->inferredType = cloneTypeRef(member->inferredType);
            out->member = member->member;
            out->object = cloneExpr(*member->object);
            return out;
        }
        if (const auto *method = dynamic_cast<const ast::MethodCallExpr *>(&expr))
        {
            auto out = std::make_unique<ast::MethodCallExpr>();
            out->location = method->location;
            out->inferredType = cloneTypeRef(method->inferredType);
            out->method = method->method;
            out->resolvedOverloadKey = method->resolvedOverloadKey;
            out->returnsSelf = method->returnsSelf;
            out->object = cloneExpr(*method->object);
            for (const auto &arg : method->arguments)
                out->arguments.push_back(cloneExpr(*arg));
            return out;
        }
        if (const auto *builtin = dynamic_cast<const ast::BuiltinDataExpr *>(&expr))
        {
            auto out = std::make_unique<ast::BuiltinDataExpr>();
            out->location = builtin->location;
            out->inferredType = cloneTypeRef(builtin->inferredType);
            out->name = builtin->name;
            if (builtin->typeArgument)
                out->typeArgument = cloneTypeRef(*builtin->typeArgument);
            for (const auto &arg : builtin->arguments)
                out->arguments.push_back(cloneExpr(*arg));
            return out;
        }
        if (const auto *ctor = dynamic_cast<const ast::ConstructorCallExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ConstructorCallExpr>();
            out->location = ctor->location;
            out->inferredType = cloneTypeRef(ctor->inferredType);
            out->targetType = cloneTypeRef(ctor->targetType);
            out->initializerMethod = ctor->initializerMethod;
            for (const auto &arg : ctor->arguments)
                out->arguments.push_back(cloneExpr(*arg));
            return out;
        }
        if (const auto *objectInit = dynamic_cast<const ast::ObjectInitExpr *>(&expr))
        {
            auto out = std::make_unique<ast::ObjectInitExpr>();
            out->location = objectInit->location;
            out->inferredType = cloneTypeRef(objectInit->inferredType);
            out->targetType = cloneTypeRef(objectInit->targetType);
            out->fieldNames = objectInit->fieldNames;
            for (const auto &value : objectInit->fieldValues)
                out->fieldValues.push_back(cloneExpr(*value));
            return out;
        }
        if (const auto *aggregate = dynamic_cast<const ast::AggregateMemberInitExpr *>(&expr))
        {
            auto out = std::make_unique<ast::AggregateMemberInitExpr>();
            out->location = aggregate->location;
            out->inferredType = cloneTypeRef(aggregate->inferredType);
            out->targetType = cloneTypeRef(aggregate->targetType);
            out->member = aggregate->member;
            out->object = cloneExpr(*aggregate->object);
            out->value = cloneExpr(*aggregate->value);
            return out;
        }
        core::throwDiagnostic(expr.location, "unsupported source-loader expression clone");
    }

    [[nodiscard]] std::unique_ptr<ast::Stmt> cloneStmt(const ast::Stmt &stmt)
    {
        if (const auto *variable = dynamic_cast<const ast::VariableDeclStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::VariableDeclStmt>();
            out->location = variable->location;
            out->isMutable = variable->isMutable;
            out->hasExplicitType = variable->hasExplicitType;
            out->name = variable->name;
            out->type = cloneTypeRef(variable->type);
            out->annotations = variable->annotations;
            if (variable->initializer)
                out->initializer = cloneExpr(*variable->initializer);
            return out;
        }
        if (const auto *group = dynamic_cast<const ast::DeclGroupStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::DeclGroupStmt>();
            out->location = group->location;
            for (const auto &item : group->statements)
                out->statements.push_back(cloneStmt(*item));
            return out;
        }
        if (const auto *localFunction = dynamic_cast<const ast::LocalFunctionDeclStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::LocalFunctionDeclStmt>();
            out->location = localFunction->location;
            out->name = localFunction->name;
            out->annotations = localFunction->annotations;
            out->returnType = cloneTypeRef(localFunction->returnType);
            out->loweredName = localFunction->loweredName;
            out->captures = localFunction->captures;
            out->parameters.reserve(localFunction->parameters.size());
            for (const auto &parameter : localFunction->parameters)
                out->parameters.push_back(cloneParameter(parameter));
            if (localFunction->body)
                out->body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*localFunction->body).release()));
            return out;
        }
        if (const auto *localType = dynamic_cast<const ast::LocalTypeDeclStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::LocalTypeDeclStmt>();
            out->location = localType->location;
            out->loweredName = localType->loweredName;
            if (localType->decl)
                out->decl = cloneDecl(*localType->decl);
            return out;
        }
        if (const auto *assignment = dynamic_cast<const ast::AssignmentStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::AssignmentStmt>();
            out->location = assignment->location;
            out->name = assignment->name;
            out->value = cloneExpr(*assignment->value);
            return out;
        }
        if (const auto *deref = dynamic_cast<const ast::DerefAssignmentStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::DerefAssignmentStmt>();
            out->location = deref->location;
            out->pointer = cloneExpr(*deref->pointer);
            out->value = cloneExpr(*deref->value);
            return out;
        }
        if (const auto *ret = dynamic_cast<const ast::ReturnStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::ReturnStmt>();
            out->location = ret->location;
            if (ret->value)
                out->value = cloneExpr(*ret->value);
            return out;
        }
        if (const auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::ExprStmt>();
            out->location = exprStmt->location;
            out->expr = cloneExpr(*exprStmt->expr);
            return out;
        }
        if (dynamic_cast<const ast::BreakStmt *>(&stmt) != nullptr)
        {
            auto out = std::make_unique<ast::BreakStmt>();
            out->location = stmt.location;
            return out;
        }
        if (dynamic_cast<const ast::ContinueStmt *>(&stmt) != nullptr)
        {
            auto out = std::make_unique<ast::ContinueStmt>();
            out->location = stmt.location;
            return out;
        }
        if (const auto *block = dynamic_cast<const ast::BlockStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::BlockStmt>();
            out->location = block->location;
            for (const auto &item : block->statements)
                out->statements.push_back(cloneStmt(*item));
            return out;
        }
        if (const auto *ifStmt = dynamic_cast<const ast::IfStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::IfStmt>();
            out->location = ifStmt->location;
            out->condition = cloneExpr(*ifStmt->condition);
            out->thenBlock = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*ifStmt->thenBlock).release()));
            if (ifStmt->elseBranch)
                out->elseBranch = cloneStmt(*ifStmt->elseBranch);
            return out;
        }
        if (const auto *whileStmt = dynamic_cast<const ast::WhileStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::WhileStmt>();
            out->location = whileStmt->location;
            out->condition = cloneExpr(*whileStmt->condition);
            out->body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*whileStmt->body).release()));
            return out;
        }
        if (const auto *doWhile = dynamic_cast<const ast::DoWhileStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::DoWhileStmt>();
            out->location = doWhile->location;
            out->body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*doWhile->body).release()));
            out->condition = cloneExpr(*doWhile->condition);
            return out;
        }
        if (const auto *forStmt = dynamic_cast<const ast::ForStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::ForStmt>();
            out->location = forStmt->location;
            if (forStmt->initializer)
                out->initializer = cloneStmt(*forStmt->initializer);
            if (forStmt->condition)
                out->condition = cloneExpr(*forStmt->condition);
            if (forStmt->increment)
                out->increment = cloneStmt(*forStmt->increment);
            out->body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*forStmt->body).release()));
            return out;
        }
        if (const auto *switchStmt = dynamic_cast<const ast::SwitchStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::SwitchStmt>();
            out->location = switchStmt->location;
            out->lowered = cloneStmt(*switchStmt->lowered);
            return out;
        }
        if (const auto *matchStmt = dynamic_cast<const ast::MatchStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::MatchStmt>();
            out->location = matchStmt->location;
            out->lowered = cloneStmt(*matchStmt->lowered);
            return out;
        }
        if (const auto *memberAssign = dynamic_cast<const ast::MemberAssignmentStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::MemberAssignmentStmt>();
            out->location = memberAssign->location;
            out->member = memberAssign->member;
            out->object = cloneExpr(*memberAssign->object);
            out->value = cloneExpr(*memberAssign->value);
            return out;
        }
        if (const auto *asmStmt = dynamic_cast<const ast::AsmStmt *>(&stmt))
        {
            auto out = std::make_unique<ast::AsmStmt>();
            out->location = asmStmt->location;
            out->lines = asmStmt->lines;
            out->clobbers = asmStmt->clobbers;
            out->isVolatile = asmStmt->isVolatile;
            for (const auto &operand : asmStmt->outputs)
            {
                ast::AsmOperand cloned;
                cloned.location = operand.location;
                cloned.targetName = operand.targetName;
                cloned.constraint = operand.constraint;
                cloned.inferredType = cloneTypeRef(operand.inferredType);
                if (operand.value)
                    cloned.value = cloneExpr(*operand.value);
                out->outputs.push_back(std::move(cloned));
            }
            for (const auto &operand : asmStmt->inputs)
            {
                ast::AsmOperand cloned;
                cloned.location = operand.location;
                cloned.targetName = operand.targetName;
                cloned.constraint = operand.constraint;
                cloned.inferredType = cloneTypeRef(operand.inferredType);
                if (operand.value)
                    cloned.value = cloneExpr(*operand.value);
                out->inputs.push_back(std::move(cloned));
            }
            return out;
        }
        core::throwDiagnostic(stmt.location, "unsupported source-loader statement clone");
    }

    [[nodiscard]] std::unique_ptr<ast::Decl> cloneDecl(const ast::Decl &decl)
    {
        if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(&decl))
        {
            auto out = std::make_unique<ast::ExternDecl>();
            out->location = ext->location;
            out->abi = ext->abi;
            out->name = ext->name;
            out->isPrivate = ext->isPrivate;
            out->returnType = cloneTypeRef(ext->returnType);
            for (const auto &arg : ext->templateArguments)
                out->templateArguments.push_back(cloneTypeRef(arg));
            for (const auto &parameter : ext->parameters)
                out->parameters.push_back(cloneParameter(parameter));
            return out;
        }
        if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(&decl))
        {
            auto out = std::make_unique<ast::FunctionDecl>();
            out->location = fn->location;
            out->name = fn->name;
            out->templateParameters = fn->templateParameters;
            out->returnType = cloneTypeRef(fn->returnType);
            out->returnsSelf = fn->returnsSelf;
            out->isExport = fn->isExport;
            out->isPrivate = fn->isPrivate;
            out->annotations = fn->annotations;
            for (const auto &parameter : fn->parameters)
                out->parameters.push_back(cloneParameter(parameter));
            if (fn->body)
                out->body = std::unique_ptr<ast::BlockStmt>(static_cast<ast::BlockStmt *>(cloneStmt(*fn->body).release()));
            return out;
        }
        if (const auto *global = dynamic_cast<const ast::GlobalVarDecl *>(&decl))
        {
            auto out = std::make_unique<ast::GlobalVarDecl>();
            out->location = global->location;
            out->isMutable = global->isMutable;
            out->isExport = global->isExport;
            out->isExtern = global->isExtern;
            out->isPrivate = global->isPrivate;
            out->hasExplicitType = global->hasExplicitType;
            out->abi = global->abi;
            out->name = global->name;
            out->type = cloneTypeRef(global->type);
            out->annotations = global->annotations;
            if (global->initializer)
                out->initializer = cloneExpr(*global->initializer);
            return out;
        }
        if (const auto *alias = dynamic_cast<const ast::TypeAliasDecl *>(&decl))
        {
            auto out = std::make_unique<ast::TypeAliasDecl>();
            out->location = alias->location;
            out->name = alias->name;
            out->targetType = cloneTypeRef(alias->targetType);
            out->isPrivate = alias->isPrivate;
            return out;
        }
        if (const auto *enm = dynamic_cast<const ast::EnumDecl *>(&decl))
        {
            auto out = std::make_unique<ast::EnumDecl>();
            out->location = enm->location;
            out->name = enm->name;
            out->items = enm->items;
            out->isPrivate = enm->isPrivate;
            return out;
        }
        if (const auto *templ = dynamic_cast<const ast::TypeTemplateDecl *>(&decl))
        {
            auto out = std::make_unique<ast::TypeTemplateDecl>();
            out->location = templ->location;
            out->name = templ->name;
            out->templateParameters = templ->templateParameters;
            out->isPrivate = templ->isPrivate;
            out->requiresInitializer = templ->requiresInitializer;
            out->noInlineInitializer = templ->noInlineInitializer;
            out->annotations = templ->annotations;
            out->indexField = templ->indexField;
            for (const auto &field : templ->fields)
                out->fields.push_back(cloneField(field));
            for (const auto &method : templ->methods)
                out->methods.push_back(cloneMemberFunction(method));
            return out;
        }
        if (const auto *klass = dynamic_cast<const ast::ClassDecl *>(&decl))
        {
            auto out = std::make_unique<ast::ClassDecl>();
            out->location = klass->location;
            out->name = klass->name;
            out->isPrivate = klass->isPrivate;
            out->isStatic = klass->isStatic;
            out->isGroup = klass->isGroup;
            out->requiresInitializer = klass->requiresInitializer;
            out->noInlineInitializer = klass->noInlineInitializer;
            out->annotations = klass->annotations;
            out->indexField = klass->indexField;
            for (const auto &field : klass->fields)
                out->fields.push_back(cloneField(field));
            for (const auto &method : klass->methods)
                out->methods.push_back(cloneMemberFunction(method));
            return out;
        }
        core::throwDiagnostic(decl.location, "unsupported source-loader declaration clone");
    }

    [[nodiscard]] std::unique_ptr<ast::Program> cloneProgram(const ast::Program &program)
    {
        auto out = std::make_unique<ast::Program>();
        out->location = program.location;
        out->imports.usingNamespacesByFile = program.imports.usingNamespacesByFile;
        out->imports.namespaceAliasesByFile = program.imports.namespaceAliasesByFile;
        out->imports.visibleModulesByFile = program.imports.visibleModulesByFile;
        out->imports.symbolAliasesByFile = program.imports.symbolAliasesByFile;
        out->imports.moduleNamesByFile = program.imports.moduleNamesByFile;
        out->imports.privateImportVisibleFilesByFile = program.imports.privateImportVisibleFilesByFile;
        out->imports.publicUsingNamespacesByFile = program.imports.publicUsingNamespacesByFile;
        out->imports.publicNamespaceAliasesByFile = program.imports.publicNamespaceAliasesByFile;
        out->imports.publicVisibleModulesByFile = program.imports.publicVisibleModulesByFile;
        out->imports.publicSymbolAliasesByFile = program.imports.publicSymbolAliasesByFile;
        out->imports.publicImportVisibleFilesByFile = program.imports.publicImportVisibleFilesByFile;
        out->declarations.reserve(program.declarations.size());
        for (const auto &decl : program.declarations)
            out->declarations.push_back(cloneDecl(*decl));
        return out;
    }

    [[nodiscard]] std::unique_ptr<ast::Program> cloneProgramMetadataOnly(const ast::Program &program)
    {
        auto out = std::make_unique<ast::Program>();
        out->location = program.location;
        out->imports.usingNamespacesByFile = program.imports.usingNamespacesByFile;
        out->imports.namespaceAliasesByFile = program.imports.namespaceAliasesByFile;
        out->imports.visibleModulesByFile = program.imports.visibleModulesByFile;
        out->imports.symbolAliasesByFile = program.imports.symbolAliasesByFile;
        out->imports.moduleNamesByFile = program.imports.moduleNamesByFile;
        out->imports.privateImportVisibleFilesByFile = program.imports.privateImportVisibleFilesByFile;
        out->imports.publicUsingNamespacesByFile = program.imports.publicUsingNamespacesByFile;
        out->imports.publicNamespaceAliasesByFile = program.imports.publicNamespaceAliasesByFile;
        out->imports.publicVisibleModulesByFile = program.imports.publicVisibleModulesByFile;
        out->imports.publicSymbolAliasesByFile = program.imports.publicSymbolAliasesByFile;
        out->imports.publicImportVisibleFilesByFile = program.imports.publicImportVisibleFilesByFile;
        return out;
    }

    // Struct: ActiveFileGuard
    // Area: frontend parsing and source loading.
    // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
    // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
    // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
    // This is documented in more than one line because local helper types often become maintenance anchors later.
    // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
    // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
    struct ActiveFileGuard
    {
        std::unordered_set<std::string> &activeFiles;
        std::string key;
        bool engaged{true};

        ~ActiveFileGuard()
        {
            if (engaged)
                activeFiles.erase(key);
        }
    };

    [[nodiscard]] std::filesystem::path appendRailSourceExtension(std::filesystem::path path)
    {
        if (path.extension().empty())
            path += ".rr";
        return path;
    }

    [[nodiscard]] std::filesystem::path appendRailImportExtension(std::filesystem::path path)
    {
        if (path.extension().empty())
            path += ".rr";
        return path;
    }

    [[nodiscard]] std::string firstPathComponent(const std::filesystem::path &path)
    {
        for (const auto &part : path)
        {
            const auto text = part.string();
            if (!text.empty() && text != ".")
                return text;
        }
        return {};
    }

    [[nodiscard]] std::filesystem::path normalizePath(const std::filesystem::path &path)
    {
        std::error_code ec;
        auto absolute = std::filesystem::absolute(path, ec);
        if (ec)
            return path.lexically_normal();

        auto canonical = std::filesystem::weakly_canonical(absolute, ec);
        if (ec)
            return absolute.lexically_normal();

        return canonical;
    }

    [[nodiscard]] bool fileExists(const std::filesystem::path &path)
    {
        std::error_code ec;
        return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
    }

    [[nodiscard]] std::string readWholeFileFast(const std::filesystem::path &path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return {};

        in.seekg(0, std::ios::end);
        const auto endPos = in.tellg();
        if (endPos <= 0)
            return {};
        std::string content(static_cast<std::size_t>(endPos), '\0');
        in.seekg(0, std::ios::beg);
        in.read(content.data(), static_cast<std::streamsize>(content.size()));
        content.resize(static_cast<std::size_t>(in.gcount()));
        return content;
    }

    [[nodiscard]] std::optional<std::filesystem::path> homeRailRoot(const char *segment)
    {
        const char *home = std::getenv("HOME");
        if (!home || std::string(home).empty())
            return std::nullopt;
        return normalizePath(std::filesystem::path(home) / ".rail" / segment);
    }

    [[nodiscard]] bool isWithinRoot(const std::filesystem::path &path, const std::filesystem::path &root)
    {
        if (root.empty())
            return false;

        const auto normalizedPath = normalizePath(path);
        const auto normalizedRoot = normalizePath(root);
        const auto pathText = normalizedPath.string();
        auto rootText = normalizedRoot.string();
        if (rootText.empty())
            return false;
        if (!rootText.empty() && rootText.back() != std::filesystem::path::preferred_separator)
            rootText.push_back(std::filesystem::path::preferred_separator);
        return pathText == normalizedRoot.string() || pathText.rfind(rootText, 0) == 0;
    }

    [[nodiscard]] std::filesystem::path selectIndexedModulePath(const std::vector<std::filesystem::path> &candidates,
                                                                bool allowLibFallback)
    {
        if (candidates.empty())
            return {};

        const auto coreRoot = homeRailRoot("core");
        if (coreRoot.has_value())
        {
            for (const auto &candidate : candidates)
            {
                if (isWithinRoot(candidate, *coreRoot))
                    return candidate;
            }
        }

        if (allowLibFallback)
            return candidates.front();

        return {};
    }

    SourceLoader::SourceLoader(std::filesystem::path mainFile,
                               SourceLoaderOptions options)
        : mainFile_(normalizePath(std::move(mainFile))),
          mainDirectory_(mainFile_.parent_path()),
          projectRoot_(options.projectRoot.has_value() ? normalizePath(*options.projectRoot) : mainDirectory_),
          mainSourceOverride_(std::move(options.mainSourceOverride)),
          noRoot_(options.noRoot),
          noImplicitUses_(options.noImplicitUses),
          workerCount_(options.workerCount == 0 ? 1u : options.workerCount)
    {
        importSearchPaths_.reserve(options.importSearchPaths.size());
        for (auto &path : options.importSearchPaths)
            importSearchPaths_.push_back(normalizePath(path));
        explicitSourceFiles_.reserve(options.explicitSourceFiles.size());
        for (auto &path : options.explicitSourceFiles)
            explicitSourceFiles_.push_back(normalizePath(path));
        if (noRoot_)
            projectRoot_.clear();
    }

    void SourceLoader::indexModuleFile(const std::filesystem::path &path) const
    {
        const auto normalized = normalizePath(path);
        if (!fileExists(normalized))
            return;

        const auto normalizedKey = normalized.string();
        if (indexedModuleNamesByFile_.contains(normalizedKey))
            return;

        const auto &source = readFile(normalized);
        if (source.empty())
            return;

        std::string moduleName = extractDeclaredModuleName(source);
        if (moduleName.empty())
            return;

        indexedModuleNamesByFile_[normalizedKey] = moduleName;
        auto &entries = modulePathIndex_[moduleName];
        if (std::find(entries.begin(), entries.end(), normalized) == entries.end())
            entries.push_back(normalized);

        auto &publicSymbols = indexedPublicSymbolsByModule_[moduleName];
        auto parsedSource = parseDirectives(source, normalizedKey);

        for (const auto &symbol : extractPublicDeclNames(parsedSource.strippedSource))
        {
            if (!containsIndexedPublicSymbol(publicSymbols, symbol))
                publicSymbols.push_back(symbol);
        }
    }

    void SourceLoader::ensureModuleIndexBuilt() const
    {
        if (moduleIndexBuilt_)
            return;
        moduleIndexBuilt_ = true;

        std::vector<std::filesystem::path> candidates;
        candidates.reserve(1 + explicitSourceFiles_.size() + 128);
        candidates.push_back(mainFile_);
        for (const auto &path : explicitSourceFiles_)
            candidates.push_back(path);

        const auto appendDirectorySources = [&](const std::filesystem::path &root)
        {
            if (root.empty())
                return;
            std::error_code ec;
            if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec))
                return;
            for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                if (it->path().extension() != ".rr")
                    continue;
                candidates.push_back(it->path());
            }
        };

        const auto appendHomeRailRoots = [&]()
        {
            const char *home = std::getenv("HOME");
            if (!home || std::string(home).empty())
                return;
            const std::filesystem::path homePath(home);
            appendDirectorySources(homePath / ".rail" / "core");
            appendDirectorySources(homePath / ".rail" / "lib");
        };

        if (!noRoot_)
            appendDirectorySources(projectRoot_);
        for (const auto &importPath : importSearchPaths_)
            appendDirectorySources(importPath);
        appendHomeRailRoots();

        std::vector<std::filesystem::path> normalizedCandidates;
        normalizedCandidates.reserve(candidates.size());
        std::unordered_set<std::string> seenPaths;
        for (const auto &candidate : candidates)
        {
            const auto normalized = normalizePath(candidate);
            const auto key = normalized.string();
            if (!seenPaths.insert(key).second)
                continue;
            normalizedCandidates.push_back(normalized);
        }

        const auto computeEntry = [&](const std::filesystem::path &candidate) -> std::optional<std::tuple<std::string, std::filesystem::path, std::vector<IndexedPublicSymbol>>>
        {
            if (!fileExists(candidate))
                return std::nullopt;

            std::string source = readWholeFileFast(candidate);
            if (source.empty())
                return std::nullopt;

            std::string moduleName = extractDeclaredModuleName(source);
            if (moduleName.empty())
                return std::nullopt;

            auto parsed = parseDirectives(source, candidate.string());

            return std::tuple<std::string, std::filesystem::path, std::vector<IndexedPublicSymbol>>{std::move(moduleName), candidate, extractPublicDeclNames(parsed.strippedSource)};
        };

        const auto rebuildImplicitCoreLookups = [&]()
        {
            implicitCoreLeafModules_.clear();
            implicitCoreCallableModules_.clear();
            implicitCoreTypeModules_.clear();
            for (const auto &[moduleName, files] : modulePathIndex_)
            {
                if (!hasImplicitCoreModuleCandidate(files))
                    continue;
                appendUniqueString(implicitCoreLeafModules_[imports::moduleLeafName(moduleName)], moduleName);
                if (const auto symbolsIt = indexedPublicSymbolsByModule_.find(moduleName); symbolsIt != indexedPublicSymbolsByModule_.end())
                {
                    for (const auto &symbol : symbolsIt->second)
                    {
                        if (symbol.kind == IndexedPublicSymbol::Kind::Callable)
                            appendUniqueString(implicitCoreCallableModules_[symbol.name], moduleName);
                        else
                            appendUniqueString(implicitCoreTypeModules_[symbol.name], moduleName);
                    }
                }
            }

            const auto sortLookupValues = [](auto &mapRef)
            {
                for (auto &[key, values] : mapRef)
                {
                    (void)key;
                    std::sort(values.begin(), values.end());
                    values.erase(std::unique(values.begin(), values.end()), values.end());
                }
            };

            sortLookupValues(implicitCoreLeafModules_);
            sortLookupValues(implicitCoreCallableModules_);
            sortLookupValues(implicitCoreTypeModules_);
        };

        if (workerCount_ <= 1 || normalizedCandidates.size() < 16)
        {
            for (const auto &candidate : normalizedCandidates)
            {
                if (const auto entry = computeEntry(candidate); entry.has_value())
                {
                    indexedModuleNamesByFile_[std::get<1>(*entry).string()] = std::get<0>(*entry);
                    auto &dest = modulePathIndex_[std::get<0>(*entry)];
                    if (std::find(dest.begin(), dest.end(), std::get<1>(*entry)) == dest.end())
                        dest.push_back(std::get<1>(*entry));
                    auto &symbols = indexedPublicSymbolsByModule_[std::get<0>(*entry)];
                    for (const auto &symbol : std::get<2>(*entry))
                    {
                        if (!containsIndexedPublicSymbol(symbols, symbol))
                            symbols.push_back(symbol);
                    }
                }
            }
            for (auto &[moduleName, files] : modulePathIndex_)
                std::sort(files.begin(), files.end());
            rebuildImplicitCoreLookups();
            return;
        }

        const unsigned taskCount = std::min<unsigned>(workerCount_, static_cast<unsigned>(normalizedCandidates.size()));
        const std::size_t chunkSize = (normalizedCandidates.size() + taskCount - 1) / taskCount;
        std::vector<std::future<std::vector<std::tuple<std::string, std::filesystem::path, std::vector<IndexedPublicSymbol>>>>> tasks;
        tasks.reserve(taskCount);

        for (unsigned taskIndex = 0; taskIndex < taskCount; ++taskIndex)
        {
            const std::size_t begin = static_cast<std::size_t>(taskIndex) * chunkSize;
            if (begin >= normalizedCandidates.size())
                break;
            const std::size_t end = std::min<std::size_t>(normalizedCandidates.size(), begin + chunkSize);
            tasks.push_back(std::async(std::launch::async, [&, begin, end]()
                                       {
                                           std::vector<std::tuple<std::string, std::filesystem::path, std::vector<IndexedPublicSymbol>>> local;
                                           local.reserve(end - begin);
                                           for (std::size_t index = begin; index < end; ++index)
                                           {
                                               if (const auto entry = computeEntry(normalizedCandidates[index]); entry.has_value())
                                                   local.push_back(std::move(*entry));
                                           }
                                           return local;
                                       }));
        }

        for (auto &task : tasks)
        {
            for (auto &entry : task.get())
            {
                indexedModuleNamesByFile_[std::get<1>(entry).string()] = std::get<0>(entry);
                auto &dest = modulePathIndex_[std::get<0>(entry)];
                if (std::find(dest.begin(), dest.end(), std::get<1>(entry)) == dest.end())
                    dest.push_back(std::get<1>(entry));
                auto &symbols = indexedPublicSymbolsByModule_[std::get<0>(entry)];
                for (const auto &symbol : std::get<2>(entry))
                {
                    if (!containsIndexedPublicSymbol(symbols, symbol))
                        symbols.push_back(symbol);
                }
            }
        }

        for (auto &[moduleName, files] : modulePathIndex_)
            std::sort(files.begin(), files.end());
        rebuildImplicitCoreLookups();
    }

    std::unique_ptr<ast::Program> SourceLoader::loadProgram()
    {
        loadedFiles_.clear();
        activeFiles_.clear();
        inProgressProgramCache_.clear();
        return loadFile(mainFile_);
    }


    std::vector<std::string> SourceLoader::loadedFileList() const
    {
        std::vector<std::string> files;
        files.reserve(loadedFiles_.size());
        for (const auto &entry : loadedFiles_)
            files.push_back(entry);
        std::sort(files.begin(), files.end());
        return files;
    }

    std::vector<std::string> SourceLoader::dependencyClosure() const
    {
        const auto key = normalizePath(mainFile_).string();
        if (!loadedFiles_.empty() && loadedFiles_.contains(key))
            return loadedFileList();
        if (const auto it = dependencyClosureCache_.find(key); it != dependencyClosureCache_.end())
            return it->second;

        std::unordered_set<std::string> closure;
        collectDependencyFiles(mainFile_, closure);
        std::vector<std::string> files;
        files.reserve(closure.size());
        for (const auto &entry : closure)
            files.push_back(entry);
        std::sort(files.begin(), files.end());
        dependencyClosureCache_[key] = files;
        return files;
    }

    std::unique_ptr<ast::Program> SourceLoader::loadFile(const std::filesystem::path &path)
    {
        const auto absolutePath = normalizePath(path);
        const auto key = absolutePath.string();

        if (activeFiles_.contains(key))
        {
            if (const auto it = inProgressProgramCache_.find(key); it != inProgressProgramCache_.end())
                return cloneProgram(*it->second);
            if (const auto it = programCache_.find(key); it != programCache_.end())
                return cloneProgram(*it->second);
            auto emptyProgram = std::make_unique<ast::Program>();
            emptyProgram->location = core::SourceLocation{key, 1, 1};
            return emptyProgram;
        }

        if (const auto it = programCache_.find(key); it != programCache_.end())
        {
            if (loadedFiles_.contains(key))
                return cloneProgramMetadataOnly(*it->second);
            loadedFiles_.insert(key);
            return cloneProgram(*it->second);
        }

        activeFiles_.insert(key);
        ActiveFileGuard activeGuard{activeFiles_, key};
        activeLoadStack_.push_back(key);
        struct LoadStackGuard
        {
            std::vector<std::string> &stack;
            ~LoadStackGuard()
            {
                if (!stack.empty())
                    stack.pop_back();
            }
        } loadStackGuard{activeLoadStack_};

        const auto &source = readFile(absolutePath);
        auto parsed = parseDirectives(source, key);

        if (!noImplicitUses_)
        {
            ensureModuleIndexBuilt();
            appendImplicitCoreModuleUses(parsed, implicitCoreLeafModules_, implicitCoreCallableModules_, implicitCoreTypeModules_);
        }

        {
            std::vector<ast::UseDirective> dedupedUses;
            std::unordered_set<std::string> seenUses;
            dedupedUses.reserve(parsed.uses.size());
            for (const auto &use : parsed.uses)
            {
                std::string keyUse = use.name + "|" + (use.isGlobal ? "g" : "l") + "|" + (use.importAll ? "*" : "-") + "|" + (use.isPublic ? "pub" : "priv") + "|" + use.alias;
                for (const auto &symbol : use.symbols)
                    keyUse += "|" + symbol;
                if (!seenUses.insert(keyUse).second)
                    continue;
                dedupedUses.push_back(use);
            }
            parsed.uses = std::move(dedupedUses);
        }

        auto combined = std::make_unique<ast::Program>();
        combined->location = core::SourceLocation{key, 1, 1};
        std::unordered_map<std::string, std::size_t> declarationIndex;

        auto pushUnique = [](std::vector<std::string> &dest, const std::string &value)
        {
            if (!value.empty() && std::find(dest.begin(), dest.end(), value) == dest.end())
                dest.push_back(value);
        };
        auto mergeVectorMap = [&](auto &destMap, const auto &srcMap)
        {
            for (const auto &entry : srcMap)
            {
                auto &dest = destMap[entry.first];
                for (const auto &value : entry.second)
                    pushUnique(dest, value);
            }
        };
        auto mergeAliasMap = [&](auto &destMap, const auto &srcMap)
        {
            for (const auto &entry : srcMap)
            {
                auto &dest = destMap[entry.first];
                for (const auto &[alias, target] : entry.second)
                    dest[alias] = target;
            }
        };
        auto mergeModuleMap = [&](const auto &srcMap)
        {
            for (const auto &[fileName, moduleName] : srcMap)
                combined->imports.moduleNamesByFile.emplace(fileName, moduleName);
        };
        auto mergeProgramMetadata = [&](const ast::Program &program)
        {
            imports::mergeImportGraph(combined->imports, program.imports);
        };
        auto addNamespaceChainForFile = [&](const std::string &targetFile, const std::string &qualifiedNamespace)
        {
            imports::addNamespaceVisibility(combined->imports, targetFile, qualifiedNamespace, false);
        };
        auto exportNamespaceForFile = [&](const std::string &targetFile,
                                          const std::string &moduleName,
                                          const std::string &aliasName,
                                          bool exposeCanonicalNamespace)
        {
            if (exposeCanonicalNamespace)
                imports::addNamespaceVisibility(combined->imports, targetFile, moduleName, false);
            imports::addNamespaceAlias(combined->imports, targetFile, aliasName, moduleName, false);
        };
        auto exportSymbolForFile = [&](const std::string &targetFile, const std::string &aliasName, const std::string &target)
        {
            imports::addSymbolAlias(combined->imports, targetFile, aliasName, target, false);
        };
        auto exportVisibleModuleForFile = [&](const std::string &targetFile, const std::string &moduleName, bool isPublic)
        {
            imports::addVisibleModule(combined->imports, targetFile, moduleName, isPublic);
        };
        auto exportStarSymbolsForFile = [&](auto &aliasMap, const std::string &targetFile, const std::string &moduleName)
        {
            if (moduleName.empty())
                return;
            const auto indexedIt = indexedPublicSymbolsByModule_.find(moduleName);
            if (indexedIt == indexedPublicSymbolsByModule_.end())
                return;

            auto &dest = aliasMap[targetFile];
            for (const auto &entry : indexedIt->second)
            {
                if (entry.name.empty())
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
        };
        auto exportCallableSymbolsForFile = [&](auto &aliasMap, const std::string &targetFile, const std::string &moduleName)
        {
            if (moduleName.empty())
                return;
            const auto indexedIt = indexedPublicSymbolsByModule_.find(moduleName);
            if (indexedIt == indexedPublicSymbolsByModule_.end())
                return;

            auto &dest = aliasMap[targetFile];
            for (const auto &entry : indexedIt->second)
            {
                if (entry.name.empty() || entry.kind != IndexedPublicSymbol::Kind::Callable)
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
        };
        auto exportDeclaredSymbolsForFile = [&](auto &aliasMap,
                                                const std::string &targetFile,
                                                const std::string &moduleName,
                                                const ast::Program &program,
                                                const std::string &sourceFile,
                                                bool callableOnly)
        {
            if (targetFile.empty() || moduleName.empty())
                return;

            auto &dest = aliasMap[targetFile];
            const std::string modulePrefix = moduleName + "::";
            const std::string normalizedSourceFile = sourceFile.empty() ? std::string{} : normalizePath(sourceFile).string();
            const auto declaredModuleNameForFile = [&](const std::string &filePath) -> std::string
            {
                if (filePath.empty())
                    return {};
                if (const auto it = program.imports.moduleNamesByFile.find(filePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                const auto normalizedFilePath = normalizePath(filePath).string();
                if (normalizedFilePath == filePath)
                    return {};
                if (const auto it = program.imports.moduleNamesByFile.find(normalizedFilePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                for (const auto &[candidateFile, candidateModule] : program.imports.moduleNamesByFile)
                {
                    if (normalizePath(candidateFile).string() == normalizedFilePath)
                        return candidateModule;
                }
                return {};
            };
            const auto belongsToModule = [&](const ast::Decl &decl, const std::string &qualifiedName) -> bool
            {
                if (!qualifiedName.empty() && qualifiedName.rfind(modulePrefix, 0) == 0)
                    return true;

                if (const auto declModuleName = declaredModuleNameForFile(decl.location.file);
                    !declModuleName.empty() && declModuleName == moduleName)
                {
                    return true;
                }

                if (const auto sourceModuleName = declaredModuleNameForFile(sourceFile);
                    !sourceModuleName.empty() && sourceModuleName == moduleName)
                {
                    const auto normalizedDeclFile = decl.location.file.empty() ? std::string{} : normalizePath(decl.location.file).string();
                    return !normalizedSourceFile.empty() && normalizedDeclFile == normalizedSourceFile;
                }

                const auto normalizedDeclFile = decl.location.file.empty() ? std::string{} : normalizePath(decl.location.file).string();
                return !normalizedSourceFile.empty() && normalizedDeclFile == normalizedSourceFile;
            };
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
                if (!decl || !isImportSelectableDeclaration(*decl))
                    continue;

                if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                {
                    if (!belongsToModule(*decl, fn->name))
                        continue;
                    const auto split = fn->name.rfind("::");
                    const std::string aliasName = split == std::string::npos ? fn->name : fn->name.substr(split + 2);
                    record(aliasName, fn->name);
                    continue;
                }
                if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(decl.get()))
                {
                    if (!belongsToModule(*decl, ext->name))
                        continue;
                    const auto split = ext->name.rfind("::");
                    const std::string aliasName = split == std::string::npos ? ext->name : ext->name.substr(split + 2);
                    record(aliasName, ext->name);
                    continue;
                }
                if (callableOnly)
                    continue;
                if (const auto qualifiedName = declName(*decl); !qualifiedName.empty() && belongsToModule(*decl, qualifiedName))
                {
                    const auto split = qualifiedName.rfind("::");
                    const std::string aliasName = split == std::string::npos ? qualifiedName : qualifiedName.substr(split + 2);
                    record(aliasName, qualifiedName);
                }
            }
        };
        auto moduleExportsSelectableLeafForFile = [&](const ast::Program &program,
                                                      const std::string &moduleName,
                                                      const std::string &sourceFile,
                                                      const std::string &leafName,
                                                      bool callableOnly) -> bool
        {
            if (moduleName.empty() || leafName.empty())
                return false;

            if (const auto indexedIt = indexedPublicSymbolsByModule_.find(moduleName); indexedIt != indexedPublicSymbolsByModule_.end())
            {
                for (const auto &entry : indexedIt->second)
                {
                    if (entry.name != leafName)
                        continue;
                    if (!callableOnly || entry.kind == IndexedPublicSymbol::Kind::Callable)
                        return true;
                }
            }

            const std::string normalizedSourceFile = sourceFile.empty() ? std::string{} : normalizePath(sourceFile).string();
            const auto moduleNameForFile = [&](const std::string &filePath) -> std::string
            {
                if (filePath.empty())
                    return {};
                if (const auto it = program.imports.moduleNamesByFile.find(filePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                const auto normalizedFilePath = normalizePath(filePath).string();
                if (const auto it = program.imports.moduleNamesByFile.find(normalizedFilePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                for (const auto &[candidateFile, candidateModule] : program.imports.moduleNamesByFile)
                {
                    if (normalizePath(candidateFile).string() == normalizedFilePath)
                        return candidateModule;
                }
                return {};
            };
            const auto matchesLeaf = [&](const std::string &qualifiedName) -> bool
            {
                if (qualifiedName.empty())
                    return false;
                const auto split = qualifiedName.rfind("::");
                const std::string leaf = split == std::string::npos ? qualifiedName : qualifiedName.substr(split + 2);
                return leaf == leafName;
            };
            const auto belongsToModule = [&](const ast::Decl &decl, const std::string &qualifiedName) -> bool
            {
                if (!qualifiedName.empty())
                {
                    const auto split = qualifiedName.rfind("::");
                    const std::string owner = split == std::string::npos ? std::string{} : qualifiedName.substr(0, split);
                    if (owner == moduleName)
                        return true;
                }

                if (const auto declModule = moduleNameForFile(decl.location.file); !declModule.empty() && declModule == moduleName)
                    return true;
                if (!normalizedSourceFile.empty())
                {
                    const auto normalizedDeclFile = decl.location.file.empty() ? std::string{} : normalizePath(decl.location.file).string();
                    if (normalizedDeclFile == normalizedSourceFile)
                        return true;
                }
                return false;
            };

            for (const auto &decl : program.declarations)
            {
                if (!decl || !isImportSelectableDeclaration(*decl))
                    continue;

                if (const auto *fn = dynamic_cast<const ast::FunctionDecl *>(decl.get()))
                {
                    if (belongsToModule(*decl, fn->name) && matchesLeaf(fn->name))
                        return true;
                    continue;
                }
                if (const auto *ext = dynamic_cast<const ast::ExternDecl *>(decl.get()))
                {
                    if (belongsToModule(*decl, ext->name) && matchesLeaf(ext->name))
                        return true;
                    continue;
                }
                if (callableOnly)
                    continue;
                if (const auto qualifiedName = declName(*decl); belongsToModule(*decl, qualifiedName) && matchesLeaf(qualifiedName))
                    return true;
            }

            if (!normalizedSourceFile.empty())
            {
                if (const auto it = program.imports.publicSymbolAliasesByFile.find(normalizedSourceFile);
                    it != program.imports.publicSymbolAliasesByFile.end())
                {
                    for (const auto &[alias, target] : it->second)
                    {
                        if (alias == leafName || matchesLeaf(target))
                            return true;
                    }
                }
                for (const auto &[fileKey, aliases] : program.imports.publicSymbolAliasesByFile)
                {
                    if (normalizePath(fileKey).string() != normalizedSourceFile)
                        continue;
                    for (const auto &[alias, target] : aliases)
                    {
                        if (alias == leafName || matchesLeaf(target))
                            return true;
                    }
                }
            }
            return false;
        };
        auto addVisibleForFile = [&](auto &mapRef, const std::string &targetFile, const std::string &visibleFile)
        {
            pushUnique(mapRef[targetFile], visibleFile);
        };

        Lexer currentLexer(key, parsed.strippedSource);
        auto currentTokens = currentLexer.tokenize();
        Parser currentParser(std::move(currentTokens), key);
        auto currentProgram = currentParser.parseProgram();
        for (auto &decl : currentProgram->declarations)
            applyModuleQualifier(*decl, parsed.moduleName);

        {
            if (!parsed.moduleName.empty())
                addNamespaceChainForFile(key, parsed.moduleName);
            for (const auto &ns : parsed.usingNamespaces)
                addNamespaceChainForFile(key, ns);
        }
        if (!parsed.moduleName.empty())
        {
            combined->imports.namespaceAliasesByFile[key][imports::moduleLeafName(parsed.moduleName)] = parsed.moduleName;
            combined->imports.moduleNamesByFile.emplace(key, parsed.moduleName);

            const std::string modulePrefix = parsed.moduleName + "::";
            for (const auto &decl : currentProgram->declarations)
            {
                if (!decl)
                    continue;
                const std::string qualifiedName = declName(*decl);
                if (qualifiedName.empty() || qualifiedName.rfind(modulePrefix, 0) != 0)
                    continue;
                const std::string remainder = qualifiedName.substr(modulePrefix.size());
                const auto split = remainder.find("::");
                if (split == std::string::npos)
                    continue;
                const std::string childLeaf = remainder.substr(0, split);
                if (childLeaf.empty())
                    continue;
                combined->imports.namespaceAliasesByFile[key][childLeaf] = parsed.moduleName + "::" + childLeaf;
            }
        }

        {
            auto partialProgram = std::make_unique<ast::Program>();
            partialProgram->location = combined->location;
            partialProgram->imports.usingNamespacesByFile = combined->imports.usingNamespacesByFile;
            partialProgram->imports.namespaceAliasesByFile = combined->imports.namespaceAliasesByFile;
            partialProgram->imports.visibleModulesByFile = combined->imports.visibleModulesByFile;
            partialProgram->imports.symbolAliasesByFile = combined->imports.symbolAliasesByFile;
            partialProgram->imports.moduleNamesByFile = combined->imports.moduleNamesByFile;
            partialProgram->imports.privateImportVisibleFilesByFile = combined->imports.privateImportVisibleFilesByFile;
            partialProgram->imports.publicUsingNamespacesByFile = combined->imports.publicUsingNamespacesByFile;
            partialProgram->imports.publicNamespaceAliasesByFile = combined->imports.publicNamespaceAliasesByFile;
            partialProgram->imports.publicVisibleModulesByFile = combined->imports.publicVisibleModulesByFile;
            partialProgram->imports.publicSymbolAliasesByFile = combined->imports.publicSymbolAliasesByFile;
            partialProgram->imports.publicImportVisibleFilesByFile = combined->imports.publicImportVisibleFilesByFile;
            partialProgram->declarations.reserve(currentProgram->declarations.size());
            for (const auto &decl : currentProgram->declarations)
                partialProgram->declarations.push_back(cloneDecl(*decl));
            inProgressProgramCache_[key] = std::shared_ptr<const ast::Program>(partialProgram.release());
        }
        struct InProgressProgramGuard
        {
            std::unordered_map<std::string, std::shared_ptr<const ast::Program>> &cache;
            std::string key;
            bool engaged{true};
            ~InProgressProgramGuard()
            {
                if (engaged)
                    cache.erase(key);
            }
        } inProgressGuard{inProgressProgramCache_, key};

        for (const auto &import : parsed.imports)
        {
            auto resolved = resolveImportPath(import.name, import.isGlobal, absolutePath.parent_path());
            auto importedProgram = loadFile(resolved);
            mergeProgramMetadata(*importedProgram);
            for (auto &decl : importedProgram->declarations)
                mergeDeclaration(*combined, declarationIndex, std::move(decl));
        }

        struct ResolvedUseTarget
        {
            std::string canonicalModule;
            std::filesystem::path resolvedPath;
            bool importsModule{false};
            bool importsSymbol{false};
            bool importsIntoScope{false};
            std::string namespaceAlias;
            std::string symbolLeaf;
            std::string symbolAlias;
        };

        const auto collectImmediateChildModules = [&](const std::string &modulePrefix)
        {
            std::vector<std::string> out;
            if (modulePrefix.empty())
                return out;
            const std::string needle = modulePrefix + "::";
            for (const auto &[candidateModule, files] : modulePathIndex_)
            {
                (void)files;
                if (candidateModule.rfind(needle, 0) != 0)
                    continue;
                const auto remainder = candidateModule.substr(needle.size());
                if (remainder.empty() || remainder.find("::") != std::string::npos)
                    continue;
                appendUniqueString(out, candidateModule);
            }
            std::sort(out.begin(), out.end());
            return out;
        };

        const auto resolveUseTargets = [&](const ast::UseDirective &use, const core::SourceLocation &location)
        {
            std::vector<ResolvedUseTarget> targets;
            ensureModuleIndexBuilt();

            const auto appendModuleTarget = [&](const std::string &moduleName, const std::string &namespaceAlias, bool importsIntoScope)
            {
                const auto it = modulePathIndex_.find(moduleName);
                if (it == modulePathIndex_.end() || it->second.empty())
                    return;
                ResolvedUseTarget target;
                target.canonicalModule = moduleName;
                target.resolvedPath = selectIndexedModulePath(it->second, !use.isImplicit);
                target.importsModule = true;
                target.importsIntoScope = importsIntoScope;
                target.namespaceAlias = namespaceAlias;
                if (!target.resolvedPath.empty())
                    targets.push_back(std::move(target));
            };

            const auto appendSymbolTarget = [&](const std::string &moduleName, const std::string &symbolLeaf, const std::string &symbolAlias)
            {
                const auto it = modulePathIndex_.find(moduleName);
                if (it == modulePathIndex_.end() || it->second.empty())
                    return;
                ResolvedUseTarget target;
                target.canonicalModule = moduleName;
                target.resolvedPath = selectIndexedModulePath(it->second, !use.isImplicit);
                target.importsSymbol = true;
                target.namespaceAlias = imports::moduleLeafName(moduleName);
                target.symbolLeaf = symbolLeaf;
                target.symbolAlias = symbolAlias;
                if (!target.resolvedPath.empty())
                    targets.push_back(std::move(target));
            };

            const bool exactModuleExists = [&]()
            {
                const auto it = modulePathIndex_.find(use.name);
                return it != modulePathIndex_.end() && !it->second.empty();
            }();

            if (!use.importAll && use.alias.empty() && use.name.find("::") == std::string::npos)
            {
                const auto childModules = collectImmediateChildModules(use.name);
                if (!childModules.empty())
                {
                    for (const auto &childModule : childModules)
                        appendModuleTarget(childModule, imports::moduleLeafName(childModule), false);
                    return targets;
                }
            }

            if (exactModuleExists)
            {
                appendModuleTarget(use.name, use.alias.empty() ? imports::moduleLeafName(use.name) : use.alias, use.importAll);
                return targets;
            }

            const auto split = use.name.rfind("::");
            if (split == std::string::npos)
            {
                const auto note = use.isImplicit
                    ? std::string("implicit core modules resolve only from ~/.rail/core; ~/.rail/lib requires explicit use")
                    : std::string("use resolves declared modules or exported symbols only; file paths are not valid use targets");
                core::throwDiagnostic(location, "module not found: " + use.name, note);
            }

            const auto moduleName = use.name.substr(0, split);
            const auto symbolLeaf = use.name.substr(split + 2);
            if (const auto it = modulePathIndex_.find(moduleName); it != modulePathIndex_.end() && !it->second.empty())
            {
                appendSymbolTarget(moduleName, symbolLeaf, use.alias.empty() ? symbolLeaf : use.alias);
                return targets;
            }

            const auto appendSymbolTargetFromBackingModule = [&](const std::string &resolvedBackingModule,
                                                                 const std::string &canonicalNamespace,
                                                                 const std::string &resolvedSymbolLeaf,
                                                                 const std::string &symbolAlias)
            {
                const auto it = modulePathIndex_.find(resolvedBackingModule);
                if (it == modulePathIndex_.end() || it->second.empty())
                    return false;
                ResolvedUseTarget target;
                target.canonicalModule = canonicalNamespace;
                target.resolvedPath = selectIndexedModulePath(it->second, !use.isImplicit);
                target.importsSymbol = true;
                target.namespaceAlias = imports::moduleLeafName(canonicalNamespace);
                target.symbolLeaf = resolvedSymbolLeaf;
                target.symbolAlias = symbolAlias;
                if (target.resolvedPath.empty())
                    return false;
                targets.push_back(std::move(target));
                return true;
            };

            std::string backingModule = moduleName;
            std::string nestedRemainder = symbolLeaf;
            while (true)
            {
                const auto nestedSplit = backingModule.rfind("::");
                if (nestedSplit == std::string::npos)
                    break;
                nestedRemainder = backingModule.substr(nestedSplit + 2) + "::" + nestedRemainder;
                backingModule = backingModule.substr(0, nestedSplit);
                if (appendSymbolTargetFromBackingModule(backingModule, moduleName, nestedRemainder, use.alias.empty() ? symbolLeaf : use.alias))
                    return targets;
            }

            const std::string namespacePrefix = moduleName + "::";
            std::optional<std::string> uniqueChildModule;
            for (const auto &[candidateModule, files] : modulePathIndex_)
            {
                (void)files;
                if (candidateModule.rfind(namespacePrefix, 0) != 0)
                    continue;
                if (const auto symbolsIt = indexedPublicSymbolsByModule_.find(candidateModule); symbolsIt != indexedPublicSymbolsByModule_.end())
                {
                    const bool exportsRequestedSymbol = std::any_of(symbolsIt->second.begin(), symbolsIt->second.end(),
                                                                    [&](const IndexedPublicSymbol &entry)
                                                                    { return entry.name == symbolLeaf; });
                    if (!exportsRequestedSymbol)
                        continue;
                    if (uniqueChildModule && *uniqueChildModule != candidateModule)
                        core::throwDiagnostic(location, "ambiguous symbol import: " + use.name,
                                              "more than one child module under '" + moduleName + "' exports '" + symbolLeaf + "'");
                    uniqueChildModule = candidateModule;
                }
            }
            if (uniqueChildModule)
            {
                appendSymbolTarget(*uniqueChildModule, symbolLeaf, use.alias.empty() ? symbolLeaf : use.alias);
                return targets;
            }

            core::throwDiagnostic(location, "module not found: " + moduleName,
                                  "use resolves declared modules or exported symbols only; file paths are not valid use targets");
        };

        for (const auto &use : parsed.uses)
        {
            const auto useLocation = core::SourceLocation{key, 1, 1};
            for (const auto &target : resolveUseTargets(use, useLocation))
            {
                const auto resolvedTargetPath = normalizePath(target.resolvedPath);
                const bool targetsCurrentFile = !resolvedTargetPath.empty() && resolvedTargetPath == absolutePath;
                std::unique_ptr<ast::Program> useProgram;
                if (!targetsCurrentFile)
                {
                    useProgram = loadFile(resolvedTargetPath);
                    mergeProgramMetadata(*useProgram);
                }

                if (target.importsModule)
                    exportVisibleModuleForFile(key, target.canonicalModule, false);
                if (target.importsModule && !target.namespaceAlias.empty())
                    exportNamespaceForFile(key, target.canonicalModule, target.namespaceAlias, true);
                if (target.importsIntoScope)
                {
                    pushUnique(combined->imports.usingNamespacesByFile[key], target.canonicalModule);
                    exportStarSymbolsForFile(combined->imports.symbolAliasesByFile, key, target.canonicalModule);
                    if (useProgram)
                        exportDeclaredSymbolsForFile(combined->imports.symbolAliasesByFile, key, target.canonicalModule, *useProgram, resolvedTargetPath.string(), false);
                }
                else if (target.importsModule && isImplicitCoreResolvedPath(target.resolvedPath))
                {
                    exportCallableSymbolsForFile(combined->imports.symbolAliasesByFile, key, target.canonicalModule);
                    if (useProgram)
                        exportDeclaredSymbolsForFile(combined->imports.symbolAliasesByFile, key, target.canonicalModule, *useProgram, resolvedTargetPath.string(), true);
                }
                if (target.importsSymbol)
                {
                    if (useProgram && !moduleExportsSelectableLeafForFile(*useProgram, target.canonicalModule, resolvedTargetPath.string(), target.symbolLeaf, false))
                    {
                        core::throwDiagnostic(useLocation,
                                              "symbol not found in module: " + target.canonicalModule + "::" + target.symbolLeaf,
                                              "the imported module was loaded, but its public surface does not export the requested symbol family");
                    }
                    exportVisibleModuleForFile(key, target.canonicalModule, false);
                    if (!target.namespaceAlias.empty())
                        exportNamespaceForFile(key, target.canonicalModule, target.namespaceAlias, false);
                    exportSymbolForFile(key, target.symbolAlias, target.canonicalModule + "::" + target.symbolLeaf);
                }

                if (useProgram)
                {
                    if (const auto it = useProgram->imports.publicUsingNamespacesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicUsingNamespacesByFile.end())
                    {
                        for (const auto &ns : it->second)
                            pushUnique(combined->imports.usingNamespacesByFile[key], ns);
                    }
                    if (const auto it = useProgram->imports.publicNamespaceAliasesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicNamespaceAliasesByFile.end())
                    {
                        for (const auto &[alias, targetNs] : it->second)
                            combined->imports.namespaceAliasesByFile[key][alias] = targetNs;
                    }
                    if (const auto it = useProgram->imports.publicSymbolAliasesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicSymbolAliasesByFile.end())
                    {
                        for (const auto &[alias, symbolTarget] : it->second)
                            combined->imports.symbolAliasesByFile[key][alias] = symbolTarget;
                    }

                    auto &privateVisible = combined->imports.privateImportVisibleFilesByFile[key];
                    const auto addPrivateVisible = [&](const std::string &visibleFile)
                    {
                        if (visibleFile.empty())
                            return;
                        if (std::find(privateVisible.begin(), privateVisible.end(), visibleFile) == privateVisible.end())
                            privateVisible.push_back(visibleFile);
                    };

                    addPrivateVisible(resolvedTargetPath.string());
                    if (const auto it = useProgram->imports.privateImportVisibleFilesByFile.find(resolvedTargetPath.string());
                        it != useProgram->imports.privateImportVisibleFilesByFile.end())
                    {
                        for (const auto &visibleFile : it->second)
                            addPrivateVisible(visibleFile);
                    }
                }

                if (use.isPublic)
                {
                    if (target.importsModule)
                    {
                        exportVisibleModuleForFile(key, target.canonicalModule, true);
                        if (!target.namespaceAlias.empty())
                            combined->imports.publicNamespaceAliasesByFile[key][target.namespaceAlias] = target.canonicalModule;
                        if (target.importsIntoScope)
                        {
                            pushUnique(combined->imports.publicUsingNamespacesByFile[key], target.canonicalModule);
                            exportStarSymbolsForFile(combined->imports.publicSymbolAliasesByFile, key, target.canonicalModule);
                            if (useProgram)
                                exportDeclaredSymbolsForFile(combined->imports.publicSymbolAliasesByFile, key, target.canonicalModule, *useProgram, resolvedTargetPath.string(), false);
                        }
                        else if (isImplicitCoreResolvedPath(target.resolvedPath))
                        {
                            exportCallableSymbolsForFile(combined->imports.publicSymbolAliasesByFile, key, target.canonicalModule);
                            if (useProgram)
                                exportDeclaredSymbolsForFile(combined->imports.publicSymbolAliasesByFile, key, target.canonicalModule, *useProgram, resolvedTargetPath.string(), true);
                        }
                    }
                    if (target.importsSymbol)
                    {
                        exportVisibleModuleForFile(key, target.canonicalModule, true);
                        if (!target.namespaceAlias.empty())
                            combined->imports.publicNamespaceAliasesByFile[key][target.namespaceAlias] = target.canonicalModule;
                        if (!target.symbolAlias.empty())
                            combined->imports.publicSymbolAliasesByFile[key][target.symbolAlias] = target.canonicalModule + "::" + target.symbolLeaf;
                    }
                    if (useProgram)
                    {
                        if (const auto it = useProgram->imports.publicUsingNamespacesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicUsingNamespacesByFile.end())
                        {
                            for (const auto &ns : it->second)
                                pushUnique(combined->imports.publicUsingNamespacesByFile[key], ns);
                        }
                        if (const auto it = useProgram->imports.publicNamespaceAliasesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicNamespaceAliasesByFile.end())
                        {
                            for (const auto &[alias, targetNs] : it->second)
                                combined->imports.publicNamespaceAliasesByFile[key][alias] = targetNs;
                        }
                        if (const auto it = useProgram->imports.publicSymbolAliasesByFile.find(resolvedTargetPath.string()); it != useProgram->imports.publicSymbolAliasesByFile.end())
                        {
                            for (const auto &[alias, symbolTarget] : it->second)
                                combined->imports.publicSymbolAliasesByFile[key][alias] = symbolTarget;
                        }
                    }
                }

                if (useProgram)
                {
                    for (auto &decl : useProgram->declarations)
                    {
                        if (!decl)
                            continue;
                        privatizeImportedDependency(*decl);
                        mergeDeclaration(*combined, declarationIndex, std::move(decl));
                    }
                }
            }
        }

        for (auto &decl : currentProgram->declarations)
            mergeDeclaration(*combined, declarationIndex, std::move(decl));

        if (!parsed.moduleName.empty())
        {
            if (const auto it = modulePathIndex_.find(parsed.moduleName); it != modulePathIndex_.end())
            {
                auto &privateVisible = combined->imports.privateImportVisibleFilesByFile[key];
                auto &publicVisible = combined->imports.publicImportVisibleFilesByFile[key];
                for (const auto &moduleFile : it->second)
                {
                    const auto siblingPath = normalizePath(moduleFile);
                    const auto siblingKey = siblingPath.string();
                    if (std::find(privateVisible.begin(), privateVisible.end(), siblingKey) == privateVisible.end())
                        privateVisible.push_back(siblingKey);
                    if (std::find(publicVisible.begin(), publicVisible.end(), siblingKey) == publicVisible.end())
                        publicVisible.push_back(siblingKey);
                    if (siblingKey == key)
                        continue;

                    auto siblingProgram = loadFile(siblingPath);
                    mergeProgramMetadata(*siblingProgram);
                    for (auto &decl : siblingProgram->declarations)
                        mergeDeclaration(*combined, declarationIndex, std::move(decl));
                }
            }
        }

        programCache_[key] = std::shared_ptr<const ast::Program>(cloneProgram(*combined).release());
        inProgressGuard.engaged = false;
        inProgressProgramCache_.erase(key);
        loadedFiles_.insert(key);
        activeGuard.engaged = false;
        activeFiles_.erase(key);

        return combined;
    }

    void SourceLoader::collectDependencyFiles(const std::filesystem::path &path, std::unordered_set<std::string> &closure) const
    {
        std::unordered_set<std::string> active;
        const auto subtree = collectDependencyFilesImpl(path, active);
        closure.insert(subtree.begin(), subtree.end());
    }

    std::unordered_set<std::string> SourceLoader::collectDependencyFilesImpl(const std::filesystem::path &path,
                                                                             std::unordered_set<std::string> &active) const
    {
        const auto absolutePath = normalizePath(path);
        const auto key = absolutePath.string();

        if (const auto it = dependencyClosureCache_.find(key); it != dependencyClosureCache_.end())
            return std::unordered_set<std::string>(it->second.begin(), it->second.end());

        if (!active.insert(key).second)
            return {};

        // Struct: ActiveGuard
        // Area: frontend parsing and source loading.
        // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
        // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
        // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
        // This is documented in more than one line because local helper types often become maintenance anchors later.
        // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
        // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
        struct ActiveGuard
        {
            std::unordered_set<std::string> &set;
            std::string key;
            ~ActiveGuard() { set.erase(key); }
        } guard{active, key};

        std::unordered_set<std::string> subtree;
        subtree.insert(key);

        const auto &source = readFile(absolutePath);
        auto parsed = parseDirectives(source, key);

        if (!noImplicitUses_)
        {
            ensureModuleIndexBuilt();
            appendImplicitCoreModuleUses(parsed, implicitCoreLeafModules_, implicitCoreCallableModules_, implicitCoreTypeModules_);
        }

        for (const auto &import : parsed.imports)
        {
            auto resolved = resolveImportPath(import.name, import.isGlobal, absolutePath.parent_path());
            auto imported = collectDependencyFilesImpl(resolved, active);
            subtree.insert(imported.begin(), imported.end());
        }

        const auto collectImmediateChildModulesForClosure = [&](const std::string &modulePrefix)
        {
            std::vector<std::string> out;
            if (modulePrefix.empty())
                return out;
            const std::string needle = modulePrefix + "::";
            for (const auto &[candidateModule, files] : modulePathIndex_)
            {
                (void)files;
                if (candidateModule.rfind(needle, 0) != 0)
                    continue;
                const auto remainder = candidateModule.substr(needle.size());
                if (remainder.empty() || remainder.find("::") != std::string::npos)
                    continue;
                appendUniqueString(out, candidateModule);
            }
            return out;
        };

        const auto appendResolvedUseDependencies = [&](const ast::UseDirective &use)
        {
            ensureModuleIndexBuilt();
            std::vector<std::filesystem::path> resolvedTargets;
            const auto exactIt = modulePathIndex_.find(use.name);
            const bool exactModuleExists = exactIt != modulePathIndex_.end() && !exactIt->second.empty();

            if (!use.importAll && use.alias.empty() && use.name.find("::") == std::string::npos)
            {
                const auto childModules = collectImmediateChildModulesForClosure(use.name);
                if (!childModules.empty())
                {
                    for (const auto &childModule : childModules)
                    {
                        if (const auto it = modulePathIndex_.find(childModule); it != modulePathIndex_.end() && !it->second.empty())
                            resolvedTargets.push_back(selectIndexedModulePath(it->second, !use.isImplicit));
                    }
                }
            }

            if (resolvedTargets.empty() && exactModuleExists)
                resolvedTargets.push_back(selectIndexedModulePath(exactIt->second, !use.isImplicit));

            if (resolvedTargets.empty())
            {
                const auto split = use.name.rfind("::");
                if (split != std::string::npos)
                {
                    const auto moduleName = use.name.substr(0, split);
                    if (const auto it = modulePathIndex_.find(moduleName); it != modulePathIndex_.end() && !it->second.empty())
                        resolvedTargets.push_back(selectIndexedModulePath(it->second, !use.isImplicit));
                }
            }

            for (const auto &resolved : resolvedTargets)
            {
                if (resolved.empty())
                    continue;
                auto imported = collectDependencyFilesImpl(resolved, active);
                subtree.insert(imported.begin(), imported.end());
            }
        };

        for (const auto &use : parsed.uses)
            appendResolvedUseDependencies(use);

        ensureModuleIndexBuilt();
        if (!parsed.moduleName.empty())
        {
            if (const auto it = modulePathIndex_.find(parsed.moduleName); it != modulePathIndex_.end())
            {
                for (const auto &moduleFile : it->second)
                {
                    const auto sibling = normalizePath(moduleFile);
                    if (sibling == absolutePath)
                        continue;
                    auto imported = collectDependencyFilesImpl(sibling, active);
                    subtree.insert(imported.begin(), imported.end());
                }
            }
        }

        std::vector<std::string> cached(subtree.begin(), subtree.end());
        std::sort(cached.begin(), cached.end());
        dependencyClosureCache_[key] = cached;
        return subtree;
    }

    std::filesystem::path SourceLoader::resolveImportPath(
        const std::string &importName,
        bool global,
        const std::filesystem::path &importerDirectory) const
    {
        const std::string cacheKey = normalizePath(importerDirectory).string() + "|" + (global ? "g|" : "l|") + importName;
        if (const auto it = resolvedImportPathCache_.find(cacheKey); it != resolvedImportPathCache_.end())
            return it->second;

        const auto moduleNameMatchesImport = [&](const std::filesystem::path &candidate) -> bool
        {
            const auto normalized = normalizePath(candidate);
            if (!fileExists(normalized))
                return false;
            indexModuleFile(normalized);
            if (const auto it = indexedModuleNamesByFile_.find(normalized.string()); it != indexedModuleNamesByFile_.end())
                return it->second == importName;
            return false;
        };

        std::string normalizedImportName = importName;
        for (std::size_t pos = 0; (pos = normalizedImportName.find("::", pos)) != std::string::npos; )
        {
            normalizedImportName.replace(pos, 2, "/");
            ++pos;
        }
        const std::filesystem::path rawImportPath(normalizedImportName);
        const auto importPath = global ? appendRailImportExtension(rawImportPath) : appendRailSourceExtension(rawImportPath);

        if (!global)
        {
            auto resolvedLocal = normalizePath(importerDirectory / importPath);
            resolvedImportPathCache_[cacheKey] = resolvedLocal;
            return resolvedLocal;
        }

        if (!noRoot_ && !projectRoot_.empty())
        {
            auto candidate = normalizePath(projectRoot_ / appendRailImportExtension(rawImportPath));
            if (fileExists(candidate) && moduleNameMatchesImport(candidate))
            {
                resolvedImportPathCache_[cacheKey] = candidate;
                return candidate;
            }
        }

        for (const auto &searchPath : importSearchPaths_)
        {
            std::error_code ec;

            auto normalizedSearch = searchPath;
            if (!normalizedSearch.empty())
            {
                const auto text = normalizedSearch.string();
                if (text.size() >= 2 && text.substr(text.size() - 2) == "/*")
                    normalizedSearch = normalizedSearch.parent_path();
            }

            if (std::filesystem::is_regular_file(normalizedSearch, ec))
            {
                auto candidate = normalizedSearch;
                if (candidate.extension().empty())
                    candidate = appendRailImportExtension(candidate);
                if (fileExists(candidate) && candidate.filename() == importPath.filename() && moduleNameMatchesImport(candidate))
                {
                    auto resolved = normalizePath(candidate);
                    resolvedImportPathCache_[cacheKey] = resolved;
                    return resolved;
                }
                continue;
            }

            if (std::filesystem::is_directory(normalizedSearch, ec))
            {
                auto candidate = normalizedSearch / appendRailImportExtension(rawImportPath);
                if (fileExists(candidate) && moduleNameMatchesImport(candidate))
                {
                    auto resolved = normalizePath(candidate);
                    resolvedImportPathCache_[cacheKey] = resolved;
                    return resolved;
                }
            }
        }

        const char *home = std::getenv("HOME");
        if (!home || std::string(home).empty())
        {
            core::throwDiagnostic(core::SourceLocation{mainFile_.string(), 1, 1},
                                  "HOME not set; cannot resolve stdlib modules");
        }

        ensureModuleIndexBuilt();
        if (const auto it = modulePathIndex_.find(importName); it != modulePathIndex_.end() && !it->second.empty())
        {
            resolvedImportPathCache_[cacheKey] = it->second.front();
            return it->second.front();
        }

        resolvedImportPathCache_[cacheKey] = std::filesystem::path{};
        return {};
    }

    const std::string &SourceLoader::readFile(const std::filesystem::path &path) const
    {
        const auto normalized = normalizePath(path);
        const auto key = normalized.string();
        if (mainSourceOverride_ && normalized == mainFile_)
            return *mainSourceOverride_;
        if (const auto it = fileContentCache_.find(key); it != fileContentCache_.end())
            return it->second;

        std::string content = readWholeFileFast(normalized);
        if (content.empty())
        {
            std::ifstream probe(normalized, std::ios::binary);
            if (!probe)
                core::throwDiagnostic(core::SourceLocation{normalized.string(), 1, 1}, "module source could not be loaded");
        }
        if (content.size() >= 3 &&
            (unsigned char)content[0] == 0xEF &&
            (unsigned char)content[1] == 0xBB &&
            (unsigned char)content[2] == 0xBF)
        {
            content.erase(0, 3);
        }

        fileContentCache_[key] = content;
        return fileContentCache_[key];
    }

}
