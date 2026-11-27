// PathHash and ArchiveId are copied from AdCoexist (commit b91dac9, plugin/src/Naming.hpp). Fix bugs in both copies.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Naming rules for paths. Independent of the game and RED4ext.SDK, so tests can call them directly
namespace Naming
{
// Path hash (FNV-1a 64 after the same normalization as the game's ResourcePath)
uint64_t PathHash(std::string_view aPath);

// Makes a stable 16-digit ID from the archive path relative to the game directory
std::string ArchiveId(std::string_view aRelativePath);

// Length of the original path's head replaced by "pcx\<16 hex digits>\"
constexpr size_t NewPathHeadLength = 21;

// New path of the same length for a file copied from a mod archive: "pcx\<16 hex digits>\" + the original path
// after its first 21 characters. The 16 digits hash the archive path and the replaced head, so different original
// paths never share a new path. Empty if the original path is 21 characters or shorter
std::string NewPath(std::string_view aOriginal, std::string_view aArchiveRelativePath);
} // namespace Naming
