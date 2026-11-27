#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Detect.hpp"

// Builds the files for one mod archive: copies of the mod's versions at new paths, and the vanilla versions
// restored at the original paths
namespace Convert
{
// Reads a file by path hash, with its segments as stored in the archive. False if the archive doesn't have it
using FileReader = std::function<bool(uint64_t aHash, Archive::File& aOut)>;

struct Candidate
{
    std::string category; // the IRF category the pool points to
    std::string original; // the target's original path
    std::string path;     // the copy's new path (the candidate in the pool)
};

struct Result
{
    std::vector<Archive::File> copies;               // files at the new paths
    std::vector<uint64_t> restore;                   // replaced original paths to restore to vanilla (path hashes)
    std::vector<Candidate> candidates;               // one per converted target
    std::vector<std::pair<std::string, std::string>> copied; // original path -> new path, for the log
    std::vector<std::string> errors;
};

// aHits: the hits of one mod archive (only those with convert are used).
// aArchiveRelativePath: the mod archive's path relative to the game directory (part of the new paths)
Result Build(const std::vector<Detect::Hit>& aHits, const Chain::Graph& aGraph, std::string_view aArchiveRelativePath,
             const FileReader& aReadMod, const FileReader& aReadVanilla);
} // namespace Convert
