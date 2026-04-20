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
 *   Language intelligence helpers for diagnostics, hover text, completion details, and symbol navigation.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

/*
 * LSP analysis guide:
 *   - Adapts compiler structures into editor-ready hovers, completions, hints, and diagnostics.
 *   - This layer should feel rich to users while still tracking compiler truth as closely as possible.
 *   - Comments point out places where editor UX benefits from extra context without changing compiler semantics.
 */

#include "rail/lsp/analysis.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "rail/ast/ast.hpp"
#include "rail/core/diagnostic.hpp"
#include "rail/frontend/lexer.hpp"
#include "rail/frontend/parser.hpp"
#include "rail/lsp/compiler_bridge.hpp"
#include "rail/lsp/path_utils.hpp"

/*
 * Section map:
 *   1. File-local helpers and utility routines.
 *   2. Main subsystem implementation entry points.
 *   3. Supporting logic kept close to the code it serves for easier maintenance.
 *
 * Reading tip:
 *   Start with the public-facing entry functions, then work downward into the helper routines they call.
 */

namespace rail::lsp
{

    // This file translates compiler data into editor-facing information without inventing a second semantic model.
    namespace
    {
        // Function: makeRange
        // Area: language server integration and editor tooling.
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
        Range makeRange(const rail::core::SourceLocation &location, std::size_t width = 1)
        {
            const auto startLine = location.line > 0 ? static_cast<int>(location.line - 1) : 0;
            const auto startColumn = location.column > 0 ? static_cast<int>(location.column - 1) : 0;
            return Range{{startLine, startColumn}, {startLine, startColumn + static_cast<int>(width)}};
        }

        // Function: toLspDiagnostic
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        DiagnosticRecord toLspDiagnostic(const rail::core::CapturedDiagnostic &diagnostic)
        {
            return DiagnosticRecord{
                Diagnostic{makeRange(diagnostic.location),
                           diagnostic.severity == "warning" ? 2 : 1,
                           diagnostic.message + (diagnostic.hint.empty() ? std::string{} : "\nHint: " + diagnostic.hint),
                           "rail"},
                diagnostic.location.file};
        }

        // Function: typeToString
        // Area: language server integration and editor tooling.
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
        std::string typeToString(const rail::core::TypeRef &type)
        {
            return rail::core::toString(type);
        }

        // Function: annotationPrefix
        // Area: language server integration and editor tooling.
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
        std::string annotationPrefix(const std::vector<rail::ast::Annotation> &annotations)
        {
            std::string out;
            for (const auto &ann : annotations)
            {
                if (ann.name == "Deprecated" || ann.name == "Warning" || ann.name == "Experimental" || ann.name == "Unsafe" || ann.name == "Todo" || ann.name == "Review" || ann.name == "Audit" || ann.name == "Notice" || ann.name == "Trace")
                {
                    if (!out.empty())
                        out += " ";
                    out += "[[" + ann.name + (ann.argument.empty() ? std::string{} : std::string("[") + ann.argument + "]") + "]]";
                }
            }
            return out;
        }

        // Function: parameterListDetail
        // Area: language server integration and editor tooling.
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
        std::string parameterListDetail(const std::vector<rail::ast::Parameter> &parameters)
        {
            std::string out;
            for (std::size_t i = 0; i < parameters.size(); ++i)
            {
                if (i != 0)
                    out += ", ";
                out += parameters[i].name;
                if (parameters[i].isVariadic)
                    out += "...";
                out += ": ";
                out += typeToString(parameters[i].type);
            }
            return out;
        }

        // Function: functionDetail
        // Area: language server integration and editor tooling.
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
        std::string functionDetail(const rail::ast::FunctionDecl &fn)
        {
            std::string detail;
            const auto anns = annotationPrefix(fn.annotations);
            if (!anns.empty())
                detail += anns + " ";
            detail += "fn " + fn.name + "(" + parameterListDetail(fn.parameters) + ") -> " + typeToString(fn.returnType);
            return detail;
        }

        // Function: methodDetail
        // Area: language server integration and editor tooling.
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
        std::string methodDetail(const rail::ast::MemberFunctionDecl &method)
        {
            std::string detail;
            const auto anns = annotationPrefix(method.annotations);
            if (!anns.empty())
                detail += anns + " ";
            if (method.isStatic)
                detail += "static ";
            detail += method.name + "(" + parameterListDetail(method.parameters) + ") -> " + typeToString(method.returnType);
            return detail;
        }

        // Function: makeKeywordCompletion
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        CompletionItem makeKeywordCompletion(std::string label)
        {
            return CompletionItem{std::move(label), 14, "keyword"};
        }

        // Function: appendCompletion
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        void appendCompletion(std::vector<CompletionItem> &items, const SymbolRecord &symbol)
        {
            std::string detail = symbol.detail;
            if (!symbol.qualifiedName.empty() && symbol.qualifiedName != symbol.name)
            {
                if (!detail.empty())
                    detail = symbol.qualifiedName + " — " + detail;
                else
                    detail = symbol.qualifiedName;
            }
            items.push_back(CompletionItem{symbol.name, symbol.kind, std::move(detail)});
        }

        DocumentSymbol makeDocSymbol(const std::string &name,
                                     int kind,
                                     const rail::core::SourceLocation &location,
                                     std::size_t width,
                                     std::string detail)
        {
            auto range = makeRange(location, width);
            return DocumentSymbol{name, kind, range, range, std::move(detail), {}};
        }

        SymbolRecord makeSymbolRecord(const std::string &name,
                                      std::string qualifiedName,
                                      std::string containerName,
                                      int kind,
                                      const rail::core::SourceLocation &location,
                                      std::size_t width,
                                      std::string detail,
                                      std::string documentation = {})
        {
            auto range = makeRange(location, width);
            if (qualifiedName.empty())
                qualifiedName = name;
            return SymbolRecord{name, std::move(qualifiedName), std::move(containerName), std::move(detail), std::move(documentation), location.file, range, range, kind};
        }

        // Function: visibleFromCurrentFile
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] bool visibleFromCurrentFile(bool isPrivate, const std::string &declarationFile, const std::string &currentFile)
        {
            return !isPrivate || declarationFile == currentFile;
        }

