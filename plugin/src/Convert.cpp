#include "Convert.hpp"

#include <map>
#include <set>

#include "Cr2w.hpp"
#include "Naming.hpp"
#include "Oodle.hpp"
#include "Util.hpp"

namespace
{
// Copied from AdCoexist (commit b91dac9, plugin/src/Variant.cpp, Rewrite). Fix bugs in both copies.
// Makes a rewritten copy: decompress, replace the paths, store uncompressed
bool Rewrite(const Archive::File& aSource, const std::vector<Cr2w::Replacement>& aReplacements, uint64_t aNewHash,
             Archive::File& aOut, std::string& aError)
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
} // namespace

Convert::Result Convert::Build(const std::vector<Detect::Hit>& aHits, const Chain::Graph& aGraph,
                               std::string_view aArchiveRelativePath, const FileReader& aReadMod,
                               const FileReader& aReadVanilla)
{
    Result result;

    // Which files to copy for each converted target, and their new paths
    std::map<std::string, std::string> newPaths; // original -> new
    std::vector<std::pair<const Detect::Hit*, std::set<std::string>>> routes;
    std::set<std::string> replaced;
    for (const auto& hit : aHits)
    {
        if (!hit.convert)
            continue;
        const std::set<std::string> hitReplaced(hit.replaced.begin(), hit.replaced.end());
        auto route = Route(aGraph, hit.target.path, hitReplaced);
        bool ok = true;
        for (const auto& path : route)
        {
            const auto newPath = Naming::NewPath(path, aArchiveRelativePath);
            if (newPath.empty())
            {
                result.errors.push_back(hit.target.path + ": path too short for a new path: " + path);
                ok = false;
                break;
            }
            newPaths[path] = newPath;
        }
        if (!ok)
            continue;
        replaced.insert(hitReplaced.begin(), hitReplaced.end());
        routes.emplace_back(&hit, std::move(route));
    }

    std::vector<Cr2w::Replacement> replacements(newPaths.begin(), newPaths.end());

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
            if (!Rewrite(source, replacements, Naming::PathHash(newPath), copy, error))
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
    for (const auto& [hit, route] : routes)
    {
        bool ok = true;
        for (const auto& path : route)
            ok = ok && !failed.contains(path);
        if (ok)
            result.candidates.push_back({hit->target.category, hit->target.path, newPaths[hit->target.path]});
    }

    // The replaced files go back to vanilla at their original paths. They are in the chains, which are followed from
    // vanilla files, so vanilla has them
    for (const auto& path : replaced)
        result.restore.push_back(Naming::PathHash(path));
    return result;
}
