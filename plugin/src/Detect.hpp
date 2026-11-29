#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "Chain.hpp"
#include "Looks.hpp"
#include "Targets.hpp"

// Finds the targets whose files a mod archive replaces, and decides which of them to convert
namespace Detect
{
// True if the vanilla texture at this path is a picture (sRGB color)
using IsPicture = std::function<bool(const std::string& aPath)>;
// True if the mod's version of this .mi or .mesh references a file the mods add (not in the vanilla archives)
using AddsFiles = std::function<bool(const std::string& aPath)>;

struct Hit
{
    Targets::Target target;
    std::vector<std::string> replaced; // the files in the target's chain that the mod has (sorted)
    bool convert = false;              // the mod changes the target's picture
    std::string reason;                // why it is converted or not
};

// aModHashes: the path hashes in one mod archive. Returns every target with replaced files, converted or not
std::vector<Hit> Find(const std::vector<Targets::Target>& aTargets, const Chain::Graph& aGraph,
                      const std::unordered_set<uint64_t>& aModHashes, const IsPicture& aIsPicture,
                      const AddsFiles& aAddsFiles);

struct RowHit
{
    size_t row = 0;                    // index in the rows given to FindRows
    std::vector<std::string> replaced; // the row's files that the mod has (sorted)
    std::vector<std::string> pictures; // the replaced files that are pictures (sorted)
    bool convert = false;              // the mod changes a picture the row shows
    std::string reason;
};

// The entity rows whose files (the .ent, the .app, the part meshes and their textures) one mod archive replaces.
// Rows that could not be followed (with an error) and files under engine\ are not looked at
std::vector<RowHit> FindRows(const std::vector<Looks::Row>& aRows, const std::unordered_set<uint64_t>& aModHashes,
                             const IsPicture& aIsPicture);

// True if a texture's CR2W data (decompressed) sets isGamma, which only color (sRGB) textures do
bool HasGamma(const std::vector<uint8_t>& aMain);
} // namespace Detect
