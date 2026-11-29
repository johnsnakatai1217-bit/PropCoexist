#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Detect.hpp"
#include "Looks.hpp"
#include "Pools.hpp"

// Builds the files for one mod archive: copies of the mod's versions at new paths, and the vanilla versions
// restored at the original paths
namespace Convert
{
// Reads a file by path hash, with its segments as stored in the archive. False if the archive doesn't have it
using FileReader = std::function<bool(uint64_t aHash, Archive::File& aOut)>;

struct Candidate
{
    std::string category;   // the IRF category the pool points to
    std::string original;   // the target's original path
    std::string path;       // the copy's new path (the candidate in the pool)
    std::string appearance; // the appearance for the pool entry (empty: "default")
};

struct Result
{
    std::vector<Archive::File> copies;               // files at the new paths
    std::vector<uint64_t> restore;                   // replaced original paths to restore to vanilla (path hashes)
    std::vector<Candidate> candidates;               // one per converted target
    std::vector<std::pair<std::string, std::string>> copied; // original path -> new path, for the log
    std::vector<std::string> errors;
};

// When PropCoexist's vanilla switch is off, one mod per target keeps the target's original place instead of being
// converted: the first mod in load order that changes the target's picture (the version the game shows there).
// aTargets: for each mod in load order, the targets whose picture it changes (any key that names a target).
// Returns, for each mod, the targets it keeps. The same rule as AdCoexist's Variant::ChooseOwners (commit 4d2bc1c)
std::vector<std::set<std::string>> ChooseOwners(const std::vector<std::vector<std::string>>& aTargets);

// What one mod archive changes, for TakeOwners
struct ModChanges
{
    std::string archive;  // the mod archive's path relative to the game directory
    bool convert = true;  // the user's "convert" setting. Mods turned off still take the original places
    std::vector<Detect::Hit> hits;
    std::vector<Detect::RowHit> rowHits;
};

struct Owners
{
    std::unordered_set<uint64_t> keep; // path hashes of the files the owners replace: not restored to vanilla
    // The targets that owners with "convert" on keep in the original place (the vanilla paths), by mod and category
    std::map<Pools::Key, std::vector<Pools::Variant>> kept;
    unsigned keptTargets = 0;
    bool entityChanges = false; // a mod with "convert" on changes an entity row's picture (owned or not)
};

// With PropCoexist's vanilla switch off (aVanilla false), the owners of ChooseOwners keep the original places: their
// hits for the targets they own get convert = false, and the files they replace are not restored. With it on,
// nothing is kept. aMods in load order. aRows and aRowCategories: the entity rows that RowHit::row points into
Owners TakeOwners(std::vector<ModChanges>& aMods, const std::vector<Looks::Row>& aRows,
                  const std::vector<std::string>& aRowCategories, bool aVanilla);

// aHits: the hits of one mod archive (only those with convert are used).
// aArchiveRelativePath: the mod archive's path relative to the game directory (part of the new paths)
Result Build(const std::vector<Detect::Hit>& aHits, const Chain::Graph& aGraph, std::string_view aArchiveRelativePath,
             const FileReader& aReadMod, const FileReader& aReadVanilla);

// The same for entity rows: copies the route from each converted row's .ent through the .app and the part meshes to
// the replaced files, and makes one candidate per row (the copied .ent and the row's appearance name).
// aCategories: the category of each row in aRows. The copies also get the path hashes of copied files replaced
// (an .app's components refer to meshes by path hash)
Result BuildRows(const std::vector<Looks::Row>& aRows, const std::vector<std::string>& aCategories,
                 const std::vector<Detect::RowHit>& aHits, std::string_view aArchiveRelativePath,
                 const FileReader& aReadMod, const FileReader& aReadVanilla);
} // namespace Convert
