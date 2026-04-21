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

#include "rail/lsp/server.hpp"

#include "rail/lsp/path_utils.hpp"
#include "rail/lsp/workspace_index.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rail::lsp
{
    namespace
    {
        constexpr int kTextDocumentSyncFull = 1;

        enum class CompletionMode
        {
            General,
            UseModule,
            UsingNamespace,
            NamespaceDeclaration,
            Qualified,
            Member
        };

        // Struct: CompletionContext
        // Area: language server integration and editor tooling.
        // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
        // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
        // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
        // This is documented in more than one line because local helper types often become maintenance anchors later.
        // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
        // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
        struct CompletionContext
        {
            CompletionMode mode{CompletionMode::General};
            std::string prefix;
            std::string qualifier;
            bool annotationContext{false};
            bool suppressCompletions{false};
        };

        struct AccessChainSegment
        {
            std::string text;
            std::size_t begin{0};
            std::size_t end{0};
        };

        struct AccessChain
        {
            std::vector<AccessChainSegment> segments;
            std::vector<std::string> separators;
            int activeSegment{-1};

            [[nodiscard]] bool empty() const
            {
                return segments.empty() || activeSegment < 0 || static_cast<std::size_t>(activeSegment) >= segments.size();
            }
        };


        // Function: nullValue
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
        llvm::json::Value nullValue()
        {
            return llvm::json::Value(nullptr);
        }

        // Function: requireString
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
        std::string requireString(const llvm::json::Object *object, llvm::StringRef key)
        {
            if (!object)
                return {};
            if (auto value = object->getString(key))
                return std::string(*value);
            return {};
        }

        // Function: documentPathFromUriOrFallback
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
        std::string documentPathFromUriOrFallback(const std::string &uri)
        {
            if (auto filePath = uriToFilePath(uri))
                return *filePath;
            if (!uri.empty())
                return uri;
            return std::filesystem::absolute(std::filesystem::path("untitled.rr")).string();
        }

        // Function: offsetFromPosition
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
        std::size_t offsetFromPosition(const std::string &text, const Position &position)
        {
            int currentLine = 0;
            std::size_t offset = 0;
            while (offset < text.size() && currentLine < position.line)
            {
                if (text[offset++] == '\n')
                    ++currentLine;
            }
            const auto requested = static_cast<std::size_t>(std::max(position.character, 0));
            return std::min(offset + requested, text.size());
        }

        // Function: isIdentifierChar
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
        bool isIdentifierChar(char ch)
        {
            const unsigned char uch = static_cast<unsigned char>(ch);
            return std::isalnum(uch) || ch == '_';
        }

        // Function: isQualifiedIdentifierChar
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
        bool isQualifiedIdentifierChar(char ch)
        {
            return isIdentifierChar(ch) || ch == ':';
        }

        // Struct: LineContextState
        // Area: language server integration and editor tooling.
        // This declaration defines a local data or behavior boundary used by the surrounding compiler subsystem.
        // Keep its role explicit so future work can understand why it exists without reconstructing intent from uses alone.
        // Changes here should preserve obvious invariants, ownership expectations, and the shape consumed by adjacent code.
        // This is documented in more than one line because local helper types often become maintenance anchors later.
        // Prefer keeping the representation direct and unsurprising so diagnostics, tooling, and lowering stay easy to reason about.
        // Review nearby helper code before changing layout or purpose, because those paths usually encode the real contract.
        struct LineContextState
        {
            bool insideString{false};
            bool insideComment{false};
            char stringDelimiter{'\0'};
            bool escapeNext{false};
        };

        // Function: scanLineContextState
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
        LineContextState scanLineContextState(const std::string &linePrefix)
        {
            LineContextState state;
            for (std::size_t i = 0; i < linePrefix.size(); ++i)
            {
                const char ch = linePrefix[i];
                if (state.insideComment)
                    break;
                if (state.insideString)
                {
                    if (state.escapeNext)
                    {
                        state.escapeNext = false;
                        continue;
                    }
                    if (ch == '\\')
                    {
                        state.escapeNext = true;
                        continue;
                    }
                    if (ch == state.stringDelimiter)
                    {
                        state.insideString = false;
                        state.stringDelimiter = '\0';
                    }
                    continue;
                }
                if (ch == '"' || ch == '\'')
                {
                    state.insideString = true;
                    state.stringDelimiter = ch;
                    continue;
                }
                if (ch == '/' && (i + 1) < linePrefix.size() && linePrefix[i + 1] == '/')
                {
                    state.insideComment = true;
                    break;
                }
            }
            return state;
        }

        bool annotationCompletionContextForLine(const std::string &linePrefix,
                                                std::string &prefix)
        {
            const auto state = scanLineContextState(linePrefix);
            if (state.insideComment || state.insideString)
                return false;

            const auto open = linePrefix.rfind("#[");
            if (open == std::string::npos)
                return false;

            const auto body = linePrefix.substr(open + 2);
            if (body.find(']') != std::string::npos || body.find('(') != std::string::npos)
                return false;

            prefix.clear();
            for (char ch : body)
            {
                if (!isIdentifierChar(ch))
                    return false;
                prefix.push_back(ch);
            }
            return true;
        }

        // Function: trim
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
        std::string trim(std::string text)
        {
            auto notSpace = [](unsigned char ch) { return !std::isspace(ch); };
            text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
            text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
            return text;
        }

        // Function: lowerCopy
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
        std::string lowerCopy(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch)
                           { return static_cast<char>(std::tolower(ch)); });
            return text;
        }

        // Function: parseTomlStringArrayValue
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
        std::vector<std::string> parseTomlStringArrayValue(const std::string &raw)
        {
            std::vector<std::string> items;
            const auto value = trim(raw);
            if (value.size() < 2 || value.front() != '[' || value.back() != ']')
                return items;

            static const std::regex quotedString(R"rail("((?:\\.|[^"\\])*)")rail");
            auto begin = std::sregex_iterator(value.begin(), value.end(), quotedString);
            auto end = std::sregex_iterator();
            for (auto it = begin; it != end; ++it)
                items.push_back((*it)[1].str());
            return items;
        }

        // Function: loadVoidImportPaths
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
        std::vector<std::string> loadVoidImportPaths(const std::filesystem::path &manifestPath)
        {
            std::ifstream input(manifestPath);
            if (!input)
                return {};

            std::string line;
            std::string currentSection;
            std::vector<std::string> rawPaths;
            while (std::getline(input, line))
            {
                const auto comment = line.find('#');
                if (comment != std::string::npos)
                    line.erase(comment);
                const auto cleaned = trim(line);
                if (cleaned.empty())
                    continue;
                if (cleaned.front() == '[' && cleaned.back() == ']')
                {
                    currentSection = trim(cleaned.substr(1, cleaned.size() - 2));
                    continue;
                }
                if (currentSection != "imports")
                    continue;
                const auto equals = cleaned.find('=');
                if (equals == std::string::npos)
                    continue;
                const auto key = trim(cleaned.substr(0, equals));
                if (key != "default" && key != "paths")
                    continue;
                const auto values = parseTomlStringArrayValue(cleaned.substr(equals + 1));
                rawPaths.insert(rawPaths.end(), values.begin(), values.end());
            }

            std::vector<std::string> resolved;
            std::unordered_set<std::string> seen;
            const auto baseDir = manifestPath.parent_path();
            for (auto entry : rawPaths)
            {
                entry = trim(entry);
                if (entry.empty())
                    continue;

                if (entry.size() >= 2 && entry.substr(entry.size() - 2) == "/*")
                    entry.erase(entry.size() - 2);

                std::filesystem::path resolvedPath = baseDir / entry;

                std::error_code ec;
                if (!std::filesystem::exists(resolvedPath, ec) && !resolvedPath.has_extension())
                {
                    auto railPath = resolvedPath;
                    railPath += ".rr";
                    if (std::filesystem::exists(railPath, ec))
                        resolvedPath = railPath;
                }

                resolvedPath = std::filesystem::weakly_canonical(resolvedPath, ec);
                if (ec)
                    resolvedPath = resolvedPath.lexically_normal();

                const auto text = resolvedPath.string();
                if (!text.empty() && seen.insert(text).second)
                    resolved.push_back(text);
            }

            return resolved;
        }

        // Function: findVoidManifest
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
        std::optional<std::filesystem::path> findVoidManifest(const std::filesystem::path &start)
        {
            auto current = start;
            std::error_code ec;
            while (!current.empty())
            {
                const auto candidate = current / "void.toml";
                if (std::filesystem::exists(candidate, ec))
                    return candidate;
                if (current == current.root_path())
                    break;
                current = current.parent_path();
            }
            return std::nullopt;
        }

        // Function: readFileText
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
        std::string readFileText(const std::string &path)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return {};
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        }

        // Function: normalizePath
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
        std::string normalizePath(const std::string &path)
        {
            if (path.empty())
                return {};
            std::error_code ec;
            auto normalized = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
            if (ec)
                normalized = std::filesystem::absolute(std::filesystem::path(path), ec).lexically_normal();
            return normalized.string();
        }

        // Function: extractDeclaredModuleName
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
        std::string extractDeclaredModuleName(const std::string &source)
        {
            static const std::regex moduleRegex(R"(^\s*module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;)", std::regex::multiline);
            std::smatch match;
            if (std::regex_search(source, match, moduleRegex))
                return match[1].str();
            return {};
        }

        std::string deriveModuleNameFromPath(const std::filesystem::path &path,
                                             const std::filesystem::path &root)
        {
            std::error_code ec;
            auto relative = root.empty() ? path.filename() : std::filesystem::relative(path, root, ec);
            if (ec || relative.empty())
                relative = path.filename();
            relative.replace_extension();
            std::string out;
            for (const auto &part : relative)
            {
                const auto piece = part.string();
                if (piece.empty() || piece == ".")
                    continue;
                if (!out.empty())
                    out += "::";
                out += piece;
            }
            return out;
        }

        // Function: namespacePrefixes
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
        std::vector<std::string> namespacePrefixes(const std::string &qualified)
        {
            std::vector<std::string> out;
            std::size_t pos = qualified.find("::");
            while (pos != std::string::npos)
            {
                out.push_back(qualified.substr(0, pos));
                pos = qualified.find("::", pos + 2);
            }
            return out;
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
        std::string lastQualifiedSegment(const std::string &qualified)
        {
            const auto pos = qualified.rfind("::");
            return pos == std::string::npos ? qualified : qualified.substr(pos + 2);
        }

        // Function: nextSegmentAfterQualifier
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
        std::string nextSegmentAfterQualifier(const std::string &qualified, const std::string &qualifier)
        {
            if (qualifier.empty())
                return qualified;
            if (qualified.rfind(qualifier, 0) != 0)
                return {};
            auto remainder = qualified.substr(qualifier.size());
            if (remainder.empty())
                return {};
            const auto pos = remainder.find("::");
            if (pos != std::string::npos)
                remainder.erase(pos);
            return remainder;
        }

        [[nodiscard]] bool isChainChar(char ch)
        {
            return isIdentifierChar(ch) || ch == ':' || ch == '.';
        }

        [[nodiscard]] std::string joinQualifiedSegments(const std::vector<AccessChainSegment> &segments,
                                                        std::size_t count)
        {
            std::string out;
            for (std::size_t i = 0; i < count && i < segments.size(); ++i)
            {
                if (!out.empty())
                    out += "::";
                out += segments[i].text;
            }
            return out;
        }

        [[nodiscard]] std::string trimCopy(std::string text)
        {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
                text.erase(text.begin());
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
                text.pop_back();
            return text;
        }

        [[nodiscard]] std::string extractBaseTypeName(const std::string &detail)
        {
            const auto trimmed = trimCopy(detail);
            if (trimmed.empty())
                return {};

            std::string out;
            bool started = false;
            for (const char ch : trimmed)
            {
                if (isIdentifierChar(ch) || ch == ':')
                {
                    out.push_back(ch);
                    started = true;
                    continue;
                }
                if (!started)
                    continue;
                break;
            }
            return out;
        }

        [[nodiscard]] bool containerMatchesTypeName(const std::string &containerName,
                                                    const std::string &typeName)
        {
            if (containerName.empty() || typeName.empty())
                return false;
            if (containerName == typeName)
                return true;
            return lastQualifiedSegment(containerName) == lastQualifiedSegment(typeName);
        }

        [[nodiscard]] AccessChain accessChainAt(const std::string &text,
                                                const Position &position)
        {
            AccessChain chain;
            if (text.empty())
                return chain;

            auto offset = offsetFromPosition(text, position);
            if (offset >= text.size())
                offset = text.size() - 1;

            auto segmentAt = [&](std::size_t probe) -> int
            {
                for (std::size_t i = 0; i < chain.segments.size(); ++i)
                {
                    const auto &segment = chain.segments[i];
                    if (probe >= segment.begin && probe < segment.end)
                        return static_cast<int>(i);
                }
                return -1;
            };

            if (!isChainChar(text[offset]))
            {
                if (offset > 0 && isChainChar(text[offset - 1]))
                    --offset;
                else
                    return chain;
            }

            std::size_t begin = offset;
            while (begin > 0 && isChainChar(text[begin - 1]))
                --begin;
            std::size_t end = offset;
            while (end < text.size() && isChainChar(text[end]))
                ++end;
            if (begin >= end)
                return chain;

            std::size_t i = begin;
            while (i < end)
            {
                if (!isIdentifierChar(text[i]))
                {
                    ++i;
                    continue;
                }

                const auto segmentBegin = i;
                while (i < end && isIdentifierChar(text[i]))
                    ++i;
                chain.segments.push_back(AccessChainSegment{text.substr(segmentBegin, i - segmentBegin), segmentBegin, i});

                if (i >= end)
                    break;
                if (text[i] == '.' )
                {
                    chain.separators.push_back(".");
                    ++i;
                    continue;
                }
                if ((i + 1) < end && text[i] == ':' && text[i + 1] == ':')
                {
                    chain.separators.push_back("::");
                    i += 2;
                    continue;
                }
                ++i;
            }

            if (chain.segments.empty())
                return chain;

            chain.activeSegment = segmentAt(offset);
            if (chain.activeSegment < 0 && offset > begin)
                chain.activeSegment = segmentAt(offset - 1);
            if (chain.activeSegment < 0 && offset + 1 < end)
                chain.activeSegment = segmentAt(offset + 1);
            return chain;
        }

        [[nodiscard]] const SymbolRecord *bestSymbolForName(const DocumentAnalysis &analysis,
                                                            const std::string &name,
                                                            const std::string &filePath,
                                                            const Position *position)
        {
            if (name.empty())
                return nullptr;

            auto beforeCursor = [&](const SymbolRecord &entry) -> bool
            {
                if (position == nullptr)
                    return true;
                return entry.selectionRange.start.line < position->line ||
                       (entry.selectionRange.start.line == position->line && entry.selectionRange.start.character <= position->character);
            };

            auto better = [&](const SymbolRecord &lhs, const SymbolRecord &rhs) -> bool
            {
                const bool lhsSameFile = !filePath.empty() && lhs.filePath == filePath;
                const bool rhsSameFile = !filePath.empty() && rhs.filePath == filePath;
                if (lhsSameFile != rhsSameFile)
                    return lhsSameFile;

                const bool lhsBefore = beforeCursor(lhs);
                const bool rhsBefore = beforeCursor(rhs);
                if (lhsBefore != rhsBefore)
                    return lhsBefore;

                if (lhs.selectionRange.start.line != rhs.selectionRange.start.line)
                    return lhs.selectionRange.start.line > rhs.selectionRange.start.line;
                return lhs.selectionRange.start.character > rhs.selectionRange.start.character;
            };

            const SymbolRecord *best = nullptr;
            for (const auto &entry : analysis.flatSymbols)
            {
                if (entry.name != name && entry.qualifiedName != name && lastQualifiedSegment(entry.qualifiedName) != name)
                    continue;
                if (best == nullptr || better(entry, *best))
                    best = &entry;
            }
            return best;
        }

        [[nodiscard]] const SymbolRecord *findMemberSymbolInType(const DocumentAnalysis &analysis,
                                                                 const std::string &typeName,
                                                                 const std::string &memberName)
        {
            if (typeName.empty() || memberName.empty())
                return nullptr;

            const SymbolRecord *best = nullptr;
            for (const auto &entry : analysis.flatSymbols)
            {
                if (entry.name != memberName)
                    continue;
                if (!containerMatchesTypeName(entry.containerName, typeName))
                    continue;
                if (best == nullptr || (!entry.qualifiedName.empty() && entry.qualifiedName.size() > best->qualifiedName.size()))
                    best = &entry;
            }
            return best;
        }

        [[nodiscard]] std::string resolveSymbolTypeName(const SymbolRecord *symbol)
        {
            if (symbol == nullptr)
                return {};
            if (symbol->kind == 5 || symbol->kind == 23)
                return !symbol->qualifiedName.empty() ? symbol->qualifiedName : symbol->name;
            if (const auto base = extractBaseTypeName(symbol->detail); !base.empty())
                return base;
            return {};
        }

        [[nodiscard]] std::string resolveOwnerTypeForChain(const DocumentAnalysis &analysis,
                                                           const AccessChain &chain,
                                                           std::size_t ownerSegmentCount,
                                                           const std::string &filePath,
                                                           const Position *position)
        {
            if (ownerSegmentCount == 0 || chain.segments.empty())
                return {};

            const auto *base = bestSymbolForName(analysis, chain.segments[0].text, filePath, position);
            std::string currentType = resolveSymbolTypeName(base);
            if (currentType.empty() && base != nullptr)
                currentType = !base->qualifiedName.empty() ? base->qualifiedName : base->name;

            for (std::size_t i = 1; i < ownerSegmentCount && i < chain.segments.size(); ++i)
            {
                if ((i - 1) >= chain.separators.size())
                    break;
                const auto &separator = chain.separators[i - 1];
                if (separator == "::")
                {
                    const auto *resolved = bestSymbolForName(analysis, joinQualifiedSegments(chain.segments, i + 1), filePath, position);
                    if (resolved != nullptr)
                    {
                        currentType = !resolved->qualifiedName.empty() ? resolved->qualifiedName : resolved->name;
                        continue;
                    }
                    currentType = chain.segments[i].text;
                    continue;
                }

                const auto *member = findMemberSymbolInType(analysis, currentType, chain.segments[i].text);
                if (member == nullptr)
                    return {};
                currentType = resolveSymbolTypeName(member);
                if (currentType.empty())
                    return {};
            }

            return currentType;
        }

        [[nodiscard]] std::string symbolForPosition(const DocumentAnalysis &analysis,
                                                    const std::string &filePath,
                                                    const std::string &source,
                                                    const Position &position)
        {
            const auto chain = accessChainAt(source, position);
            if (chain.empty())
                return wordAt(source, position);

            const auto active = static_cast<std::size_t>(chain.activeSegment);
            const auto &segment = chain.segments[active].text;
            if (active == 0)
            {
                if (const auto *resolved = bestSymbolForName(analysis, segment, filePath, &position); resolved != nullptr)
                    return !resolved->qualifiedName.empty() ? resolved->qualifiedName : resolved->name;
                return segment;
            }

            const auto &separator = chain.separators[active - 1];
            if (separator == "::")
            {
                auto qualifiedPrefix = joinQualifiedSegments(chain.segments, active);
                if (const auto *resolvedPrefix = bestSymbolForName(analysis, qualifiedPrefix, filePath, &position); resolvedPrefix != nullptr)
                    qualifiedPrefix = !resolvedPrefix->qualifiedName.empty() ? resolvedPrefix->qualifiedName : resolvedPrefix->name;
                return qualifiedPrefix.empty() ? segment : qualifiedPrefix + "::" + segment;
            }

            const auto ownerType = resolveOwnerTypeForChain(analysis, chain, active, filePath, &position);
            if (const auto *member = findMemberSymbolInType(analysis, ownerType, segment); member != nullptr)
                return !member->qualifiedName.empty() ? member->qualifiedName : member->name;
            return segment;
        }

        // Function: startsWithInsensitive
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
        bool startsWithInsensitive(const std::string &text, const std::string &prefix)
        {
            if (prefix.empty())
                return true;
            if (prefix.size() > text.size())
                return false;
            for (std::size_t i = 0; i < prefix.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(text[i])) != std::tolower(static_cast<unsigned char>(prefix[i])))
                    return false;
            }
            return true;
        }

        // Function: completionMatches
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
        bool completionMatches(const std::string &candidate, const std::string &prefix)
        {
            if (prefix.empty())
                return true;
            if (startsWithInsensitive(candidate, prefix))
                return true;
            const auto leaf = lastQualifiedSegment(candidate);
            return startsWithInsensitive(leaf, prefix);
        }

        // Function: normalizeCompletionKey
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
        std::string normalizeCompletionKey(const CompletionItem &item)
        {
            auto key = lowerCopy(item.label);
            key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char ch)
                                     { return std::isspace(ch); }),
                      key.end());
            return key;
        }

        // Function: completionContextFor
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
        CompletionContext completionContextFor(const std::string &text, const Position &position)
        {
            CompletionContext context;

            const auto offset = offsetFromPosition(text, position);
            const auto lineStart = text.rfind('\n', offset == 0 ? 0 : offset - 1);
            const auto begin = lineStart == std::string::npos ? 0 : lineStart + 1;
            const auto linePrefix = text.substr(begin, offset - begin);

            if (annotationCompletionContextForLine(linePrefix, context.prefix))
            {
                context.annotationContext = true;
                return context;
            }

            const auto lineState = scanLineContextState(linePrefix);
            if (lineState.insideComment || lineState.insideString)
            {
                context.suppressCompletions = true;
                return context;
            }

            std::smatch match;
            static const std::regex useDirective(R"(^\s*use\s+([A-Za-z0-9_:]*)$)");
            static const std::regex usingDirective(R"(^\s*using\s+([A-Za-z0-9_:]*)$)");
            static const std::regex namespaceDirective(R"(^\s*namespace\s+([A-Za-z0-9_:]*)$)");

            if (std::regex_match(linePrefix, match, useDirective))
            {
                context.mode = CompletionMode::UseModule;
                context.prefix = match[1].str();
                return context;
            }
            if (std::regex_match(linePrefix, match, usingDirective))
            {
                context.mode = CompletionMode::UsingNamespace;
                context.prefix = match[1].str();
                return context;
            }
            if (std::regex_match(linePrefix, match, namespaceDirective))
            {
                context.mode = CompletionMode::NamespaceDeclaration;
                context.prefix = match[1].str();
                return context;
            }

            std::size_t tokenBegin = offset;
            while (tokenBegin > 0 && isIdentifierChar(text[tokenBegin - 1]))
                --tokenBegin;
            const auto token = text.substr(tokenBegin, offset - tokenBegin);

            if (tokenBegin > 0 && text[tokenBegin - 1] == '.')
            {
                std::size_t receiverEnd = tokenBegin - 1;
                std::size_t receiverBegin = receiverEnd;
                while (receiverBegin > 0 && isChainChar(text[receiverBegin - 1]))
                    --receiverBegin;
                context.mode = CompletionMode::Member;
                context.qualifier = text.substr(receiverBegin, receiverEnd - receiverBegin);
                context.prefix = token;
                return context;
            }

            std::size_t qualifiedBegin = offset;
            while (qualifiedBegin > 0 && isQualifiedIdentifierChar(text[qualifiedBegin - 1]))
                --qualifiedBegin;
            const auto qualifiedToken = text.substr(qualifiedBegin, offset - qualifiedBegin);
            const auto split = qualifiedToken.rfind("::");
            if (split != std::string::npos)
            {
                context.mode = CompletionMode::Qualified;
                context.qualifier = qualifiedToken.substr(0, split + 2);
                context.prefix = qualifiedToken.substr(split + 2);
            }
            else
            {
                context.mode = CompletionMode::General;
                context.prefix = token;
            }
            return context;
        }

        // Function: isAnnotationCompletion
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
        bool isAnnotationCompletion(const CompletionItem &item)
        {
            return (!item.label.empty() && item.label.front() == '@') ||
                   (item.label.size() >= 2 && item.label[0] == '[' && item.label[1] == '[') ||
                   item.label.rfind("#[", 0) == 0;
        }

        // Function: completionRank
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
        int completionRank(const CompletionItem &item, const CompletionContext &context)
        {
            const auto loweredLabel = lowerCopy(item.label);
            const auto loweredPrefix = lowerCopy(context.prefix);

            int rank = 100;
            if (!loweredPrefix.empty())
            {
                if (loweredLabel == loweredPrefix)
                    rank -= 40;
                else if (startsWithInsensitive(item.label, context.prefix))
                    rank -= 25;
                else if (startsWithInsensitive(lastQualifiedSegment(item.label), context.prefix))
                    rank -= 15;
            }
            if (item.kind == 14)
                rank += 20;
            rank += static_cast<int>(std::min<std::size_t>(item.label.size(), 40));
            return rank;
        }

        // Function: positionFromOffset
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
        Position positionFromOffset(const std::string &text, std::size_t offset)
        {
            Position position{};
            offset = std::min(offset, text.size());
            for (std::size_t i = 0; i < offset; ++i)
            {
                if (text[i] == '\n')
                {
                    ++position.line;
                    position.character = 0;
                }
                else
                {
                    ++position.character;
                }
            }
            return position;
        }

        std::vector<Location> findWorkspaceDefinitionsInFiles(const std::vector<std::string> &filePaths,
                                                              const rail::lsp::DocumentStore &documents,
                                                              const std::string &symbol)
        {
            std::vector<Location> locations;
            if (symbol.empty())
                return locations;

            const auto symbolLeaf = lastQualifiedSegment(symbol);
            std::unordered_set<std::string> seen;
            static const std::regex declRegex(R"((module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;)|((?:pub\s+)?trait\s+([A-Za-z_][A-Za-z0-9_]*))|((?:pub\s+)?(?:fn|struct|enum|let|const)\s+([A-Za-z_][A-Za-z0-9_:*]*)))");

            std::unordered_map<std::string, std::string> openTextByPath;
            for (const auto &[uri, document] : documents.all())
            {
                (void)uri;
                const auto normalized = normalizePath(document.path);
                if (!normalized.empty())
                    openTextByPath.emplace(normalized, document.text);
            }

            for (const auto &filePath : filePaths)
            {
                const auto normalizedPath = normalizePath(filePath);
                const auto textIt = openTextByPath.find(normalizedPath);
                const auto text = textIt != openTextByPath.end() ? textIt->second : readFileText(normalizedPath);
                if (text.empty())
                    continue;

                for (std::sregex_iterator it(text.begin(), text.end(), declRegex), end; it != end; ++it)
                {
                    std::string candidate;
                    if ((*it)[2].matched)
                        candidate = (*it)[2].str();
                    else if ((*it)[4].matched)
                        candidate = (*it)[4].str();
                    else if ((*it)[6].matched)
                        candidate = (*it)[6].str();
                    if (candidate.empty())
                        continue;

                    const auto candidateLeaf = lastQualifiedSegment(candidate);
                    if (candidate != symbol && candidateLeaf != symbolLeaf)
                        continue;

                    const auto localOffset = static_cast<std::size_t>((*it).position(0) + (*it).str(0).find(candidate));
                    const auto start = positionFromOffset(text, localOffset);
                    const auto _end = Position{start.line, start.character + static_cast<int>(candidate.size())};
                    const auto uri = filePathToUri(normalizedPath);
                    const auto key = uri + ":" + std::to_string(start.line) + ":" + std::to_string(start.character);
                    if (!seen.insert(key).second)
                        continue;
                    locations.push_back(Location{uri, Range{start, _end}});
                }
            }
            return locations;
        }

        std::vector<CompletionItem> dedupeAndSortCompletions(std::vector<CompletionItem> items,
                                                             const CompletionContext &context)
        {
            std::stable_sort(items.begin(), items.end(), [&](const CompletionItem &lhs, const CompletionItem &rhs)
                             {
                                 const int lhsRank = completionRank(lhs, context);
                                 const int rhsRank = completionRank(rhs, context);
                                 if (lhsRank != rhsRank)
                                     return lhsRank < rhsRank;
                                 return lowerCopy(lhs.label) < lowerCopy(rhs.label);
                             });

            std::vector<CompletionItem> deduped;
            deduped.reserve(items.size());
            std::unordered_set<std::string> seen;
            for (auto &item : items)
            {
                const auto key = normalizeCompletionKey(item);
                if (!seen.insert(key).second)
                    continue;
                deduped.push_back(std::move(item));
            }
            return deduped;
        }
    }

    Server::Server(jsonrpc::Connection &connection)
        // Function: connection_
        // Area: language server integration and editor tooling.
        // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
        // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
        // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
        // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
        // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
        // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
        // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
        // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
        // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
        // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
        : connection_(connection)
    {
    }

    // Function: Server::run
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    int Server::run()
    {
        for (;;)
        {
            std::string errorMessage;
            auto message = connection_.readMessage(errorMessage);
            if (!message)
            {
                if (!errorMessage.empty())
                    std::cerr << "rail-lsp: " << errorMessage << '\n';
                return exitCode_;
            }
            handleMessage(*message);
            if (shutdownRequested_ && exitCode_ != 0)
                return exitCode_;
        }
    }

    // Function: Server::handleMessage
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    void Server::handleMessage(const llvm::json::Value &message)
    {
        const auto *object = message.getAsObject();
        if (!object)
            return;
        auto method = object->getString("method");
        if (!method)
            return;

        if (const auto *id = object->get("id"))
            handleRequest(*object, std::string(*method), *id);
        else
            handleNotification(*object, std::string(*method));
    }

    void Server::handleRequest(const llvm::json::Object &object,
                               const std::string &method,
                               const llvm::json::Value &id)
    {
        const auto *params = object.getObject("params");

        if (method == "initialize")
        {
            initialized_ = true;
            configuredImportPaths_.clear();
            manifestImportPathCache_.clear();
            workspaceRoot_.clear();
            workspaceIndex_ = WorkspaceIndex{};

            if (params)
            {
                if (auto rootUri = params->getString("rootUri"); rootUri && !rootUri->empty())
                {
                    if (auto rootPath = uriToFilePath(std::string(*rootUri)); rootPath)
                    {
                        workspaceRoot_ = *rootPath;
                        configuredImportPaths_.push_back(*rootPath);
                    }
                }
            }

            connection_.writeResponse(id, initializeResult());
            return;
        }

        if (method == "shutdown")
        {
            shutdownRequested_ = true;
            connection_.writeResponse(id, nullValue());
            return;
        }

        if (method == "textDocument/documentSymbol")
        {
            llvm::json::Array result;
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            if (const auto *document = documents_.find(uri))
            {
                const auto &analysis = analysisFor(*document);
                for (const auto &symbol : analysis.documentSymbols)
                    result.push_back(symbol.toJson());
            }
            connection_.writeResponse(id, std::move(result));
            return;
        }

        if (method == "textDocument/completion")
        {
            llvm::json::Array items;
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto *positionValue = params ? params->get("position") : nullptr;
            if (const auto *document = documents_.find(uri); document && positionValue)
            {
                if (auto position = Position::fromJson(*positionValue))
                {
                    for (const auto &item : completionItemsFor(*document, *position))
                        items.push_back(item.toJson());
                }
            }
            llvm::json::Object result;
            result["isIncomplete"] = false;
            result["items"] = std::move(items);
            connection_.writeResponse(id, std::move(result));
            return;
        }

        if (method == "textDocument/hover")
        {
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto *positionValue = params ? params->get("position") : nullptr;
            if (const auto *document = documents_.find(uri); document && positionValue)
            {
                if (auto position = Position::fromJson(*positionValue))
                {
                    const auto &analysis = analysisFor(*document);
                    const auto symbol = symbolForPosition(analysis, document->path, document->text, *position);
                    const auto contents = hoverText(analysis, symbol);
                    if (!contents.empty())
                    {
                        llvm::json::Object result;
                        result["contents"] = llvm::json::Object{{"kind", "markdown"}, {"value", std::string("```rail\n") + contents + "\n```"}};
                        connection_.writeResponse(id, std::move(result));
                        return;
                    }
                }
            }
            connection_.writeResponse(id, nullValue());
            return;
        }

        if (method == "textDocument/definition")
        {
            llvm::json::Array result;
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto *positionValue = params ? params->get("position") : nullptr;
            if (const auto *document = documents_.find(uri); document && positionValue)
            {
                if (auto position = Position::fromJson(*positionValue))
                {
                    const auto &analysis = analysisFor(*document);
                    const auto symbol = symbolForPosition(analysis, document->path, document->text, *position);
                    auto locations = findDefinition(analysis, symbol, document->path, &document->text, &*position);
                    if (locations.empty())
                    {
                        ensureWorkspaceIndex(*document);
                        if (const auto it = workspaceIndex_.moduleToFile.find(symbol); it != workspaceIndex_.moduleToFile.end())
                        {
                            const auto uriText = filePathToUri(it->second);
                            locations.push_back(Location{uriText, Range{{0, 0}, {0, std::max<int>(1, static_cast<int>(symbol.size()))}}});
                        }
                    }
                    if (locations.empty())
                    {
                        std::vector<std::string> filePaths;
                        filePaths.reserve(workspaceIndex_.modules.size());
                        for (const auto &module : workspaceIndex_.modules)
                            filePaths.push_back(module.filePath);
                        locations = findWorkspaceDefinitionsInFiles(filePaths, documents_, symbol);
                    }
                    for (const auto &location : locations)
                        result.push_back(location.toJson());
                }
            }
            connection_.writeResponse(id, std::move(result));
            return;
        }

        if (method == "textDocument/references")
        {
            llvm::json::Array result;
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto *positionValue = params ? params->get("position") : nullptr;
            if (const auto *document = documents_.find(uri); document && positionValue)
            {
                if (auto position = Position::fromJson(*positionValue))
                {
                    const auto &analysis = analysisFor(*document);
                    const auto symbol = symbolForPosition(analysis, document->path, document->text, *position);
                    for (const auto &location : findReferences(analysis, symbol))
                        result.push_back(location.toJson());
                }
            }
            connection_.writeResponse(id, std::move(result));
            return;
        }

        connection_.writeError(id, jsonrpc::Error{-32601, "method not found", llvm::json::Value(nullptr)});
    }

    void Server::handleNotification(const llvm::json::Object &object,
                                    const std::string &method)
    {
        const auto *params = object.getObject("params");

        if (method == "initialized")
            return;

        if (method == "exit")
        {
            exitCode_ = shutdownRequested_ ? 0 : 1;
            std::exit(exitCode_);
        }

        if (method == "textDocument/didOpen")
        {
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto text = requireString(textDocument, "text");
            const auto version = textDocument && textDocument->getInteger("version") ? static_cast<int>(*textDocument->getInteger("version")) : 0;
            const auto filePath = documentPathFromUriOrFallback(uri);
            documents_.open(uri, filePath, text, version);
            invalidateAnalysis(uri);
            invalidateWorkspaceIndex();
            if (const auto *document = documents_.find(uri))
                publishDiagnostics(*document);
            return;
        }

        if (method == "textDocument/didChange")
        {
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            const auto version = textDocument && textDocument->getInteger("version") ? static_cast<int>(*textDocument->getInteger("version")) : 0;
            if (const auto *changes = params ? params->getArray("contentChanges") : nullptr)
            {
                for (const auto &change : *changes)
                {
                    if (const auto *changeObject = change.getAsObject())
                    {
                        if (auto text = changeObject->getString("text"))
                            documents_.update(uri, std::string(*text), version);
                    }
                }
                invalidateAnalysis(uri);
                invalidateWorkspaceIndex();
                if (const auto *document = documents_.find(uri))
                    publishDiagnostics(*document);
            }
            return;
        }

        if (method == "textDocument/didClose")
        {
            const auto *textDocument = params ? params->getObject("textDocument") : nullptr;
            const auto uri = requireString(textDocument, "uri");
            documents_.close(uri);
            invalidateAnalysis(uri);
            invalidateWorkspaceIndex();
            clearPublishedDependencyDiagnostics(uri);
            clearDiagnostics(uri);
            return;
        }
    }

    // Function: Server::publishDiagnostics
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    void Server::publishDiagnostics(const Document &document)
    {
        const auto &analysis = analysisFor(document);
        std::unordered_map<std::string, llvm::json::Array> byUri;
        std::unordered_set<std::string> publishedUris;

        for (const auto &record : analysis.diagnostics)
        {
            const auto path = record.filePath.empty() ? document.path : record.filePath;
            const auto uri = filePathToUri(path);
            byUri[uri].push_back(record.diagnostic.toJson());
            publishedUris.insert(uri);
        }

        publishedUris.insert(document.uri);
        byUri.try_emplace(document.uri, llvm::json::Array{});

        auto &previous = publishedDiagnosticsByOwner_[document.uri];
        for (const auto &oldUri : previous)
        {
            if (!publishedUris.contains(oldUri))
                clearDiagnostics(oldUri);
        }

        for (auto &[uri, diagnostics] : byUri)
        {
            llvm::json::Object params;
            params["uri"] = uri;
            params["diagnostics"] = std::move(diagnostics);
            if (const auto *openDocument = documents_.find(uri))
                params["version"] = openDocument->version;
            connection_.writeNotification("textDocument/publishDiagnostics", std::move(params));
        }

        previous = std::move(publishedUris);
    }

    // Function: Server::clearDiagnostics
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    void Server::clearDiagnostics(const std::string &uri)
    {
        llvm::json::Object params;
        params["uri"] = uri;
        params["diagnostics"] = llvm::json::Array{};
        connection_.writeNotification("textDocument/publishDiagnostics", std::move(params));
    }

    // Function: Server::analysisConfigFor
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    AnalysisConfig Server::analysisConfigFor(const Document &document) const
    {
        AnalysisConfig config;
        config.importSearchPaths = effectiveImportPaths(document.path);
        config.projectRoot = !workspaceRoot_.empty() ? workspaceRoot_ : std::filesystem::path(document.path).parent_path().string();
        return config;
    }

    // Function: Server::analysisFor
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    const DocumentAnalysis &Server::analysisFor(const Document &document)
    {
        auto &entry = analysisCache_[document.uri];
        if (entry.version != document.version)
        {
            entry.analysis = analyzeDocument(document.path, document.text, analysisConfigFor(document));
            entry.version = document.version;
        }
        return entry.analysis;
    }

    // Function: Server::invalidateAnalysis
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    void Server::invalidateAnalysis(const std::string &uri)
    {
        analysisCache_.erase(uri);
    }

    // Function: Server::invalidateWorkspaceIndex
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    void Server::invalidateWorkspaceIndex()
    {
        workspaceIndex_.dirty = true;
    }

    // Function: Server::clearPublishedDependencyDiagnostics
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    void Server::clearPublishedDependencyDiagnostics(const std::string &ownerUri)
    {
        if (auto it = publishedDiagnosticsByOwner_.find(ownerUri); it != publishedDiagnosticsByOwner_.end())
        {
            for (const auto &uri : it->second)
                clearDiagnostics(uri);
            publishedDiagnosticsByOwner_.erase(it);
        }
    }

    // Function: Server::ensureWorkspaceIndex
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    void Server::ensureWorkspaceIndex(const Document &document) const
    {
        const auto roots = effectiveImportPaths(document.path);
        if (!workspaceIndex_.dirty && workspaceIndex_.roots == roots)
            return;

        rebuildWorkspaceIndex(workspaceIndex_, roots, documents_);
    }

    // Function: Server::completionItemsFor
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    std::vector<CompletionItem> Server::completionItemsFor(const Document &document, const Position &position)
    {
        const auto &analysis = analysisFor(document);
        ensureWorkspaceIndex(document);

        const auto context = completionContextFor(document.text, position);
        std::vector<CompletionItem> items;
        items.reserve(analysis.completions.size() + workspaceIndex_.modules.size() + 32);

        if (context.suppressCompletions)
            return {};

        const auto normalizedDocumentPath = normalizePath(document.path);
        auto documentSourceForPath = [&](const std::string &filePath) -> std::string
        {
            const auto normalized = normalizePath(filePath);
            for (const auto &[uri, openDocument] : documents_.all())
            {
                (void)uri;
                if (normalizePath(openDocument.path) == normalized)
                    return openDocument.text;
            }
            return readFileText(normalized);
        };

        auto analyzeWorkspaceFile = [&](const std::string &filePath) -> DocumentAnalysis
        {
            const auto normalized = normalizePath(filePath);
            if (normalized == normalizedDocumentPath)
                return analysis;
            return analyzeLooseSource("__workspace_external__", normalized, documentSourceForPath(normalized), false);
        };

        auto importedModuleNames = [&]() -> std::vector<std::string>
        {
            std::vector<std::string> modules;
            std::unordered_set<std::string> seen;
            static const std::regex useRegex(R"((^|\n)[ \t]*use\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;)" );
            for (std::sregex_iterator it(document.text.begin(), document.text.end(), useRegex), endIt; it != endIt; ++it)
            {
                const auto moduleName = (*it)[2].str();
                if (seen.insert(moduleName).second)
                    modules.push_back(moduleName);
            }
            return modules;
        };

        auto pushCompletion = [&](std::string label, int kind, std::string detail = {}, std::string insertText = {}, int insertTextFormat = 1)
        {
            CompletionItem item;
            item.label = std::move(label);
            item.kind = kind;
            item.detail = std::move(detail);
            item.insertText = std::move(insertText);
            item.insertTextFormat = insertTextFormat;
            items.push_back(std::move(item));
        };

        auto pushFromSymbol = [&](const SymbolRecord &entry, const std::string &labelOverride = {}, const std::string &insertText = {}, int insertTextFormat = 1)
        {
            std::string detail = entry.detail;
            const auto &label = labelOverride.empty() ? entry.name : labelOverride;
            if (!entry.qualifiedName.empty() && entry.qualifiedName != label)
            {
                if (!detail.empty())
                    detail = entry.qualifiedName + " — " + detail;
                else
                    detail = entry.qualifiedName;
            }
            pushCompletion(label, entry.kind, std::move(detail), insertText, insertTextFormat);
        };

        auto addWorkspaceSymbolsForQualifier = [&](const std::string &qualifierWithTrail, const std::string &prefix)
        {
            const auto qualifierNoTrail = qualifierWithTrail.size() >= 2 ? qualifierWithTrail.substr(0, qualifierWithTrail.size() - 2) : qualifierWithTrail;
            for (const auto &module : workspaceIndex_.modules)
            {
                if (!(module.moduleName == qualifierNoTrail || module.moduleName.rfind(qualifierNoTrail + "::", 0) == 0))
                    continue;
                const auto external = analyzeWorkspaceFile(module.filePath);
                for (const auto &entry : external.flatSymbols)
                {
                    std::string label;
                    if (!entry.qualifiedName.empty())
                        label = nextSegmentAfterQualifier(entry.qualifiedName, qualifierWithTrail);
                    if (label.empty() && !entry.containerName.empty())
                    {
                        const auto qualifierLeaf = lastQualifiedSegment(qualifierNoTrail);
                        if (entry.containerName == qualifierNoTrail || lastQualifiedSegment(entry.containerName) == qualifierLeaf)
                            label = entry.name;
                    }
                    if (label.empty() || !completionMatches(label, prefix))
                        continue;
                    pushFromSymbol(entry, label, entry.kind == 2 || entry.kind == 3 || entry.kind == 9 ? label + "::" : std::string{});
                }
            }
        };

        auto addMemberSymbolsForType = [&](const std::string &ownerType, const std::string &prefix, bool fieldsOnly)
        {
            auto consider = [&](const DocumentAnalysis &sourceAnalysis)
            {
                for (const auto &entry : sourceAnalysis.flatSymbols)
                {
                    if (!containerMatchesTypeName(entry.containerName, ownerType))
                        continue;
                    if (fieldsOnly && entry.kind != 8)
                        continue;
                    if (!fieldsOnly && entry.kind == 8)
                        ;
                    if (!completionMatches(entry.name, prefix))
                        continue;
                    if (fieldsOnly)
                        pushFromSymbol(entry, entry.name, entry.name + ": ");
                    else
                        pushFromSymbol(entry);
                }
            };

            consider(analysis);

            std::unordered_set<std::string> visitedFiles;
            for (const auto &moduleName : importedModuleNames())
            {
                if (const auto it = workspaceIndex_.moduleToFile.find(moduleName); it != workspaceIndex_.moduleToFile.end())
                {
                    if (!visitedFiles.insert(normalizePath(it->second)).second)
                        continue;
                    consider(analyzeWorkspaceFile(it->second));
                }
            }

            if (items.empty())
            {
                for (const auto &module : workspaceIndex_.modules)
                {
                    if (!visitedFiles.insert(normalizePath(module.filePath)).second)
                        continue;
                    consider(analyzeWorkspaceFile(module.filePath));
                }
            }
        };

        auto structInitializerTypeAtCursor = [&]() -> std::string
        {
            const auto offset = offsetFromPosition(document.text, position);
            if (offset == 0 || document.text.empty())
                return {};

            int braceDepth = 0;
            for (std::size_t i = offset; i-- > 0;)
            {
                const char ch = document.text[i];
                if (ch == '}')
                {
                    ++braceDepth;
                    continue;
                }
                if (ch != '{')
                    continue;
                if (braceDepth > 0)
                {
                    --braceDepth;
                    continue;
                }

                std::size_t end = i;
                while (end > 0 && std::isspace(static_cast<unsigned char>(document.text[end - 1])))
                    --end;
                std::size_t begin = end;
                while (begin > 0 && isQualifiedIdentifierChar(document.text[begin - 1]))
                    --begin;
                if (begin >= end)
                    return {};

                const auto candidate = document.text.substr(begin, end - begin);
                if (const auto *resolved = bestSymbolForName(analysis, candidate, document.path, &position); resolved != nullptr)
                {
                    if (resolved->kind == 5 || resolved->kind == 23 || resolved->kind == 26)
                    {
                        if (const auto base = extractBaseTypeName(resolved->detail); !base.empty())
                            return base;
                        return !resolved->qualifiedName.empty() ? resolved->qualifiedName : resolved->name;
                    }
                }
                return candidate;
            }
            return {};
        };

        if (context.annotationContext)
        {
            for (const auto &item : analysis.completions)
            {
                if (!isAnnotationCompletion(item))
                    continue;
                if (!completionMatches(item.label, context.prefix))
                    continue;
                items.push_back(item);
            }
            return dedupeAndSortCompletions(std::move(items), context);
        }

        if (context.mode == CompletionMode::UseModule)
        {
            const auto split = context.prefix.rfind("::");
            if (split != std::string::npos)
            {
                const auto qualifier = context.prefix.substr(0, split + 2);
                const auto memberPrefix = context.prefix.substr(split + 2);
                CompletionContext scopedContext = context;
                scopedContext.mode = CompletionMode::Qualified;
                scopedContext.qualifier = qualifier;
                scopedContext.prefix = memberPrefix;

                for (const auto &entry : analysis.flatSymbols)
                {
                    std::string label;
                    if (!entry.qualifiedName.empty())
                        label = nextSegmentAfterQualifier(entry.qualifiedName, qualifier);
                    if (label.empty() && !entry.containerName.empty())
                    {
                        const auto qualifierNoTrail = qualifier.substr(0, qualifier.size() - 2);
                        if (entry.containerName == qualifierNoTrail || lastQualifiedSegment(entry.containerName) == lastQualifiedSegment(qualifierNoTrail))
                            label = entry.name;
                    }
                    if (label.empty() || !completionMatches(label, memberPrefix))
                        continue;
                    pushFromSymbol(entry, label);
                }
                addWorkspaceSymbolsForQualifier(qualifier, memberPrefix);
                for (const auto &module : workspaceIndex_.modules)
                {
                    const auto label = nextSegmentAfterQualifier(module.moduleName, qualifier);
                    if (label.empty() || !completionMatches(label, memberPrefix))
                        continue;
                    pushCompletion(label, 9, "module", label + "::");
                }
                for (const auto &ns : workspaceIndex_.namespaces)
                {
                    const auto label = nextSegmentAfterQualifier(ns, qualifier);
                    if (label.empty() || !completionMatches(label, memberPrefix))
                        continue;
                    pushCompletion(label, 3, "namespace", label + "::");
                }
                return dedupeAndSortCompletions(std::move(items), scopedContext);
            }

            for (const auto &module : workspaceIndex_.modules)
            {
                if (!completionMatches(module.moduleName, context.prefix))
                    continue;
                pushCompletion(module.moduleName, 9, "module");
            }
            for (const auto &ns : workspaceIndex_.namespaces)
            {
                if (!completionMatches(ns, context.prefix))
                    continue;
                pushCompletion(ns, 3, "namespace");
            }
            return dedupeAndSortCompletions(std::move(items), context);
        }

        if (context.mode == CompletionMode::UsingNamespace || context.mode == CompletionMode::NamespaceDeclaration)
        {
            for (const auto &ns : workspaceIndex_.namespaces)
            {
                if (!completionMatches(ns, context.prefix))
                    continue;
                pushCompletion(ns, 3, "namespace");
            }
            return dedupeAndSortCompletions(std::move(items), context);
        }

        if (context.mode == CompletionMode::Member)
        {
            const auto chain = accessChainAt(context.qualifier, Position{0, static_cast<int>(context.qualifier.size())});
            const auto ownerType = resolveOwnerTypeForChain(analysis, chain, chain.segments.size(), document.path, &position);
            addMemberSymbolsForType(ownerType, context.prefix, false);
            return dedupeAndSortCompletions(std::move(items), context);
        }

        if (context.mode == CompletionMode::Qualified)
        {
            const auto qualifierNoTrail = context.qualifier.size() >= 2 ? context.qualifier.substr(0, context.qualifier.size() - 2) : context.qualifier;
            const auto qualifierLeaf = lastQualifiedSegment(qualifierNoTrail);

            for (const auto &entry : analysis.flatSymbols)
            {
                std::string label;
                if (!entry.qualifiedName.empty())
                    label = nextSegmentAfterQualifier(entry.qualifiedName, context.qualifier);
                if (label.empty() && !entry.containerName.empty())
                {
                    const auto containerLeaf = lastQualifiedSegment(entry.containerName);
                    if (entry.containerName == qualifierNoTrail || containerLeaf == qualifierLeaf)
                        label = entry.name;
                }
                if (label.empty() || !completionMatches(label, context.prefix))
                    continue;
                pushFromSymbol(entry, label, entry.kind == 2 || entry.kind == 3 || entry.kind == 9 ? label + "::" : std::string{});
            }

            addWorkspaceSymbolsForQualifier(context.qualifier, context.prefix);

            for (const auto &module : workspaceIndex_.modules)
            {
                const auto label = nextSegmentAfterQualifier(module.moduleName, context.qualifier);
                if (label.empty() || !completionMatches(label, context.prefix))
                    continue;
                pushCompletion(label, 9, "module", label + "::");
            }

            for (const auto &ns : workspaceIndex_.namespaces)
            {
                const auto label = nextSegmentAfterQualifier(ns, context.qualifier);
                if (label.empty() || !completionMatches(label, context.prefix))
                    continue;
                pushCompletion(label, 3, "namespace", label + "::");
            }

            return dedupeAndSortCompletions(std::move(items), context);
        }

        const auto structInitType = structInitializerTypeAtCursor();
        if (!structInitType.empty())
        {
            const auto beforeFieldCount = items.size();
            addMemberSymbolsForType(structInitType, context.prefix, true);
            std::vector<std::string> orderedFields;
            std::unordered_set<std::string> seenFields;
            for (std::size_t i = beforeFieldCount; i < items.size(); ++i)
            {
                if (seenFields.insert(items[i].label).second)
                    orderedFields.push_back(items[i].label);
            }
            if (!orderedFields.empty())
            {
                std::string snippet;
                for (std::size_t i = 0; i < orderedFields.size(); ++i)
                {
                    if (i != 0)
                        snippet += "\n";
                    snippet += orderedFields[i] + ": ${" + std::to_string(static_cast<int>(i + 1)) + "},";
                }
                pushCompletion("fill fields", 15, structInitType + " initializer", snippet, 2);
            }
            return dedupeAndSortCompletions(std::move(items), context);
        }

        for (const auto &item : analysis.completions)
        {
            if (isAnnotationCompletion(item))
                continue;
            if (!completionMatches(item.label, context.prefix))
                continue;
            items.push_back(item);
        }

        for (const auto &module : workspaceIndex_.modules)
        {
            if (!completionMatches(module.moduleName, context.prefix))
                continue;
            pushCompletion(module.moduleName, 9, "module", module.moduleName + "::");
        }

        return dedupeAndSortCompletions(std::move(items), context);
    }

    // Function: Server::initializeResult
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    llvm::json::Object Server::initializeResult() const
    {
        llvm::json::Object textDocumentSync;
        textDocumentSync["openClose"] = true;
        textDocumentSync["change"] = kTextDocumentSyncFull;

        llvm::json::Object completionProvider;
        completionProvider["resolveProvider"] = false;
        completionProvider["triggerCharacters"] = llvm::json::Array{".", ":", "[", "/", "@", "\"", "(", "{"};

        llvm::json::Object capabilities;
        capabilities["textDocumentSync"] = std::move(textDocumentSync);
        capabilities["hoverProvider"] = true;
        capabilities["definitionProvider"] = true;
        capabilities["referencesProvider"] = true;
        capabilities["documentSymbolProvider"] = true;
        capabilities["completionProvider"] = std::move(completionProvider);

        llvm::json::Object serverInfo;
        serverInfo["name"] = "Rail LSP";
        serverInfo["version"] = "1.1.0";

        llvm::json::Object result;
        result["capabilities"] = std::move(capabilities);
        result["serverInfo"] = std::move(serverInfo);
        return result;
    }

    // Function: Server::effectiveImportPaths
    // Area: language server integration and editor tooling.
    // This declaration marks an executable unit in the compiler and documents the local maintenance boundary.
    // Inputs, return values, and ownership assumptions are meant to be visible from the signature before you enter the body.
    // Any change here should preserve the surrounding diagnostics, call ordering, and subsystem invariants unless intentionally revised.
    // Prefer extending existing helpers and stable data flow rather than adding hidden fallback logic or duplicate side paths.
    // Keep editor tooling, semantic analysis, parsing, and code generation expectations aligned with what this routine actually does.
    // Performance matters here mainly through predictability: avoid accidental extra scans, allocations, or repeated lookups.
    // When this routine participates in error handling, keep messages and recovery points deliberate so regressions stay debuggable.
    // If you broaden the contract, make the corresponding documentation and tests reflect the same behavior in user-facing examples.
    // Prefer preserving obvious control flow so future work can audit branches and state changes without reverse engineering intent.
    // Watch for interactions with cached state, imported symbols, source locations, and cross-file resolution paths.
    // Changes here often affect more than one subsystem, so review nearby call sites before assuming the impact is local.
    std::vector<std::string> Server::effectiveImportPaths(const std::string &filePath) const
    {
        std::unordered_set<std::string> unique;
        std::vector<std::string> paths;

        auto appendPath = [&](const std::string &rawPath)
        {
            if (rawPath.empty())
                return;
            const auto normalized = lspNormalizePath(rawPath);
            if (normalized.empty() || !unique.insert(normalized).second)
                return;
            paths.push_back(normalized);
        };

        const std::string root = !workspaceRoot_.empty() ? workspaceRoot_ : std::filesystem::path(filePath).parent_path().string();
        appendPath(root);

        for (const auto &path : configuredImportPaths_)
            appendPath(path);

        if (const auto manifest = lspFindVoidManifest(std::filesystem::path(filePath).parent_path()); manifest.has_value())
        {
            const auto key = lspNormalizePath(manifest->string());
            auto it = manifestImportPathCache_.find(key);
            if (it == manifestImportPathCache_.end())
                it = manifestImportPathCache_.emplace(key, lspLoadVoidImportPaths(*manifest)).first;
            for (const auto &path : it->second)
                appendPath(path);
        }

        if (const char *home = std::getenv("HOME"))
        {
            const std::filesystem::path homePath(home);
            appendPath((homePath / ".rail" / "core").string());
            appendPath((homePath / ".rail" / "lib").string());
        }
        return paths;
    }
}
