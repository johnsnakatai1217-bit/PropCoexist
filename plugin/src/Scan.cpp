// FileSource started as a copy of AdCoexist's (commit b91dac9, plugin/src/Coexist.cpp) and differs from it now.
// When fixing a bug in it, check AdCoexist's too
#include "Scan.hpp"

#include <algorithm>

#include "Naming.hpp"
#include "Oodle.hpp"

namespace fs = std::filesystem;

bool Scan::Decompress(const Archive::File& aFile, std::vector<uint8_t>& aMain,
                      std::vector<std::vector<uint8_t>>& aBuffers)
{
    aBuffers.clear();
    std::string error;
    for (size_t i = 0; i < aFile.segments.size(); ++i)
    {
        std::vector<uint8_t> data;
        if (!Oodle::DecompressSegment(aFile.segments[i].data, aFile.segments[i].size, data, error))
            return false;
        if (i == 0)
            aMain = std::move(data);
        else
            aBuffers.push_back(std::move(data));
    }
    return !aFile.segments.empty();
}

Scan::FileSource::FileSource(std::function<void(const std::string&)> aOnError)
    : m_onError(std::move(aOnError))
{
}

void Scan::FileSource::Add(const fs::path& aArchive, const std::vector<uint64_t>& aHashes)
{
    for (auto hash : aHashes)
        m_archiveOf.try_emplace(hash, aArchive);
}

bool Scan::FileSource::Contains(uint64_t aHash) const
{
    return m_archiveOf.contains(aHash);
}

bool Scan::FileSource::ReadOne(uint64_t aHash, Archive::File& aOut) const
{
    const auto it = m_archiveOf.find(aHash);
    if (it == m_archiveOf.end())
        return false;
    const std::unordered_set<uint64_t> only{aHash};
    std::vector<Archive::File> files;
    std::string error;
    if (!Archive::Read(it->second, files, error, &only) || files.empty())
    {
        if (m_onError)
            m_onError(it->second.string() + ": " + error);
        return false;
    }
    aOut = std::move(files[0]);
    return true;
}

bool Scan::FileSource::ReadCr2w(uint64_t aHash, std::vector<uint8_t>& aMain,
                                std::vector<std::vector<uint8_t>>& aBuffers) const
{
    Archive::File file;
    return ReadOne(aHash, file) && Decompress(file, aMain, aBuffers);
}

bool Scan::ReadModFile(const Mod& aMod, uint64_t aHash, Archive::File& aOut)
{
    if (!aMod.hashes.contains(aHash))
        return false;
    const std::unordered_set<uint64_t> only{aHash};
    std::vector<Archive::File> files;
    std::string error;
    if (!Archive::Read(aMod.path, files, error, &only) || files.empty())
        return false;
    aOut = std::move(files[0]);
    return true;
}

Scan::Followed Scan::Follow(const Targets::Result& aTargets, const FileSource& aVanilla)
{
    const Chain::Exists exists = [&](uint64_t aHash) { return aVanilla.Contains(aHash); };
    const Chain::Reader read = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                   std::vector<std::vector<uint8_t>>& aBuffers) {
        return aVanilla.ReadCr2w(aHash, aMain, aBuffers);
    };
    Followed followed;
    std::vector<std::string> roots;
    for (const auto& target : aTargets.targets)
        roots.push_back(target.path);
    followed.graph = Chain::Follow(roots, read, exists);
    std::vector<std::pair<std::string, std::string>> rows;
    for (const auto& row : aTargets.entityRows)
        rows.emplace_back(row.path, row.appearance);
    followed.looks = Looks::Resolve(rows, read);
    return followed;
}

Scan::Detector::Detector(const Targets::Result& aTargets, const Followed& aFollowed, const FileSource& aVanilla,
                         const std::unordered_set<uint64_t>& aAllModHashes)
    : m_targets(aTargets)
    , m_followed(aFollowed)
    , m_vanilla(aVanilla)
    , m_allModHashes(aAllModHashes)
{
}

Scan::Changes Scan::Detector::Find(const Mod& aMod)
{
    const Detect::IsPicture isPicture = [&](const std::string& aPath) { return IsPicture(aPath); };
    const Detect::AddsFiles addsFiles = [&](const std::string& aPath) { return AddsFiles(aMod, aPath); };
    Changes changes;
    changes.hits = Detect::Find(m_targets.targets, m_followed.graph, aMod.hashes, isPicture, addsFiles);
    changes.rowHits = Detect::FindRows(m_followed.looks, aMod.hashes, isPicture);
    return changes;
}

bool Scan::Detector::IsPicture(const std::string& aPath)
{
    if (const auto it = m_pictures.find(aPath); it != m_pictures.end())
        return it->second;
    std::vector<uint8_t> main;
    std::vector<std::vector<uint8_t>> buffers;
    const bool picture = m_vanilla.ReadCr2w(Naming::PathHash(aPath), main, buffers) && Detect::HasGamma(main);
    return m_pictures[aPath] = picture;
}

// True if the mod's version of the file references a file that no vanilla archive has and some mod archive has
bool Scan::Detector::AddsFiles(const Mod& aMod, const std::string& aPath) const
{
    Archive::File file;
    std::vector<uint8_t> main;
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<std::string> references;
    std::string error;
    const Chain::Exists anyFile = [&](uint64_t aHash) {
        return m_vanilla.Contains(aHash) || m_allModHashes.contains(aHash);
    };
    if (!ReadModFile(aMod, Naming::PathHash(aPath), file) || !Decompress(file, main, buffers) ||
        !Chain::References(main, buffers, anyFile, references, error))
    {
        return false;
    }
    return std::any_of(references.begin(), references.end(), [&](const std::string& aReference) {
        const auto hash = Naming::PathHash(aReference);
        return !m_vanilla.Contains(hash) && m_allModHashes.contains(hash);
    });
}
