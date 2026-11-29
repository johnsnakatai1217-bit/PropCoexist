#include "Convert.hpp"

#include <functional>
#include <map>
#include <set>
#include <unordered_map>

#include "Cr2w.hpp"
#include "Cr2wTree.hpp"
#include "Naming.hpp"
#include "Oodle.hpp"
#include "Util.hpp"

namespace
{
using HashMap = std::unordered_map<uint64_t, uint64_t>; // original path hash -> new path hash

// Replaces 8-byte path hashes (little endian) at any offset. Not in AdCoexist
void ReplaceHashes(std::vector<uint8_t>& aData, const HashMap& aHashes)
{
    for (size_t pos = 0; pos + 8 <= aData.size(); ++pos)
    {
        const auto it = aHashes.find(Util::Get<uint64_t>(aData, pos));
        if (it == aHashes.end())
            continue;
        Util::Set<uint64_t>(aData, pos, it->second);
        pos += 7;
    }
}

// Replaces the paths in the CR2W files embedded one after another in a buffer (a mesh's local materials), each with
// its own checksums. Leaves the buffer as it is if it is not made of such files only. Not in AdCoexist
bool ReplaceEmbedded(std::vector<uint8_t>& aBuffer, const std::vector<Cr2w::Replacement>& aReplacements,
                     std::string& aError)
{
    std::vector<std::pair<size_t, size_t>> files; // offset, size
    for (size_t pos = 0; pos < aBuffer.size();)
    {
        const auto size = Cr2wTree::FileSize(aBuffer, pos);
        if (size == 0)
            return true; // not (only) embedded CR2W files
        files.emplace_back(pos, size);
        pos += size;
    }
    for (const auto& [offset, size] : files)
    {
        std::vector<uint8_t> file(aBuffer.begin() + offset, aBuffer.begin() + offset + size);
        std::vector<std::vector<uint8_t>> none;
        if (Cr2w::ReplacePaths(file, none, aReplacements, aError) < 0)
            return false;
        if (file.size() != size)
            return aError = "an embedded file changed size", false;
        std::copy(file.begin(), file.end(), aBuffer.begin() + offset);
    }
    return true;
}

// Copied from AdCoexist (commit b91dac9, plugin/src/Variant.cpp, Rewrite) and changed for PropCoexist. Fix bugs in
// both copies.
// PropCoexist adds aHashes: when given, path hashes are replaced in the buffers, and the paths in CR2W files embedded
// in the buffers are replaced with their checksums fixed, before the paths of the file (AdCoexist has no such argument).
// Makes a rewritten copy: decompress, replace the paths, store uncompressed
bool Rewrite(const Archive::File& aSource, const std::vector<Cr2w::Replacement>& aReplacements, uint64_t aNewHash,
             Archive::File& aOut, std::string& aError, const HashMap* aHashes = nullptr)
{
    std::vector<uint8_t> main;
    if (aSource.segments.empty() ||
        !Oodle::DecompressSegment(aSource.segments[0].data, aSource.segments[0].size, main, aError))
    {
        if (aError.empty())
            aError = "no segments";
        return false;
    }
    std::vector<std::vector<uint8_t>> buffers;
    for (size_t i = 1; i < aSource.segments.size(); ++i)
    {
        std::vector<uint8_t> buffer;
        if (!Oodle::DecompressSegment(aSource.segments[i].data, aSource.segments[i].size, buffer, aError))
        {
            aError = "buffer " + std::to_string(i) + ": " + aError;
            return false;
        }
        buffers.push_back(std::move(buffer));
    }
    if (aHashes)
    {
        for (auto& buffer : buffers)
        {
            ReplaceHashes(buffer, *aHashes);
            if (!ReplaceEmbedded(buffer, aReplacements, aError))
                return false;
        }
    }
    if (Cr2w::ReplacePaths(main, buffers, aReplacements, aError) < 0)
        return false;

    aOut = {};
    aOut.hash = aNewHash;
    aOut.inlineBuffers = aSource.inlineBuffers;
    aOut.segments.push_back({static_cast<uint32_t>(main.size()), std::move(main)});
    for (auto& buffer : buffers)
    {
        const auto size = static_cast<uint32_t>(buffer.size());
        aOut.segments.push_back({size, std::move(buffer)});
    }
    return true;
}

bool IsTexture(const std::string& aPath)
{
    return Util::EndsWith(Util::Lower(aPath), ".xbm");
}

// The files on the way from aRoot to any file in aReplaced (including both ends)
std::set<std::string> Route(const Chain::Graph& aGraph, const std::string& aRoot, const std::set<std::string>& aReplaced)
{
    std::map<std::string, bool> leads; // path -> reaches a replaced file
    std::function<bool(const std::string&)> visit = [&](const std::string& aPath) -> bool {
        if (const auto it = leads.find(aPath); it != leads.end())
            return it->second;
        leads[aPath] = false; // guards against cycles
        bool result = aReplaced.contains(aPath);
        if (const auto it = aGraph.references.find(aPath); it != aGraph.references.end())
        {
            for (const auto& child : it->second)
                result = visit(child) || result;
        }
        return leads[aPath] = result;
    };
    visit(aRoot);
    std::set<std::string> route;
    for (const auto& [path, lead] : leads)
    {
        if (lead)
            route.insert(path);
    }
    return route;
}

// One converted target: the route from aRoot to the replaced files is copied, and the copy of aRoot is the candidate
struct Item
{
    std::string root;
    std::set<std::string> replaced; // the target's files that the mod has
    std::string category;
    std::string appearance;
};

Convert::Result BuildItems(const std::vector<Item>& aItems, const Chain::Graph& aGraph,
                           std::string_view aArchiveRelativePath, const Convert::FileReader& aReadMod,
                           const Convert::FileReader& aReadVanilla, bool aReplaceHashes)
{
    Convert::Result result;

    // Which files to copy for each converted target, and their new paths
    std::map<std::string, std::string> newPaths; // original -> new
    std::vector<std::pair<const Item*, std::set<std::string>>> routes;
    std::set<std::string> replaced;
    for (const auto& item : aItems)
    {
        auto route = Route(aGraph, item.root, item.replaced);
        bool ok = true;
        for (const auto& path : route)
        {
            const auto newPath = Naming::NewPath(path, aArchiveRelativePath);
            if (newPath.empty())
            {
                result.errors.push_back(item.root + ": path too short for a new path: " + path);
                ok = false;
                break;
            }
            newPaths[path] = newPath;
        }
        if (!ok)
            continue;
        replaced.insert(item.replaced.begin(), item.replaced.end());
        routes.emplace_back(&item, std::move(route));
    }

    std::vector<Cr2w::Replacement> replacements(newPaths.begin(), newPaths.end());
    HashMap hashes;
    for (const auto& [original, newPath] : newPaths)
        hashes.emplace(Naming::PathHash(original), Naming::PathHash(newPath));

    // Copies: the mod's version if the mod has the file, otherwise the vanilla version. CR2W files get their paths
    // rewritten; textures are copied as stored
    std::set<std::string> failed;
    for (const auto& [original, newPath] : newPaths)
    {
        const auto hash = Naming::PathHash(original);
        Archive::File source;
        if (!aReadMod(hash, source) && !aReadVanilla(hash, source))
        {
            result.errors.push_back(original + ": cannot read");
            failed.insert(original);
            continue;
        }
        Archive::File copy;
        if (IsTexture(original))
        {
            copy = std::move(source);
            copy.hash = Naming::PathHash(newPath);
        }
        else
        {
            std::string error;
            if (!Rewrite(source, replacements, Naming::PathHash(newPath), copy, error,
                         aReplaceHashes ? &hashes : nullptr))
            {
                result.errors.push_back(original + ": " + error);
                failed.insert(original);
                continue;
            }
        }
        result.copies.push_back(std::move(copy));
        result.copied.emplace_back(original, newPath);
    }

    // Candidates: targets whose whole route was copied
    for (const auto& [item, route] : routes)
    {
        bool ok = true;
        for (const auto& path : route)
            ok = ok && !failed.contains(path);
        if (ok)
            result.candidates.push_back({item->category, item->root, newPaths[item->root], item->appearance});
    }

    // The replaced files go back to vanilla at their original paths. They are in the chains, which are followed from
    // vanilla files, so vanilla has them
    for (const auto& path : replaced)
        result.restore.push_back(Naming::PathHash(path));
    return result;
}
} // namespace

