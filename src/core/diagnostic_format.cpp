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
 *   Diagnostic formatting helpers for headers, excerpts, notes, and severity styling.
 */

#include "diagnostic_detail.hpp"

#include <algorithm>
#include <cctype>
#include <ostream>

namespace rail::core::detail
{
    namespace
    {
        constexpr const char *RESET = "\033[0m";
        constexpr const char *BOLD = "\033[1m";
        constexpr const char *RED = "\033[31m";
        constexpr const char *YELLOW = "\033[33m";
        constexpr const char *BLUE = "\033[34m";
        constexpr const char *CYAN = "\033[36m";

        [[nodiscard]] const char *severityColor(const std::string &severity)
        {
            if (severity == "error")
                return RED;
            if (severity == "warning")
                return YELLOW;
            if (severity == "note")
                return BLUE;
            return CYAN;
        }
    }

    void printHeader(std::ostream &stream,
                     const SourceLocation &location,
                     const std::string &severity,
                     const std::string &message)
    {
        if (!location.file.empty())
            stream << location.file << ':' << location.line << ':' << location.column;
        else
            stream << "<unknown>:0:0";

        stream << ": " << BOLD << severityColor(severity) << severity << RESET << ": " << message << '\n';
    }

    void printExcerpt(std::ostream &stream, const SourceLocation &location)
    {
        const auto excerpt = loadSourceExcerpt(location);
        if (!excerpt.found)
            return;

        const std::string lineNumber = std::to_string(excerpt.lineNumber);
        const std::size_t gutterWidth = std::max<std::size_t>(lineNumber.size(), 1);
        stream << std::string(gutterWidth, ' ') << " |" << '\n';
        stream << lineNumber << " | " << excerpt.lineText << '\n';
        stream << std::string(gutterWidth, ' ') << " | ";

        std::size_t caretColumn = location.column > 0 ? location.column - 1 : 0;
        if (!excerpt.lineText.empty())
            caretColumn = std::min(caretColumn, excerpt.lineText.size() - 1);
        else
            caretColumn = 0;

        auto isIdentifierChar = [](unsigned char ch) -> bool
        {
            return std::isalnum(ch) || ch == '_' || ch == ':';
        };

        if (!excerpt.lineText.empty() && caretColumn < excerpt.lineText.size())
        {
            if (!isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[caretColumn])) && caretColumn > 0)
            {
                std::size_t probe = caretColumn;
                while (probe > 0 && !isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[probe])) && excerpt.lineText[probe] != '	' && excerpt.lineText[probe] != ' ')
                    --probe;
                if (isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[probe])))
                    caretColumn = probe;
                else if (probe > 0 && isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[probe - 1])))
                    caretColumn = probe - 1;
            }
        }

        std::size_t underlineStart = caretColumn;
        std::size_t underlineEnd = caretColumn;
        if (!excerpt.lineText.empty() && caretColumn < excerpt.lineText.size())
        {
            const unsigned char current = static_cast<unsigned char>(excerpt.lineText[caretColumn]);
            if (isIdentifierChar(current))
            {
                while (underlineStart > 0 && isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[underlineStart - 1])))
                    --underlineStart;
                while ((underlineEnd + 1) < excerpt.lineText.size() &&
                       isIdentifierChar(static_cast<unsigned char>(excerpt.lineText[underlineEnd + 1])))
                    ++underlineEnd;
            }
        }

        for (std::size_t i = 0; i < underlineStart; ++i)
        {
            if (i < excerpt.lineText.size() && excerpt.lineText[i] == '\t')
                stream << '\t';
            else
                stream << ' ';
        }

        const std::size_t underlineWidth = underlineEnd >= underlineStart ? (underlineEnd - underlineStart + 1) : 1;
        stream << '^';
        for (std::size_t i = 1; i < underlineWidth; ++i)
            stream << '~';
        stream << '\n';
    }

    void printNotes(std::ostream &stream, const std::vector<DiagnosticNote> &notes)
    {
        for (const auto &note : notes)
        {
            if (!note.message.empty())
            {
                if (!note.location.file.empty())
                    stream << note.location.file << ':' << note.location.line << ':' << note.location.column << ": " << BOLD << BLUE << "note" << RESET << ": " << note.message << '\n';
                else
                    stream << BOLD << BLUE << "note" << RESET << ": " << note.message << '\n';
            }

            if (!note.location.file.empty())
                printExcerpt(stream, note.location);
        }
    }
}
