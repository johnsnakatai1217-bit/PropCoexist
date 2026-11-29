#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Detect.hpp"
#include "Looks.hpp"
#include "Targets.hpp"

// The steps that the plugin and the scan tool share: reading files by hash, following the targets in the vanilla
// files, and finding what each mod archive changes. Change them here, so that the scan tool keeps showing what the
// plugin does
namespace Scan
{
// Decompresses a file's CR2W data and buffers. False if a segment can't be decompressed or the file has none
bool Decompress(const Archive::File& aFile, std::vector<uint8_t>& aMain, std::vector<std::vector<uint8_t>>& aBuffers);

// Reads files by hash from the first archive added that contains them (add the archives in priority order)
class FileSource
{
public:
    // aOnError gets "<archive>: <error>" when an archive that should have a file can't be read
    explicit FileSource(std::function<void(const std::string&)> aOnError = {});

    void Add(const std::filesystem::path& aArchive, const std::vector<uint64_t>& aHashes);
    bool Contains(uint64_t aHash) const;
    // The file with its segments as stored in the archive
    bool ReadOne(uint64_t aHash, Archive::File& aOut) const;
    // The file decompressed
    bool ReadCr2w(uint64_t aHash, std::vector<uint8_t>& aMain, std::vector<std::vector<uint8_t>>& aBuffers) const;

private:
    std::function<void(const std::string&)> m_onError;
    std::unordered_map<uint64_t, std::filesystem::path> m_archiveOf;
};

// A mod archive and the path hashes in its index
struct Mod
{
    std::filesystem::path path;
    std::string relative; // the name in new paths, pools and settings (relative to the game directory in the plugin)
    std::unordered_set<uint64_t> hashes;
};

// One file of a mod archive, with its segments as stored. False if the mod doesn't have it or it can't be read
bool ReadModFile(const Mod& aMod, uint64_t aHash, Archive::File& aOut);

// The targets and the entity rows, followed to their textures in the vanilla files
struct Followed
{
    Chain::Graph graph;
    std::vector<Looks::Row> looks; // one per entity row, in the order of Targets::Result::entityRows
};

Followed Follow(const Targets::Result& aTargets, const FileSource& aVanilla);

// What one mod archive changes: the targets and the entity rows whose files it has, converted or not
struct Changes
{
    std::vector<Detect::Hit> hits;
    std::vector<Detect::RowHit> rowHits;
};

// Finds the changes of each mod. Keeps which vanilla textures are pictures between the mods
class Detector
{
public:
    // aAllModHashes: the path hashes of every mod archive (a mod's .mi or .mesh that references a file some mod adds
    // is converted). The arguments must outlive the detector
    Detector(const Targets::Result& aTargets, const Followed& aFollowed, const FileSource& aVanilla,
             const std::unordered_set<uint64_t>& aAllModHashes);

    Changes Find(const Mod& aMod);

private:
    bool IsPicture(const std::string& aPath);
    bool AddsFiles(const Mod& aMod, const std::string& aPath) const;

    const Targets::Result& m_targets;
    const Followed& m_followed;
    const FileSource& m_vanilla;
    const std::unordered_set<uint64_t>& m_allModHashes;
    std::unordered_map<std::string, bool> m_pictures;
};
} // namespace Scan