std::vector<std::set<std::string>> Convert::ChooseOwners(const std::vector<std::vector<std::string>>& aTargets)
{
    std::set<std::string> owned;
    std::vector<std::set<std::string>> owners(aTargets.size());
    for (size_t mod = 0; mod < aTargets.size(); ++mod)
    {
        for (const auto& target : aTargets[mod])
        {
            if (owned.insert(target).second)
                owners[mod].insert(target);
        }
    }
    return owners;
}

Convert::Owners Convert::TakeOwners(std::vector<ModChanges>& aMods, const std::vector<Looks::Row>& aRows,
                                    const std::vector<std::string>& aRowCategories, bool aVanilla)
{
    // Posters and magazines are named by their path, entity rows by their .ent and appearance
    const auto rowKey = [&](size_t aRow) { return "row\t" + aRows[aRow].ent + "\t" + aRows[aRow].name; };
    std::vector<std::set<std::string>> owned(aMods.size());
    if (!aVanilla)
    {
        std::vector<std::vector<std::string>> changed;
        for (const auto& mod : aMods)
        {
            auto& list = changed.emplace_back();
            for (const auto& hit : mod.hits)
                if (hit.convert)
                    list.push_back(hit.target.path);
            for (const auto& hit : mod.rowHits)
                if (hit.convert)
                    list.push_back(rowKey(hit.row));
        }
        owned = ChooseOwners(changed);
    }

    Owners owners;
    const auto take = [&](const ModChanges& aMod, bool& aConvert, const std::vector<std::string>& aReplaced,
                          const std::string& aCategory, Pools::Variant aVariant) {
        for (const auto& path : aReplaced)
            owners.keep.insert(Naming::PathHash(path));
        if (aMod.convert)
        {
            owners.kept[{aMod.archive, aCategory}].push_back(std::move(aVariant));
            ++owners.keptTargets;
        }
        aConvert = false;
    };
    for (size_t i = 0; i < aMods.size(); ++i)
    {
        auto& mod = aMods[i];
        for (auto& hit : mod.hits)
        {
            if (hit.convert && owned[i].contains(hit.target.path))
                take(mod, hit.convert, hit.replaced, hit.target.category, {hit.target.path, {}});
        }
        for (auto& hit : mod.rowHits)
        {
            if (!hit.convert)
                continue;
            owners.entityChanges = owners.entityChanges || mod.convert;
            if (owned[i].contains(rowKey(hit.row)))
            {
                take(mod, hit.convert, hit.replaced, aRowCategories[hit.row],
                     {aRows[hit.row].ent, aRows[hit.row].name});
            }
        }
    }
    return owners;
}