        // Function: syntheticLocationForFile
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] rail::core::SourceLocation syntheticLocationForFile(const std::string &filePath)
        {
            return rail::core::SourceLocation{filePath, 1, 1};
        }

        // Function: firstQualifiedSegment
        // Area: language server integration and editor tooling.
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
        [[nodiscard]] std::string firstQualifiedSegment(const std::string &name)
        {
            const auto pos = name.find("::");
            return pos == std::string::npos ? name : name.substr(0, pos);
        }

        // Function: lastQualifiedSegment
        // Area: language server integration and editor tooling.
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
        [[nodiscard]] std::string lastQualifiedSegment(const std::string &name)
        {
            const auto pos = name.rfind("::");
            return pos == std::string::npos ? name : name.substr(pos + 2);
        }

        // Function: qualifyWithModule
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::string qualifyWithModule(const std::string &moduleName, const std::string &name)
        {
            if (name.empty() || moduleName.empty() || name.find("::") != std::string::npos)
                return name;
            return moduleName + "::" + name;
        }

        // Struct: QualifiedNameParts
        // Area: language server integration and editor tooling.
        // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
        // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
        // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
        // This is documented in more than one line because local helper types often become maintenance anchors later.
        // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
        // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
        struct QualifiedNameParts
        {
            std::string owner;
            std::string leaf;
        };

        // Function: splitQualifiedName
        // Area: language server integration and editor tooling.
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
        [[nodiscard]] QualifiedNameParts splitQualifiedName(const std::string &name)
        {
            const auto pos = name.rfind("::");
            if (pos == std::string::npos)
                return {{}, name};
            return {name.substr(0, pos), name.substr(pos + 2)};
        }

        [[nodiscard]] rail::core::SourceLocation sourceLocationAtOffset(const std::string &filePath,
                                                                        const std::string &source,
                                                                        std::size_t offset)
        {
            rail::core::SourceLocation location{filePath, 1, 1};
            offset = std::min(offset, source.size());
            for (std::size_t i = 0; i < offset; ++i)
            {
                if (source[i] == '\n')
                {
                    ++location.line;
                    location.column = 1;
                }
                else
                {
                    ++location.column;
                }
            }
            return location;
        }

        [[nodiscard]] rail::core::SourceLocation identifierLocationNear(const std::string &filePath,
                                                                         const std::string &source,
                                                                         const rail::core::SourceLocation &anchor,
                                                                         const std::string &name)
        {
            if (source.empty() || name.empty())
                return anchor;

            auto isIdentifierBoundary = [](char ch) -> bool
            {
                return !(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == ':');
            };

            std::size_t lineStart = 0;
            std::size_t currentLine = 1;
            while (lineStart < source.size() && currentLine < anchor.line)
            {
                if (source[lineStart++] == '\n')
                    ++currentLine;
            }

            std::size_t searchStart = lineStart;
            for (int extraLine = 0; extraLine < 3 && searchStart < source.size(); ++extraLine)
            {
                std::size_t searchEnd = source.find('\n', searchStart);
                if (searchEnd == std::string::npos)
                    searchEnd = source.size();

                std::size_t found = source.find(name, searchStart);
                while (found != std::string::npos && found < searchEnd)
                {
                    const bool leftOk = found == 0 || isIdentifierBoundary(source[found - 1]);
                    const std::size_t rightIndex = found + name.size();
                    const bool rightOk = rightIndex >= source.size() || isIdentifierBoundary(source[rightIndex]);
                    if (leftOk && rightOk)
                        return sourceLocationAtOffset(filePath, source, found);
                    found = source.find(name, found + 1);
                }

                if (searchEnd >= source.size())
                    break;
                searchStart = searchEnd + 1;
            }

            return anchor;
        }

        // Function: findMatchingBrace
        // Area: language server integration and editor tooling.
        // This definition is a named execution boundary in the compiler and is documented so maintenance does not depend on guesswork.
        // Read the implementation with nearby helpers because behavior in this subsystem is kept explicit on purpose.
        // Signature, state flow, and diagnostics around this function should stay aligned when changes land.
        // Favor simple control flow and deliberate invariants so downstream stages keep receiving exactly the state they expect.
        // Any update here should be checked against both direct compilation behavior and editor/LSP behavior where relevant.
        // Performance here is mostly about avoiding accidental extra scans, allocations, or fallback lookups on the hot path.
        // Prefer extending the existing helper graph instead of creating parallel paths that slowly diverge in diagnostics or semantics.
        // If this function feeds another subsystem, review the adjacent contracts before assuming the change is locally contained.
        // The goal of these comments is practical maintenance guidance, not a restatement of the symbol name.
        [[nodiscard]] std::size_t findMatchingBrace(const std::string &text, std::size_t openBrace)
        {
            if (openBrace >= text.size() || text[openBrace] != '{')
                return std::string::npos;
            std::size_t depth = 1;
            for (std::size_t i = openBrace + 1; i < text.size(); ++i)
            {
                if (text[i] == '{')
                    ++depth;
                else if (text[i] == '}')
                {
                    --depth;
                    if (depth == 0)
                        return i;
                }
            }
            return std::string::npos;
        }

        [[nodiscard]] std::vector<std::string> splitLines(const std::string &source)
        {
            std::vector<std::string> lines;
            std::stringstream input(source);
            std::string line;
            while (std::getline(input, line))
                lines.push_back(line);
            if (!source.empty() && source.back() == '\n')
                lines.push_back("");
            return lines;
        }

        [[nodiscard]] std::string trimCopy(std::string text)
        {
            auto notSpace = [](unsigned char ch) { return !std::isspace(ch); };
            text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
            text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
            return text;
        }

        [[nodiscard]] std::string formatDocTagLine(const std::string &raw)
        {
            const auto line = trimCopy(raw);
            if (line.rfind("@param", 0) == 0)
            {
                auto rest = trimCopy(line.substr(6));
                const auto split = rest.find_first_of(" 	");
                if (split == std::string::npos)
                    return "Param: " + rest;
                const auto name = trimCopy(rest.substr(0, split));
                const auto desc = trimCopy(rest.substr(split + 1));
                return desc.empty() ? ("Param " + name) : ("Param " + name + ": " + desc);
            }
            if (line.rfind("@spec", 0) == 0)
            {
                const auto rest = trimCopy(line.substr(5));
                return rest.empty() ? std::string("Spec") : ("Spec: " + rest);
            }
            if (line.rfind("@return", 0) == 0)
            {
                const auto rest = trimCopy(line.substr(7));
                return rest.empty() ? std::string("Return") : ("Return: " + rest);
            }
            return line;
        }

        [[nodiscard]] std::string extractLeadingDocComment(const std::string &source,
                                                           const rail::core::SourceLocation &location)
        {
            if (location.line <= 1)
                return {};

            const auto lines = splitLines(source);
            if (lines.empty())
                return {};

            std::vector<std::string> docs;
            int index = static_cast<int>(std::min<std::size_t>(location.line - 2, lines.size() - 1));
            for (; index >= 0; --index)
            {
                auto trimmed = trimCopy(lines[static_cast<std::size_t>(index)]);
                if (trimmed.empty())
                {
                    if (!docs.empty())
                        break;
                    continue;
                }
                if (trimmed.rfind("///", 0) == 0)
                {
                    docs.push_back(formatDocTagLine(trimCopy(trimmed.substr(3))));
                    continue;
                }
                if (trimmed.rfind("//", 0) == 0)
                {
                    docs.push_back(formatDocTagLine(trimCopy(trimmed.substr(2))));
                    continue;
                }
                break;
            }
            if (docs.empty())
                return {};
            std::reverse(docs.begin(), docs.end());
            std::string out;
            for (const auto &line : docs)
            {
                if (line.empty())
                    continue;
                if (!out.empty())
                    out += "\n";
                out += line;
            }
            return out;
        }

        void collectBlockLocalSymbols(const rail::ast::BlockStmt *block,
                                      std::vector<DocumentSymbol> *into,
                                      std::vector<SymbolRecord> &flat)
        {
            if (!block)
                return;
            for (const auto &stmt : block->statements)
            {
                if (const auto *variable = dynamic_cast<const rail::ast::VariableDeclStmt *>(stmt.get()))
                {
                    const auto detail = (variable->isMutable ? std::string("let ") : std::string("const ")) + variable->name + ": " + typeToString(variable->type);
                    flat.push_back(makeSymbolRecord(variable->name, variable->name, {}, 13, variable->location, variable->name.size(), detail));
                    continue;
                }

                if (const auto *local = dynamic_cast<const rail::ast::LocalFunctionDeclStmt *>(stmt.get()))
                {
                    if (into != nullptr)
                        into->push_back(makeDocSymbol(local->name, 12, local->location, local->name.size(), typeToString(local->returnType)));
                    flat.push_back(makeSymbolRecord(local->name, local->name, {}, 12, local->location, local->name.size(), typeToString(local->returnType)));
                    for (const auto &parameter : local->parameters)
                        flat.push_back(makeSymbolRecord(parameter.name, parameter.name, local->name, 13, parameter.location, parameter.name.size(), typeToString(parameter.type)));
                    collectBlockLocalSymbols(local->body.get(), nullptr, flat);
                    continue;
                }

                if (const auto *nested = dynamic_cast<const rail::ast::BlockStmt *>(stmt.get()))
                {
                    collectBlockLocalSymbols(nested, nullptr, flat);
                    continue;
                }

                if (const auto *ifStmt = dynamic_cast<const rail::ast::IfStmt *>(stmt.get()))
                {
                    collectBlockLocalSymbols(ifStmt->thenBlock.get(), nullptr, flat);
                    if (ifStmt->elseBranch)
                    {
                        if (const auto *elseBlock = dynamic_cast<const rail::ast::BlockStmt *>(ifStmt->elseBranch.get()))
                            collectBlockLocalSymbols(elseBlock, nullptr, flat);
                    }
                    continue;
                }

                if (const auto *whileStmt = dynamic_cast<const rail::ast::WhileStmt *>(stmt.get()))
                {
                    collectBlockLocalSymbols(whileStmt->body.get(), nullptr, flat);
                    continue;
                }

                if (const auto *doWhileStmt = dynamic_cast<const rail::ast::DoWhileStmt *>(stmt.get()))
                {
                    collectBlockLocalSymbols(doWhileStmt->body.get(), nullptr, flat);
                    continue;
                }

                if (const auto *forStmt = dynamic_cast<const rail::ast::ForStmt *>(stmt.get()))
                {
                    if (const auto *initVar = dynamic_cast<const rail::ast::VariableDeclStmt *>(forStmt->initializer.get()))
                    {
                        const auto detail = (initVar->isMutable ? std::string("let ") : std::string("const ")) + initVar->name + ": " + typeToString(initVar->type);
                        flat.push_back(makeSymbolRecord(initVar->name, initVar->name, {}, 13, initVar->location, initVar->name.size(), detail));
                    }
                    collectBlockLocalSymbols(forStmt->body.get(), nullptr, flat);
                    continue;
                }

                if (const auto *group = dynamic_cast<const rail::ast::DeclGroupStmt *>(stmt.get()))
                {
                    for (const auto &inner : group->statements)
                    {
                        if (const auto *innerVar = dynamic_cast<const rail::ast::VariableDeclStmt *>(inner.get()))
                        {
                            const auto detail = (innerVar->isMutable ? std::string("let ") : std::string("const ")) + innerVar->name + ": " + typeToString(innerVar->type);
                            flat.push_back(makeSymbolRecord(innerVar->name, innerVar->name, {}, 13, innerVar->location, innerVar->name.size(), detail));
                        }
                    }
                }
            }
        }

        void collectSymbols(const rail::ast::Program &program,
                            const std::string &currentFile,
                            const std::string &source,
                            std::vector<DocumentSymbol> *symbols,
                            std::vector<SymbolRecord> &flat,
                            bool collectLocals)
        {
            auto moduleNameForFile = [&](const std::string &file) -> std::string
            {
                if (const auto it = program.imports.moduleNamesByFile.find(file); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                return {};
            };

            for (const auto &decl : program.declarations)
            {
                if (const auto *fn = dynamic_cast<const rail::ast::FunctionDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(fn->isPrivate, fn->location.file, currentFile))
                        continue;

                    const auto moduleName = moduleNameForFile(fn->location.file);
                    const auto nameParts = splitQualifiedName(fn->name);
                    const auto symbolName = nameParts.leaf.empty() ? fn->name : nameParts.leaf;
                    const auto containerName = qualifyWithModule(moduleName, nameParts.owner);
                    const auto qualifiedName = [&]() -> std::string
                    {
                        if (nameParts.owner.empty())
                            return qualifyWithModule(moduleName, symbolName);
                        if (containerName.empty())
                            return fn->name;
                        return containerName + "::" + symbolName;
                    }();

                    auto symbol = makeDocSymbol(symbolName, 12, identifierLocationNear(fn->location.file, source, fn->location, symbolName), symbolName.size(), functionDetail(*fn));
                    if (collectLocals)
                    {
                        for (const auto &parameter : fn->parameters)
                            flat.push_back(makeSymbolRecord(parameter.name, parameter.name, qualifiedName, 13, parameter.location, parameter.name.size(), typeToString(parameter.type)));
                        collectBlockLocalSymbols(fn->body.get(), symbols != nullptr ? &symbol.children : nullptr, flat);
                    }
                    if (symbols != nullptr)
                        symbols->push_back(symbol);
                    flat.push_back(makeSymbolRecord(symbolName, qualifiedName, containerName, 12, identifierLocationNear(fn->location.file, source, fn->location, symbolName), symbolName.size(), functionDetail(*fn), extractLeadingDocComment(source, fn->location)));
                }
                else if (const auto *global = dynamic_cast<const rail::ast::GlobalVarDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(global->isPrivate, global->location.file, currentFile))
                        continue;
                    const auto qualifiedName = qualifyWithModule(moduleNameForFile(global->location.file), global->name);
                    const auto detail = (global->isMutable ? std::string("let ") : std::string("const ")) + global->name + ": " + typeToString(global->type);
                    if (symbols != nullptr)
                        symbols->push_back(makeDocSymbol(global->name, 13, identifierLocationNear(global->location.file, source, global->location, global->name), global->name.size(), detail));
                    flat.push_back(makeSymbolRecord(global->name, qualifiedName, {}, 13, identifierLocationNear(global->location.file, source, global->location, global->name), global->name.size(), detail, extractLeadingDocComment(source, global->location)));
                }
                else if (const auto *klass = dynamic_cast<const rail::ast::ClassDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(klass->isPrivate, klass->location.file, currentFile))
                        continue;
                    const auto classQualifiedName = qualifyWithModule(moduleNameForFile(klass->location.file), klass->name);
                    const auto classDetail = (annotationPrefix(klass->annotations).empty() ? std::string{} : annotationPrefix(klass->annotations) + " ") + std::string("struct ") + klass->name;
                    auto symbol = makeDocSymbol(klass->name, 5, identifierLocationNear(klass->location.file, source, klass->location, klass->name), klass->name.size(), classDetail);
                    for (const auto &field : klass->fields)
                    {
                        if (!visibleFromCurrentFile(field.isPrivate, field.location.file, currentFile))
                            continue;
                        const auto qualifiedName = classQualifiedName + "::" + field.name;
                        symbol.children.push_back(makeDocSymbol(field.name, 8, field.location, field.name.size(), typeToString(field.type)));
                        flat.push_back(makeSymbolRecord(field.name, qualifiedName, classQualifiedName, 8, field.location, field.name.size(), typeToString(field.type), extractLeadingDocComment(source, field.location)));
                    }
                    for (const auto &method : klass->methods)
                    {
                        if (!visibleFromCurrentFile(method.isPrivate, method.location.file, currentFile))
                            continue;
                        const auto qualifiedName = classQualifiedName + "::" + method.name;
                        const auto methodLocation = identifierLocationNear(method.location.file, source, method.location, method.name);
                        symbol.children.push_back(makeDocSymbol(method.name, method.isStatic ? 6 : 12, methodLocation, method.name.size(), methodDetail(method)));
                        flat.push_back(makeSymbolRecord(method.name, qualifiedName, classQualifiedName, method.isStatic ? 6 : 12, methodLocation, method.name.size(), methodDetail(method), extractLeadingDocComment(source, method.location)));
                        if (collectLocals)
                        {
                            if (!method.isStatic)
                                flat.push_back(makeSymbolRecord("self", qualifiedName + "::self", qualifiedName, 13, methodLocation, 4, classQualifiedName));
                            for (const auto &parameter : method.parameters)
                                flat.push_back(makeSymbolRecord(parameter.name, parameter.name, qualifiedName, 13, parameter.location, parameter.name.size(), typeToString(parameter.type)));
                            collectBlockLocalSymbols(method.body.get(), nullptr, flat);
                        }
                    }
                    if (symbols != nullptr)
                        symbols->push_back(symbol);
                    flat.push_back(makeSymbolRecord(klass->name, classQualifiedName, {}, 5, identifierLocationNear(klass->location.file, source, klass->location, klass->name), klass->name.size(), classDetail, extractLeadingDocComment(source, klass->location)));
                }
                else if (const auto *templ = dynamic_cast<const rail::ast::TypeTemplateDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(templ->isPrivate, templ->location.file, currentFile))
                        continue;
                    const auto templateQualifiedName = qualifyWithModule(moduleNameForFile(templ->location.file), templ->name);
                    const auto templateDetail = (annotationPrefix(templ->annotations).empty() ? std::string{} : annotationPrefix(templ->annotations) + " ") + std::string("struct ") + templ->name;
                    auto symbol = makeDocSymbol(templ->name, 23, identifierLocationNear(templ->location.file, source, templ->location, templ->name), templ->name.size(), templateDetail);
                    for (const auto &field : templ->fields)
                    {
                        if (!visibleFromCurrentFile(field.isPrivate, field.location.file, currentFile))
                            continue;
                        const auto qualifiedName = templateQualifiedName + "::" + field.name;
                        symbol.children.push_back(makeDocSymbol(field.name, 8, field.location, field.name.size(), typeToString(field.type)));
                        flat.push_back(makeSymbolRecord(field.name, qualifiedName, templateQualifiedName, 8, field.location, field.name.size(), typeToString(field.type), extractLeadingDocComment(source, field.location)));
                    }
                    for (const auto &method : templ->methods)
                    {
                        if (!visibleFromCurrentFile(method.isPrivate, method.location.file, currentFile))
                            continue;
                        const auto qualifiedName = templateQualifiedName + "::" + method.name;
                        const auto methodLocation = identifierLocationNear(method.location.file, source, method.location, method.name);
                        symbol.children.push_back(makeDocSymbol(method.name, method.isStatic ? 6 : 12, methodLocation, method.name.size(), methodDetail(method)));
                        flat.push_back(makeSymbolRecord(method.name, qualifiedName, templateQualifiedName, method.isStatic ? 6 : 12, methodLocation, method.name.size(), methodDetail(method), extractLeadingDocComment(source, method.location)));
                        if (collectLocals)
                        {
                            if (!method.isStatic)
                                flat.push_back(makeSymbolRecord("self", qualifiedName + "::self", qualifiedName, 13, methodLocation, 4, templateQualifiedName));
                            for (const auto &parameter : method.parameters)
                                flat.push_back(makeSymbolRecord(parameter.name, parameter.name, qualifiedName, 13, parameter.location, parameter.name.size(), typeToString(parameter.type)));
                            collectBlockLocalSymbols(method.body.get(), nullptr, flat);
                        }
                    }
                    if (symbols != nullptr)
                        symbols->push_back(symbol);
                    flat.push_back(makeSymbolRecord(templ->name, templateQualifiedName, {}, 23, identifierLocationNear(templ->location.file, source, templ->location, templ->name), templ->name.size(), templateDetail, extractLeadingDocComment(source, templ->location)));
                }
                else if (const auto *alias = dynamic_cast<const rail::ast::TypeAliasDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(alias->isPrivate, alias->location.file, currentFile))
                        continue;
                    const auto qualifiedName = qualifyWithModule(moduleNameForFile(alias->location.file), alias->name);
                    const auto detail = typeToString(alias->targetType);
                    if (symbols != nullptr)
                        symbols->push_back(makeDocSymbol(alias->name, 26, identifierLocationNear(alias->location.file, source, alias->location, alias->name), alias->name.size(), detail));
                    flat.push_back(makeSymbolRecord(alias->name, qualifiedName, {}, 26, identifierLocationNear(alias->location.file, source, alias->location, alias->name), alias->name.size(), detail, extractLeadingDocComment(source, alias->location)));
                }
                else if (const auto *enm = dynamic_cast<const rail::ast::EnumDecl *>(decl.get()))
                {
                    if (!visibleFromCurrentFile(enm->isPrivate, enm->location.file, currentFile))
                        continue;
                    const auto enumQualifiedName = qualifyWithModule(moduleNameForFile(enm->location.file), enm->name);
                    auto symbol = makeDocSymbol(enm->name, 10, identifierLocationNear(enm->location.file, source, enm->location, enm->name), enm->name.size(), "enum");
                    for (const auto &item : enm->items)
                    {
                        const auto qualifiedName = enumQualifiedName + "::" + item.name;
                        symbol.children.push_back(makeDocSymbol(item.name, 22, item.location, item.name.size(), "enum item"));
                        flat.push_back(makeSymbolRecord(item.name, qualifiedName, enumQualifiedName, 22, item.location, item.name.size(), "enum item", extractLeadingDocComment(source, item.location)));
                    }
                    if (symbols != nullptr)
                        symbols->push_back(symbol);
                    flat.push_back(makeSymbolRecord(enm->name, enumQualifiedName, {}, 10, identifierLocationNear(enm->location.file, source, enm->location, enm->name), enm->name.size(), "enum", extractLeadingDocComment(source, enm->location)));
                }
            }

            std::unordered_set<std::string> seenModules;
            for (const auto &[moduleFile, moduleName] : program.imports.moduleNamesByFile)
            {
                if (moduleName.empty() || !seenModules.insert(moduleName).second)
                    continue;
                const auto syntheticLocation = syntheticLocationForFile(moduleFile.empty() ? currentFile : moduleFile);
                flat.push_back(makeSymbolRecord(moduleName, moduleName, {}, 2, syntheticLocation, std::max<std::size_t>(moduleName.size(), 1), std::string("module ") + moduleName));

                std::size_t split = 0;
                while ((split = moduleName.find("::", split)) != std::string::npos)
                {
                    const auto prefix = moduleName.substr(0, split);
                    if (!prefix.empty() && seenModules.insert(prefix).second)
                        flat.push_back(makeSymbolRecord(prefix, prefix, {}, 2, syntheticLocation, std::max<std::size_t>(prefix.size(), 1), std::string("namespace ") + prefix));
                    split += 2;
                }
            }
        }

        void collectTraitSymbolsFromSource(const rail::ast::Program &program,
                                         const std::string &currentFile,
                                         const std::string &filePath,
                                         const std::string &source,
                                         std::vector<DocumentSymbol> &symbols,
                                         std::vector<SymbolRecord> &flat)
        {
            if (source.empty())
                return;

            const auto moduleName = [&]() -> std::string
            {
                if (const auto it = program.imports.moduleNamesByFile.find(filePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                return {};
            }();

            static const std::regex traitRegex(R"((^|\n)([ \t]*)(pub\s+)?trait\s+([A-Za-z_][A-Za-z0-9_]*)(?:<[^{}\n]*>)?\s*\{)");
            for (std::sregex_iterator it(source.begin(), source.end(), traitRegex), end; it != end; ++it)
            {
                const bool isPublic = (*it)[3].matched;
                if (!visibleFromCurrentFile(!isPublic, filePath, currentFile))
                    continue;

                const auto traitName = (*it)[4].str();
                const auto absoluteMatchStart = static_cast<std::size_t>((*it).position(0));
                const auto absoluteOpenBrace = absoluteMatchStart + static_cast<std::size_t>((*it).length(0) - 1);
                const auto closeBrace = findMatchingBrace(source, absoluteOpenBrace);
                if (closeBrace == std::string::npos)
                    continue;

                const auto nameOffset = absoluteMatchStart + static_cast<std::size_t>((*it).str(0).rfind(traitName));
                const auto traitLocation = sourceLocationAtOffset(filePath, source, nameOffset);
                const auto traitQualifiedName = qualifyWithModule(moduleName, traitName);
                auto symbol = makeDocSymbol(traitName, 11, traitLocation, traitName.size(), "trait");
                flat.push_back(makeSymbolRecord(traitName, traitQualifiedName, {}, 11, traitLocation, traitName.size(), "trait", extractLeadingDocComment(source, traitLocation)));

                const auto body = source.substr(absoluteOpenBrace + 1, closeBrace - absoluteOpenBrace - 1);
                static const std::regex methodRegex(R"((^|\n)([ \t]*)(?:pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()");
                for (std::sregex_iterator mit(body.begin(), body.end(), methodRegex), mend; mit != mend; ++mit)
                {
                    const auto methodName = (*mit)[3].str();
                    const auto methodOffset = absoluteOpenBrace + 1 + static_cast<std::size_t>((*mit).position(0) + (*mit).str(0).rfind(methodName));
                    const auto methodLocation = sourceLocationAtOffset(filePath, source, methodOffset);
                    const auto methodQualifiedName = traitQualifiedName.empty() ? (traitName + "::" + methodName)
                                                                                : (traitQualifiedName + "::" + methodName);
                    symbol.children.push_back(makeDocSymbol(methodName, 6, methodLocation, methodName.size(), "trait method"));
                    flat.push_back(makeSymbolRecord(methodName, methodQualifiedName, traitQualifiedName, 6, methodLocation, methodName.size(), "trait method", extractLeadingDocComment(source, methodLocation)));
                }

                symbols.push_back(std::move(symbol));
            }
        }


        std::vector<CompletionItem> buildCompletions(const std::vector<SymbolRecord> &flatSymbols);

        void collectImplSymbolsFromSource(const rail::ast::Program &program,
                                          const std::string &currentFile,
                                          const std::string &filePath,
                                          const std::string &source,
                                          std::vector<DocumentSymbol> *symbols,
                                          std::vector<SymbolRecord> &flat,
                                          bool collectLocals)
        {
            (void)collectLocals;
            if (source.empty())
                return;

            const auto moduleName = [&]() -> std::string
            {
                if (const auto it = program.imports.moduleNamesByFile.find(filePath); it != program.imports.moduleNamesByFile.end())
                    return it->second;
                return {};
            }();

            static const std::regex implRegex(R"((^|\n)([ \t]*)(pub\s+)?impl\s+([A-Za-z_][A-Za-z0-9_:<>*]*)(?:\s+for\s+([A-Za-z_][A-Za-z0-9_:<>*]*))?\s*\{)");
            static const std::regex methodRegex(R"((^|\n)([ \t]*)(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()");

            for (std::sregex_iterator it(source.begin(), source.end(), implRegex), end; it != end; ++it)
            {
                const bool isPublic = (*it)[3].matched;
                if (!visibleFromCurrentFile(!isPublic, filePath, currentFile))
                    continue;

                const auto traitOrType = trimCopy((*it)[4].str());
                const auto targetType = (*it)[5].matched ? trimCopy((*it)[5].str()) : traitOrType;
                const auto traitName = (*it)[5].matched ? trimCopy((*it)[4].str()) : std::string{};
                const auto absoluteMatchStart = static_cast<std::size_t>((*it).position(0));
                const auto absoluteOpenBrace = absoluteMatchStart + static_cast<std::size_t>((*it).length(0) - 1);
                const auto closeBrace = findMatchingBrace(source, absoluteOpenBrace);
                if (closeBrace == std::string::npos)
                    continue;

                const auto body = source.substr(absoluteOpenBrace + 1, closeBrace - absoluteOpenBrace - 1);
                for (std::sregex_iterator mit(body.begin(), body.end(), methodRegex), mend; mit != mend; ++mit)
                {
                    const bool methodIsPublic = (*mit)[3].matched;
                    if (!visibleFromCurrentFile(!methodIsPublic, filePath, currentFile))
                        continue;

                    const auto methodName = (*mit)[4].str();
                    const auto methodOffset = absoluteOpenBrace + 1 + static_cast<std::size_t>((*mit).position(0) + (*mit).str(0).rfind(methodName));
                    const auto methodLocation = sourceLocationAtOffset(filePath, source, methodOffset);
                    const auto qualifiedTarget = qualifyWithModule(moduleName, targetType);

                    std::string detail = traitName.empty() ? ("impl method for " + targetType)
                                                           : ("trait method from " + traitName + " for " + targetType);
                    std::string qualifiedName;
                    if (!traitName.empty())
                    {
                        const auto qualifiedTrait = qualifyWithModule(moduleName, traitName);
                        qualifiedName = (qualifiedTrait.empty() ? traitName : qualifiedTrait) + "::" + targetType + "::" + methodName;
                    }
                    else if (!qualifiedTarget.empty())
                    {
                        qualifiedName = qualifiedTarget + "::" + methodName;
                    }
                    else
                    {
                        qualifiedName = targetType + "::" + methodName;
                    }

                    flat.push_back(makeSymbolRecord(methodName,
                                                    qualifiedName,
                                                    qualifiedTarget.empty() ? targetType : qualifiedTarget,
                                                    6,
                                                    methodLocation,
                                                    methodName.size(),
                                                    detail,
                                                    extractLeadingDocComment(source, methodLocation)));
                    if (symbols != nullptr)
                        symbols->push_back(makeDocSymbol(methodName, 6, methodLocation, methodName.size(), detail));
                }
            }
        }

        void collectShallowSymbolsFromSource(const std::string &currentFile,
                                             const std::string &filePath,
                                             const std::string &source,
                                             std::vector<DocumentSymbol> *symbols,
                                             std::vector<SymbolRecord> &flat)
        {
            if (source.empty())
                return;

            std::string moduleName;
            if (std::smatch moduleMatch;
                std::regex_search(source, moduleMatch, std::regex(R"((^|\n)[ \t]*module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;)") ))
            {
                moduleName = moduleMatch[2].str();
                flat.push_back(makeSymbolRecord(moduleName, moduleName, {}, 2, syntheticLocationForFile(filePath), std::max<std::size_t>(moduleName.size(), 1), "module " + moduleName));
            }

            static const std::regex fnRegex(R"((^|\n)([ \t]*)(pub\s+)?fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()");
            for (std::sregex_iterator it(source.begin(), source.end(), fnRegex), end; it != end; ++it)
            {
                const bool isPublic = (*it)[3].matched;
                if (!visibleFromCurrentFile(!isPublic, filePath, currentFile))
                    continue;
                const auto name = (*it)[4].str();
                const auto absolute = static_cast<std::size_t>((*it).position(0) + (*it).str(0).rfind(name));
                const auto location = sourceLocationAtOffset(filePath, source, absolute);
                const auto qualifiedName = qualifyWithModule(moduleName, name);
                flat.push_back(makeSymbolRecord(name, qualifiedName, {}, 12, location, name.size(), "fn " + name, extractLeadingDocComment(source, location)));
                if (symbols != nullptr)
                    symbols->push_back(makeDocSymbol(name, 12, location, name.size(), "fn"));
            }
        }

        DocumentAnalysis buildLooseAnalysis(const std::string &currentFile,
                                            const std::string &filePath,
                                            const std::string &source,
                                            bool collectLocals)
        {
            DocumentAnalysis analysis;

            AnalysisConfig config;
            config.projectRoot = std::filesystem::path(filePath).parent_path().string();
            auto frontEnd = runCompilerFrontEnd(filePath, source, config);
            analysis.dependencyFiles = frontEnd.dependencyFiles;
            if (analysis.dependencyFiles.empty())
                analysis.dependencyFiles.push_back(filePath);

            for (const auto &captured : frontEnd.diagnostics)
                analysis.diagnostics.push_back(toLspDiagnostic(captured));

            if (frontEnd.program)
            {
                collectSymbols(*frontEnd.program, currentFile, source, &analysis.documentSymbols, analysis.flatSymbols, collectLocals);
                collectTraitSymbolsFromSource(*frontEnd.program, currentFile, filePath, source, analysis.documentSymbols, analysis.flatSymbols);
                collectImplSymbolsFromSource(*frontEnd.program, currentFile, filePath, source, &analysis.documentSymbols, analysis.flatSymbols, collectLocals);
            }
            else
            {
                collectShallowSymbolsFromSource(currentFile, filePath, source, &analysis.documentSymbols, analysis.flatSymbols);
            }

            analysis.completions = buildCompletions(analysis.flatSymbols);
            return analysis;
        }

        std::vector<CompletionItem> buildCompletions(const std::vector<SymbolRecord> &flatSymbols)
        {
            std::vector<CompletionItem> items;
            items.reserve(24 + flatSymbols.size());

            std::unordered_set<std::string> seen;
            auto appendUniqueKeyword = [&](const char *label)
            {
                if (seen.insert(label).second)
                    items.push_back(makeKeywordCompletion(label));
            };

            for (const char *label : {
                     "module", "use", "using", "namespace", "fn", "let", "const",
                     "if", "else", "while", "for", "in",
                     "return", "break", "continue",

                     "struct", "trait", "impl", "enum", "pub", "extern",

                     R"(#[inline])",
                     R"(#[entry])",
                     R"(#[link("gtk4")])",
                     R"(#[deprecated("message")])",
                     R"(#[experimental])",
                     R"(#[warning("id", "message")])",

                     R"(#[safe])",
                     R"(#[unsafe])",
                     R"(#[strict_return])",

                     R"(#[todo("note")])",
                     R"(#[review("note")])",
                     R"(#[audit("note")])",
                     R"(#[notice("note")])",

                     R"(#[trace("tag")])",

                     R"(#[cold])",
                     R"(#[pure])",
                     R"(#[align(16)])",
                     R"(#[pack(1)])",
                     R"(#[layout("C")])",
                     R"(#[thread_local])",
                     R"(#[no_init])",

                     R"(#[pinned])",
                     R"(#[readonly])",
                     R"(#[writeonly])",

                     R"(#[section("name")])",
                     R"(#[export("name")])",
                     R"(#[alias("name")])",

                     R"(#[calling_conv("c")])",
                     R"(#[target("x86_64")])",
                     R"(#[optimize("speed")])",
                     R"(#[since("1.0.0")])",
                     R"(#[feature("name")])",

                     R"(#[default("value")])",
                     R"(#[range(0, 10)])",
                     R"(#[clamp(0, 10)])",
                     R"(#[intrinsic("rail.system.syscall3")])",
                     R"(#[builtin("sizeOf")])"})
            {
                appendUniqueKeyword(label);
            }

            for (const auto &symbol : flatSymbols)
            {
                if (!seen.insert(symbol.name).second)
                    continue;
                appendCompletion(items, symbol);
            }
            return items;
        }
    } // namespace

    DocumentAnalysis analyzeLooseSource(const std::string &currentFile,
                                        const std::string &filePath,
                                        const std::string &source,
                                        bool collectLocals)
    {
        return buildLooseAnalysis(currentFile, filePath, source, collectLocals);
    }

    DocumentAnalysis analyzeDocument(const std::string &filePath,
                                     const std::string &source,
                                     const AnalysisConfig &config)
    {
        DocumentAnalysis analysis;
        auto frontEnd = runCompilerFrontEnd(filePath, source, config);
        analysis.dependencyFiles = frontEnd.dependencyFiles;
        if (analysis.dependencyFiles.empty())
            analysis.dependencyFiles.push_back(filePath);

        for (const auto &captured : frontEnd.diagnostics)
            analysis.diagnostics.push_back(toLspDiagnostic(captured));

        if (frontEnd.program)
        {
            collectSymbols(*frontEnd.program, filePath, source, &analysis.documentSymbols, analysis.flatSymbols, true);
            collectTraitSymbolsFromSource(*frontEnd.program, filePath, filePath, source, analysis.documentSymbols, analysis.flatSymbols);
            collectImplSymbolsFromSource(*frontEnd.program, filePath, filePath, source, &analysis.documentSymbols, analysis.flatSymbols, true);
        }
        else
        {
            collectShallowSymbolsFromSource(filePath, filePath, source, &analysis.documentSymbols, analysis.flatSymbols);
        }

        analysis.completions = buildCompletions(analysis.flatSymbols);
        return analysis;
    }

    std::string wordAt(const std::string &source, const Position &position)
    {
        int currentLine = 0;
        std::size_t offset = 0;
        while (offset < source.size() && currentLine < position.line)
        {
            if (source[offset++] == '\n')
                ++currentLine;
        }
        if (source.empty())
            return {};
        offset += static_cast<std::size_t>(position.character);
        if (offset >= source.size())
            offset = source.size() - 1;

        auto isWord = [](char ch)
        {
            return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
        };
        auto isQualifiedWordChar = [&](std::size_t index)
        {
            if (index >= source.size())
                return false;
            if (isWord(source[index]))
                return true;
            return source[index] == ':';
        };

        if (!isQualifiedWordChar(offset) && offset > 0 && isQualifiedWordChar(offset - 1))
            --offset;
        if (!isQualifiedWordChar(offset))
            return {};

        std::size_t begin = offset;
        while (begin > 0 && isQualifiedWordChar(begin - 1))
            --begin;
        std::size_t end = offset;
        while (end < source.size() && isQualifiedWordChar(end))
            ++end;
        if (begin == end)
            return {};

        std::string token = source.substr(begin, end - begin);
        while (token.size() >= 2 && token.front() == ':' && token[1] == ':')
            token.erase(0, 2);
        while (token.size() >= 2 && token[token.size() - 2] == ':' && token.back() == ':')
            token.erase(token.size() - 2);
        return token;
    }

    std::vector<Location> findReferences(const DocumentAnalysis &analysis,
                                         const std::string &symbol)
    {
        std::vector<Location> references;
        if (symbol.empty())
            return references;

        const auto split = symbol.rfind("::");
        const std::string leaf = split == std::string::npos ? symbol : symbol.substr(split + 2);

        std::unordered_set<std::string> seen;
        for (const auto &path : analysis.dependencyFiles)
        {
            if (!seen.insert(path).second)
                continue;

            const auto text = lspReadFileText(path);
            if (text.empty())
                continue;

            try
            {
                rail::frontend::Lexer lexer(path, text);
                auto tokens = lexer.tokenize();
                for (const auto &token : tokens)
                {
                    if (token.kind == rail::frontend::TokenKind::Identifier && token.lexeme == leaf)
                        references.push_back(Location{filePathToUri(path), makeRange(token.location, token.lexeme.size())});
                }
            }
            catch (...)
            {
            }
        }
        return references;
    }

    [[nodiscard]] std::optional<Location> findNearestLocalDefinitionInSource(const std::string &filePath,
                                                                             const std::string &source,
                                                                             const std::string &symbol,
                                                                             const Position &position)
    {
        if (symbol.empty() || source.empty())
            return std::nullopt;
        try
        {
            rail::frontend::Lexer lexer(filePath, source);
            auto tokens = lexer.tokenize();
            const auto cursorLine = static_cast<std::size_t>(position.line + 1);
            const auto cursorColumn = static_cast<std::size_t>(position.character + 1);
            std::optional<Location> best;
            auto beforeCursor = [&](const rail::core::SourceLocation &loc) -> bool
            {
                return loc.line < cursorLine || (loc.line == cursorLine && loc.column <= cursorColumn);
            };
            auto better = [&](const rail::core::SourceLocation &lhs, const rail::core::SourceLocation &rhs) -> bool
            {
                return lhs.line > rhs.line || (lhs.line == rhs.line && lhs.column > rhs.column);
            };
            auto consider = [&](const rail::core::SourceLocation &loc, std::size_t len)
            {
                if (!beforeCursor(loc))
                    return;
                const auto candidate = Location{filePathToUri(filePath), makeRange(loc, len)};
                if (!best.has_value() || better(loc, rail::core::SourceLocation{filePath, static_cast<std::size_t>(best->range.start.line + 1), static_cast<std::size_t>(best->range.start.character + 1)}))
                    best = candidate;
            };

            bool awaitingParams = false;
            int paramDepth = 0;
            for (std::size_t i = 0; i < tokens.size(); ++i)
            {
                const auto &tok = tokens[i];
                if (!beforeCursor(tok.location))
                    break;

                if (tok.kind == rail::frontend::TokenKind::KwLet || tok.kind == rail::frontend::TokenKind::KwConst || tok.kind == rail::frontend::TokenKind::KwFn)
                {
                    if (i + 1 < tokens.size())
                    {
                        const auto &next = tokens[i + 1];
                        if (next.kind == rail::frontend::TokenKind::Identifier && next.lexeme == symbol)
                            consider(next.location, next.lexeme.size());
                    }
                    if (tok.kind == rail::frontend::TokenKind::KwFn)
                        awaitingParams = true;
                }

                if (awaitingParams && tok.kind == rail::frontend::TokenKind::LParen)
                {
                    awaitingParams = false;
                    paramDepth = 1;
                    continue;
                }

                if (paramDepth > 0)
                {
                    if (tok.kind == rail::frontend::TokenKind::LParen)
                    {
                        ++paramDepth;
                    }
                    else if (tok.kind == rail::frontend::TokenKind::RParen)
                    {
                        --paramDepth;
                        continue;
                    }

                    if (paramDepth == 1)
                    {
                        if (symbol == "self" && tok.kind == rail::frontend::TokenKind::KwSelf)
                            consider(tok.location, 4);
                        else if (tok.kind == rail::frontend::TokenKind::Identifier && tok.lexeme == symbol)
                        {
                            if (i + 1 < tokens.size() && tokens[i + 1].kind == rail::frontend::TokenKind::Colon)
                                consider(tok.location, tok.lexeme.size());
                        }
                    }
                }
            }
            return best;
        }
        catch (...)
        {
            return std::nullopt;
        }
    }

    std::vector<Location> findDefinition(const DocumentAnalysis &analysis,
                                         const std::string &symbol,
                                         const std::string &filePath,
                                         const std::string *source,
                                         const Position *position)
    {
        std::vector<Location> exactLocations;
        std::vector<Location> fallbackLocations;
        if (symbol.empty())
            return exactLocations;

        if (position != nullptr && source != nullptr && !filePath.empty())
        {
            if (const auto local = findNearestLocalDefinitionInSource(filePath, *source, symbol, *position); local.has_value())
                return {*local};
        }

        auto beforeCursor = [&](const Range &range) -> bool
        {
            if (position == nullptr)
                return true;
            return range.start.line < position->line ||
                   (range.start.line == position->line && range.start.character <= position->character);
        };

        auto closerSameFile = [&](const SymbolRecord &lhs, const SymbolRecord &rhs) -> bool
        {
            const bool lhsSameFile = !filePath.empty() && lhs.filePath == filePath;
            const bool rhsSameFile = !filePath.empty() && rhs.filePath == filePath;
            if (lhsSameFile != rhsSameFile)
                return lhsSameFile;
            const bool lhsBefore = beforeCursor(lhs.selectionRange);
            const bool rhsBefore = beforeCursor(rhs.selectionRange);
            if (lhsBefore != rhsBefore)
                return lhsBefore;
            if (lhs.selectionRange.start.line != rhs.selectionRange.start.line)
                return lhs.selectionRange.start.line > rhs.selectionRange.start.line;
            return lhs.selectionRange.start.character > rhs.selectionRange.start.character;
        };

        std::unordered_set<std::string> exactSeen;
        std::unordered_set<std::string> fallbackSeen;
        const auto split = symbol.rfind("::");
        const std::string leaf = split == std::string::npos ? symbol : symbol.substr(split + 2);
        const SymbolRecord *bestExact = nullptr;
        const SymbolRecord *bestFallback = nullptr;

        for (const auto &entry : analysis.flatSymbols)
        {
            const auto entryLeaf = lastQualifiedSegment(entry.name);
            const auto entryQualifiedLeaf = lastQualifiedSegment(entry.qualifiedName);
            const bool exactMatch = entry.qualifiedName == symbol || entry.name == symbol;
            const bool leafMatch = entry.name == leaf || entryLeaf == leaf || entry.qualifiedName == leaf || entryQualifiedLeaf == leaf;
            if (!exactMatch && !leafMatch)
                continue;

            const auto uri = filePathToUri(entry.filePath);
            const auto &targetRange = entry.selectionRange;
            const std::string key = uri + ":" + std::to_string(targetRange.start.line) + ":" + std::to_string(targetRange.start.character);

            if (exactMatch)
            {
                if (!exactSeen.insert(key).second)
                    continue;
                exactLocations.push_back(Location{uri, targetRange});
                if (bestExact == nullptr || closerSameFile(entry, *bestExact))
                    bestExact = &entry;
                continue;
            }

            if (!fallbackSeen.insert(key).second)
                continue;
            fallbackLocations.push_back(Location{uri, targetRange});
            if (bestFallback == nullptr || closerSameFile(entry, *bestFallback))
                bestFallback = &entry;
        }

        if (bestExact != nullptr)
            return {Location{filePathToUri(bestExact->filePath), bestExact->selectionRange}};
        if (!exactLocations.empty())
            return exactLocations;
        if (bestFallback != nullptr)
            return {Location{filePathToUri(bestFallback->filePath), bestFallback->selectionRange}};
        return fallbackLocations;
    }

    std::string hoverText(const DocumentAnalysis &analysis,
                          const std::string &symbol)
    {
        std::string out;
        std::unordered_set<std::string> seen;
        const auto leaf = lastQualifiedSegment(symbol);
        for (const auto &entry : analysis.flatSymbols)
        {
            if (entry.name != symbol && entry.qualifiedName != symbol && lastQualifiedSegment(entry.name) != leaf && lastQualifiedSegment(entry.qualifiedName) != leaf)
                continue;
            std::string line = entry.name;
            if (!entry.detail.empty())
                line += " : " + entry.detail;
            std::string block = line;
            if (!entry.documentation.empty())
                block += "\n" + entry.documentation;
            if (!seen.insert(block).second)
                continue;
            if (!out.empty())
                out += "\n\n";
            out += block;
        }
        return out;
    }
}
