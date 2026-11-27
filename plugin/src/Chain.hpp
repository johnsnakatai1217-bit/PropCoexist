#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

// Follows the references from a target (e.g. a poster mesh) to the files it uses (.mi, .xbm)
namespace Chain
{
// Reads a vanilla file by path hash: the CR2W data and its buffers, decompressed. False if not found
using Reader = std::function<bool(uint64_t aHash, std::vector<uint8_t>& aMain, std::vector<std::vector<uint8_t>>& aBuffers)>;
// True if a vanilla file with this path hash exists
using Exists = std::function<bool(uint64_t aHash)>;

// The paths a file references: the CR2W import table, then path-like strings found in the buffers
// (materials embedded in a mesh). Strings from buffers are kept only if aExists says the file exists.
// Returns false if the import table can't be read
bool References(const std::vector<uint8_t>& aMain, const std::vector<std::vector<uint8_t>>& aBuffers,
                const Exists& aExists, std::vector<std::string>& aOut, std::string& aError);

struct Graph
{
    std::map<std::string, std::vector<std::string>> references; // path -> referenced paths
    std::vector<std::string> errors;                             // files that could not be read
};

// Reads the roots and the files they reference, up to aDepth levels (mesh -> .mi -> .xbm is 2).
// Paths under engine\ (shared engine defaults) are not followed or kept
Graph Follow(const std::vector<std::string>& aRoots, const Reader& aRead, const Exists& aExists, int aDepth = 3);

// Every path reachable from aRoot in the graph, including aRoot itself
std::set<std::string> Reachable(const Graph& aGraph, const std::string& aRoot);
} // namespace Chain
