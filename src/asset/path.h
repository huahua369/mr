#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace mr::asset {

// Rewrites backslashes to slashes, drops `.` segments and resolves `..` for
// absolute paths, keeps leading `..` for relative ones and preserves a drive
// letter. An empty input becomes ".".
std::string normalizePath(std::string_view input);

bool isAbsolutePath(std::string_view path);

// Parent directory of an already normalized path; "." when there is none.
std::string directoryOf(const std::string& path);

std::string asciiLower(std::string text);

// True when `path` is strictly inside `root`, compared on the normalized form
// and case-insensitively on Windows. Both arguments may be relative.
bool isUnderRoot(const std::string& path, const std::string& root);

}
