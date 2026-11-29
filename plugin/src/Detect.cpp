#include "Detect.hpp"

#include <set>
#include <string_view>

#include "Naming.hpp"
#include "Util.hpp"

std::vector<Detect::Hit> Detect::Find(const std::vector<Targets::Target>& aTargets, const Chain::Graph& aGraph,
                                      const std::unordered_set<uint64_t>& aModHashes, const IsPicture& aIsPicture,
                                      const AddsFiles& aAddsFiles)
{
    std::vector<Hit> hits;
    for (const auto& target : aTargets)
    {
        Hit hit{target, {}, false, {}};
        for (const auto& path : Chain::Reachable(aGraph, target.path)) // sorted (std::set)
        {
            if (aModHashes.contains(Naming::PathHash(path)))
                hit.replaced.push_back(path);
        }
        if (hit.replaced.empty())
            continue;

        for (const auto& path : hit.replaced)
        {
            const auto lower = Util::Lower(path);
            if (Util::EndsWith(lower, ".xbm") && aIsPicture(path))
            {
                hit.convert = true;
                hit.reason = "replaces the picture " + path;
                break;
            }
            if ((Util::EndsWith(lower, ".mi") || Util::EndsWith(lower, ".mesh")) && aAddsFiles(path))
            {
                hit.convert = true;
                hit.reason = "its " + path + " references files the mods add";
                break;
            }
        }
        if (!hit.convert)
            hit.reason = "replaces no picture (only how it is shown)";
        hits.push_back(std::move(hit));
    }
    return hits;
}

std::vector<Detect::RowHit> Detect::FindRows(const std::vector<Looks::Row>& aRows,
                                             const std::unordered_set<uint64_t>& aModHashes,
                                             const IsPicture& aIsPicture)
{
    std::vector<RowHit> hits;
    for (size_t i = 0; i < aRows.size(); ++i)
    {
        const auto& row = aRows[i];
        if (!row.error.empty())
            continue;
        std::set<std::string> files{row.ent, row.app};
        for (const auto& part : row.parts)
            files.insert(part.mesh);
        files.insert(row.textures.begin(), row.textures.end());

        RowHit hit;
        hit.row = i;
        for (const auto& path : files) // sorted (std::set)
        {
            if (Util::Lower(path).rfind("engine\\", 0) != 0 && aModHashes.contains(Naming::PathHash(path)))
                hit.replaced.push_back(path);
        }
        if (hit.replaced.empty())
            continue;
        for (const auto& path : hit.replaced)
        {
            if (Util::EndsWith(Util::Lower(path), ".xbm") && aIsPicture(path))
                hit.pictures.push_back(path);
        }
        hit.convert = !hit.pictures.empty();
        hit.reason = hit.convert ? "replaces the picture " + hit.pictures.front()
                                 : "replaces no picture (only how it is shown)";
        hits.push_back(std::move(hit));
    }
    return hits;
}

bool Detect::HasGamma(const std::vector<uint8_t>& aMain)
{
    // The CR2W string table (offset at 40, size at 44) holds the property names that are written.
    // isGamma is written only when true (default values aren't written)
    if (aMain.size() < 48)
        return false;
    const auto offset = Util::Get<uint32_t>(aMain, 40);
    const auto size = Util::Get<uint32_t>(aMain, 44);
    if (offset > aMain.size() || size > aMain.size() - offset)
        return false;
    const std::string_view table(reinterpret_cast<const char*>(aMain.data() + offset), size);
    constexpr std::string_view name("isGamma");
    for (size_t pos = table.find(name); pos != std::string_view::npos; pos = table.find(name, pos + 1))
    {
        const bool startOk = pos == 0 || table[pos - 1] == '\0';
        const bool endOk = pos + name.size() == table.size() || table[pos + name.size()] == '\0';
        if (startOk && endOk)
            return true;
    }
    return false;
}
