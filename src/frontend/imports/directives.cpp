#include "rail/frontend/imports/directives.hpp"

#include <algorithm>
#include <cctype>

#include "rail/core/diagnostic.hpp"

namespace rail::frontend::imports {
namespace {
[[nodiscard]] std::string trim(std::string text)
{
    auto notSpace = [](unsigned char ch)
    { return !std::isspace(ch); };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
    text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    return text;
}

[[nodiscard]] bool isIdentifierText(const std::string &text)
{
    if (text.empty())
        return false;
    const auto isStart = [](unsigned char ch)
    { return std::isalpha(ch) || ch == '_'; };
    const auto isContinue = [](unsigned char ch)
    { return std::isalnum(ch) || ch == '_'; };
    if (!isStart(static_cast<unsigned char>(text.front())))
        return false;
    for (std::size_t i = 1; i < text.size(); ++i)
        if (!isContinue(static_cast<unsigned char>(text[i])))
            return false;
    return true;
}

[[nodiscard]] std::vector<std::string> splitSymbols(const std::string &text,
                                                    const core::SourceLocation &location)
{
    std::vector<std::string> out;
    std::string current;
    int angleDepth = 0;
    int parenDepth = 0;
    int braceDepth = 0;
    for (char ch : text)
    {
        switch (ch)
        {
        case '<': ++angleDepth; current.push_back(ch); break;
        case '>': --angleDepth; current.push_back(ch); break;
        case '(': ++parenDepth; current.push_back(ch); break;
        case ')': --parenDepth; current.push_back(ch); break;
        case '{': ++braceDepth; current.push_back(ch); break;
        case '}': --braceDepth; current.push_back(ch); break;
        case ',':
            if (angleDepth == 0 && parenDepth == 0 && braceDepth == 0)
            {
                current = trim(std::move(current));
                if (current.empty())
                    core::throwDiagnostic(location, "empty selector in use directive");
                out.push_back(current);
                current.clear();
                break;
            }
            [[fallthrough]];
        default:
            current.push_back(ch);
            break;
        }
    }
    current = trim(std::move(current));
    if (!current.empty())
        out.push_back(current);
    return out;
}

[[nodiscard]] std::optional<ast::UseDirective> parseSingleUsePayload(std::string payload, bool isPublic)
{
    payload = trim(std::move(payload));
    if (payload.empty())
        return std::nullopt;

    ast::UseDirective entry;
    entry.isPublic = isPublic;
    const auto asPos = payload.rfind(" as ");
    if (asPos != std::string::npos)
    {
        entry.alias = trim(payload.substr(asPos + 4));
        payload = trim(payload.substr(0, asPos));
        if (!isIdentifierText(entry.alias) || payload.empty())
            return std::nullopt;
    }

    if (payload.size() >= 3 && payload.compare(payload.size() - 3, 3, "::*") == 0)
    {
        entry.importAll = true;
        payload = trim(payload.substr(0, payload.size() - 3));
    }

    if (payload.empty())
        return std::nullopt;

    entry.name = payload;
    entry.isGlobal = true;
    return entry;
}
} // namespace

std::optional<std::vector<ast::UseDirective>> parseUseDirectiveLine(const std::string &scanLine,
                                                                    const core::SourceLocation &location)
{
    const auto trimmed = trim(scanLine);
    bool isPublic = false;
    std::size_t offset = 0;
    if (trimmed.rfind("pub use", 0) == 0)
    {
        isPublic = true;
        offset = 7;
    }
    else if (trimmed.rfind("use", 0) == 0)
    {
        offset = 3;
    }
    else
    {
        return std::nullopt;
    }

    if (trimmed.size() <= offset || !std::isspace(static_cast<unsigned char>(trimmed[offset])))
        return std::nullopt;

    auto payload = trim(trimmed.substr(offset));
    if (payload.empty() || payload.back() != ';')
        return std::nullopt;
    payload.pop_back();
    payload = trim(payload);
    if (payload.empty())
        return std::nullopt;

    std::vector<ast::UseDirective> out;
    if (payload.front() == '{')
    {
        if (payload.back() != '}')
            core::throwDiagnostic(location, "expected '}' to close grouped use directive");
        const auto items = splitSymbols(trim(payload.substr(1, payload.size() - 2)), location);
        out.reserve(items.size());
        for (const auto &item : items)
        {
            auto parsed = parseSingleUsePayload(item, isPublic);
            if (!parsed.has_value())
                return std::nullopt;
            out.push_back(*parsed);
        }
        return out;
    }

    auto parsed = parseSingleUsePayload(payload, isPublic);
    if (!parsed.has_value())
        return std::nullopt;
    out.push_back(*parsed);
    return out;
}

}