Convert::Result Convert::Build(const std::vector<Detect::Hit>& aHits, const Chain::Graph& aGraph,
                               std::string_view aArchiveRelativePath, const FileReader& aReadMod,
                               const FileReader& aReadVanilla)
{
    std::vector<Item> items;
    for (const auto& hit : aHits)
    {
        if (hit.convert)
            items.push_back({hit.target.path, {hit.replaced.begin(), hit.replaced.end()}, hit.target.category, {}});
    }
    return BuildItems(items, aGraph, aArchiveRelativePath, aReadMod, aReadVanilla, false);
}

Convert::Result Convert::BuildRows(const std::vector<Looks::Row>& aRows, const std::vector<std::string>& aCategories,
                                   const std::vector<Detect::RowHit>& aHits, std::string_view aArchiveRelativePath,
                                   const FileReader& aReadMod, const FileReader& aReadVanilla)
{
    std::vector<Item> items;
    for (const auto& hit : aHits)
    {
        if (!hit.convert || hit.row >= aRows.size() || hit.row >= aCategories.size())
            continue;
        const auto& row = aRows[hit.row];
        items.push_back({row.ent, {hit.replaced.begin(), hit.replaced.end()}, aCategories[hit.row], row.name});
    }
    return BuildItems(items, Looks::ToGraph(aRows), aArchiveRelativePath, aReadMod, aReadVanilla, true);
}
