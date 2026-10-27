#include "asset/path.h"

#include <algorithm>
#include <vector>

namespace mr::asset {
namespace {

bool isAsciiAlpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

}

std::string normalizePath(std::string_view input)
{
    std::string path(input);
    std::replace(path.begin(), path.end(), '\\', '/');

    std::string drive;
    size_t start = 0;
    if (path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':') {
        drive = path.substr(0, 2);
        start = 2;
    }

    const bool absolute = start < path.size() && path[start] == '/';
    std::vector<std::string_view> parts;
    size_t begin = start;
    while (begin <= path.size()) {
        const size_t end = path.find('/', begin);
        const size_t length = (end == std::string::npos ? path.size() : end) - begin;
        std::string_view part(path.data() + begin, length);
        if (!part.empty() && part != ".") {
            if (part == "..") {
                if (!parts.empty() && parts.back() != "..") {
                    parts.pop_back();
                } else if (!absolute) {
                    parts.push_back(part);
                }
            } else {
                parts.push_back(part);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }

    std::string result = drive;
    if (absolute) {
        result.push_back('/');
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result.append(parts[i]);
    }
    if (result.empty()) {
        result = ".";
    }
    return result;
}

bool isAbsolutePath(std::string_view path)
{
    if (path.empty()) {
        return false;
    }
    if (path.front() == '/' || path.front() == '\\') {
        return true;
    }
    return path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':';
}

std::string directoryOf(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return ".";
    }
    if (slash == 0) {
        return "/";
    }
    if (slash == 2 && path.size() >= 2 && path[1] == ':') {
        return path.substr(0, 3);
    }
    return path.substr(0, slash);
}

std::string asciiLower(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool isUnderRoot(const std::string& path, const std::string& root)
{
    const std::string normalizedPath = normalizePath(path);
    const std::string normalizedRoot = normalizePath(root);
#ifdef _WIN32
    const std::string candidate = asciiLower(normalizedPath);
    std::string prefix = asciiLower(normalizedRoot);
#else
    const std::string& candidate = normalizedPath;
    std::string prefix = normalizedRoot;
#endif
    if (prefix.empty()) {
        return false;
    }
    if (prefix.back() != '/') {
        prefix.push_back('/');
    }
    return candidate.size() > prefix.size() && candidate.compare(0, prefix.size(), prefix) == 0;
}

}
