#include "rail/lsp/path_utils.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <sstream>

namespace rail::lsp
{
    std::string lspLowerCopy(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch)
                       { return static_cast<char>(std::tolower(ch)); });
        return text;
    }

    std::string lspReadFileText(const std::string &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return {};
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    std::string lspNormalizePath(const std::string &path)
    {
        if (path.empty())
            return {};
        std::error_code ec;
        auto normalized = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
        if (ec)
            normalized = std::filesystem::absolute(std::filesystem::path(path), ec).lexically_normal();
        if (ec)
            normalized = std::filesystem::path(path).lexically_normal();
        return normalized.string();
    }

    std::string lspExtractDeclaredModuleName(const std::string &source)
    {
        static const std::regex moduleRegex(R"(^\s*module\s+([A-Za-z_][A-Za-z0-9_:]*)\s*;)", std::regex::multiline);
        std::smatch match;
        if (std::regex_search(source, match, moduleRegex))
            return match[1].str();
        return {};
    }

    std::string lspDeriveModuleNameFromPath(const std::filesystem::path &path,
                                         const std::filesystem::path &root)
    {
        std::error_code ec;
        auto relative = std::filesystem::relative(path, root, ec);
        if (ec)
            return {};
        relative.replace_extension();
        std::string moduleName;
        for (const auto &part : relative)
        {
            const auto text = part.string();
            if (text.empty() || text == ".")
                continue;
            if (!moduleName.empty())
                moduleName += "::";
            moduleName += text;
        }
        return moduleName;
    }

    std::vector<std::string> lspNamespacePrefixes(const std::string &qualified)
    {
        std::vector<std::string> namespaces;
        std::size_t split = 0;
        while ((split = qualified.find("::", split)) != std::string::npos)
        {
            namespaces.push_back(qualified.substr(0, split));
            split += 2;
        }
        return namespaces;
    }

    std::vector<std::string> lspLoadVoidImportPaths(const std::filesystem::path &manifestPath)
    {
        std::vector<std::string> paths;
        const auto text = lspReadFileText(manifestPath.string());
        if (text.empty())
            return paths;

        std::istringstream input(text);
        std::string line;
        bool inBuild = false;
        static const std::regex keyValueRegex(R"KV(^\s*([A-Za-z0-9_.-]+)\s*=\s*"([^"]*)")KV");
        while (std::getline(input, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']')
            {
                inBuild = line == "[build]";
                continue;
            }
            if (!inBuild)
                continue;

            std::smatch match;
            if (!std::regex_search(line, match, keyValueRegex))
                continue;
            const auto key = match[1].str();
            const auto value = match[2].str();
            if (key == "root" || key == "import_path" || key == "imports")
            {
                const auto resolved = lspNormalizePath((manifestPath.parent_path() / value).string());
                if (!resolved.empty())
                    paths.push_back(resolved);
            }
        }
        return paths;
    }

    std::optional<std::filesystem::path> lspFindVoidManifest(const std::filesystem::path &start)
    {
        std::error_code ec;
        auto current = std::filesystem::absolute(start, ec);
        if (ec)
            current = start;
        while (!current.empty())
        {
            const auto candidate = current / "void.toml";
            if (std::filesystem::exists(candidate, ec) && std::filesystem::is_regular_file(candidate, ec))
                return candidate;
            const auto parent = current.parent_path();
            if (parent == current)
                break;
            current = parent;
        }
        return std::nullopt;
    }
}
