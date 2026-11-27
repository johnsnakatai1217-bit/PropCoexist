// The hooks, the archive collection, the file source, writing through a temporary file and loading the generated
// archive are copied from AdCoexist (commit b91dac9, plugin/src/Coexist.cpp). Fix bugs in both copies.
#include "Coexist.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <RED4ext/ResourceDepot.hpp>
#include <nlohmann/json.hpp>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Convert.hpp"
#include "Detect.hpp"
#include "Naming.hpp"
#include "Oodle.hpp"
#include "Report.hpp"
#include "Settings.hpp"
#include "Targets.hpp"
#include "Util.hpp"

namespace fs = std::filesystem;

namespace
{
// IDs in the RED4ext address library
constexpr uint32_t InitializeArchivesId = 2892763485;
constexpr uint32_t LoadArchivesId = 3573367139;

constexpr const wchar_t* ArchiveName = L"props.archive";
// Our pool files in IRF's data\variantPools start with this. They are removed and written again on every start
constexpr std::string_view PoolPrefix = "PropCoexist-";
// In our CET mod's folder, shared with the settings screen
constexpr const wchar_t* SettingsName = L"settings.tsv";
constexpr const wchar_t* StateName = L"state.tsv";

using InitializeArchives_t = void (*)(RED4ext::ResourceDepot* aDepot);
using LoadArchives_t = void (*)(RED4ext::ResourceDepot* aDepot, RED4ext::ArchiveGroup& aGroup,
                                const RED4ext::DynArray<RED4ext::CString>& aArchivePaths,
                                RED4ext::DynArray<RED4ext::ResourcePath>& aLoadedResourcePaths, int32_t aMode,
                                uint8_t aFailSeverity);

RED4ext::v1::PluginHandle g_handle = nullptr;
const RED4ext::v1::Sdk* g_sdk = nullptr;
void* g_initializeArchivesAddr = nullptr;
InitializeArchives_t g_initializeArchivesOriginal = nullptr;
LoadArchives_t g_loadArchives = nullptr;
// The pool files written at this start, by the archive relative path (for ApplyWeights)
std::map<std::string, std::vector<fs::path>> g_poolFiles;
std::vector<std::string> g_problems; // warnings and errors of this start, for the report

// Logs a warning or an error and keeps it for the report
void Log(bool aError, const char* aFormat, ...)
{
    va_list args;
    va_start(args, aFormat);
    va_list copy;
    va_copy(copy, args);
    std::string text(static_cast<size_t>(std::max(std::vsnprintf(nullptr, 0, aFormat, copy), 0)), '\0');
    va_end(copy);
    std::vsnprintf(text.data(), text.size() + 1, aFormat, args);
    va_end(args);
    if (aError)
        g_sdk->logger->Error(g_handle, text.c_str());
    else
        g_sdk->logger->Warn(g_handle, text.c_str());
    g_problems.push_back((aError ? "error: " : "warning: ") + text);
}

#define LOG_INFO(...) g_sdk->logger->InfoF(g_handle, __VA_ARGS__)
#define LOG_WARN(...) Log(false, __VA_ARGS__)
#define LOG_ERROR(...) Log(true, __VA_ARGS__)

using Util::Lower;

fs::path GameDir()
{
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return fs::path(exe).parent_path().parent_path().parent_path();
}

// An archive in the mod folders
struct ModArchive
{
    fs::path path;
    std::string relative; // relative to the game directory
    std::unordered_set<uint64_t> hashes;
};

// The archives loaded by the game, split into mods and vanilla (in group order, which is the priority order)
struct Archives
{
    std::vector<ModArchive> mods;
    std::vector<std::string> vanilla;
    int32_t firstModGroup = -1;
};

// Reads files by hash from the first archive (in priority order) that contains them
class FileSource
{
public:
    void Add(const fs::path& aArchive, const std::vector<uint64_t>& aHashes)
    {
        for (auto hash : aHashes)
            m_archiveOf.try_emplace(hash, aArchive);
    }

    bool Contains(uint64_t aHash) const
    {
        return m_archiveOf.contains(aHash);
    }

    bool ReadOne(uint64_t aHash, Archive::File& aOut) const
    {
        const auto it = m_archiveOf.find(aHash);
        if (it == m_archiveOf.end())
            return false;
        const std::unordered_set<uint64_t> only{aHash};
        std::vector<Archive::File> files;
        std::string error;
        if (!Archive::Read(it->second, files, error, &only) || files.empty())
        {
            LOG_ERROR("read %s: %s", it->second.string().c_str(), error.c_str());
            return false;
        }
        aOut = std::move(files[0]);
        return true;
    }

private:
    std::unordered_map<uint64_t, fs::path> m_archiveOf;
};

// Splits the loaded archives into mods (archive\pc\mod, mods\) and vanilla, without reading them yet
Archives CollectArchives(RED4ext::ResourceDepot* aDepot, const fs::path& aGameDir)
{
    const auto gameDirText = Lower(aGameDir.string()) + "\\";
    const std::string modRoot = gameDirText + "archive\\pc\\mod\\";
    const std::string redmodRoot = gameDirText + "mods\\";

    Archives archives;
    for (uint32_t g = 0; g < aDepot->groups.size(); ++g)
    {
        const auto& group = aDepot->groups[g];
        for (uint32_t a = 0; a < group.archives.size(); ++a)
        {
            const std::string path = group.archives[a].path.c_str();
            const auto lower = Lower(path);
            if (lower.rfind(modRoot, 0) == 0 || lower.rfind(redmodRoot, 0) == 0)
            {
                if (archives.firstModGroup < 0)
                    archives.firstModGroup = static_cast<int32_t>(g);
                archives.mods.push_back({path, path.substr(gameDirText.size()), {}});
            }
            else
            {
                archives.vanilla.push_back(path);
            }
        }
    }
    return archives;
}

// Reads the archive indexes
FileSource ReadIndexes(Archives& aArchives)
{
    for (auto& mod : aArchives.mods)
    {
        std::vector<uint64_t> hashes;
        std::string error;
        if (Archive::ReadHashes(mod.path, hashes, error))
            mod.hashes.insert(hashes.begin(), hashes.end());
        else
            LOG_WARN("cannot read %s: %s", mod.relative.c_str(), error.c_str());
    }
    FileSource vanilla;
    for (const auto& path : aArchives.vanilla)
    {
        std::vector<uint64_t> hashes;
        std::string error;
        if (Archive::ReadHashes(path, hashes, error))
            vanilla.Add(path, hashes);
        else
            LOG_WARN("cannot read %s: %s", path.c_str(), error.c_str());
    }
    return vanilla;
}

// Decompresses a file's CR2W data and buffers
bool Decompress(const Archive::File& aFile, std::vector<uint8_t>& aMain, std::vector<std::vector<uint8_t>>& aBuffers)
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

bool ReadModFile(const ModArchive& aMod, uint64_t aHash, Archive::File& aOut)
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

// Renames a temporary file to its final name. Logs an error if it fails
bool Commit(const fs::path& aTemp, const fs::path& aPath)
{
    std::error_code ec;
    fs::rename(aTemp, aPath, ec);
    if (ec)
    {
        LOG_ERROR("cannot rename %s to %s (error %d)", aTemp.string().c_str(), aPath.filename().string().c_str(),
                  ec.value());
        return false;
    }
    return true;
}

// Writes a text file through a temporary file. Logs an error if it fails
bool WriteText(const fs::path& aPath, std::string_view aText)
{
    auto temp = aPath;
    temp += L".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(aText.data(), static_cast<std::streamsize>(aText.size()));
    out.close();
    if (!out)
    {
        LOG_ERROR("cannot write %s", temp.string().c_str());
        return false;
    }
    return Commit(temp, aPath);
}

bool ReadText(const fs::path& aPath, std::string& aOut)
{
    std::ifstream in(aPath, std::ios::binary);
    if (!in)
        return false;
    aOut.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

// Removes our pool files from IRF's folder (and leftovers of interrupted writes).
// Returns each removed pool's "enabled" by file name (IRF's CET screen writes false when the user turns a pool off)
std::map<std::string, bool> RemoveOurPools(const fs::path& aPoolDir)
{
    std::error_code ec;
    std::vector<fs::path> ours;
    for (const auto& entry : fs::directory_iterator(aPoolDir, ec))
    {
        if (entry.path().filename().string().rfind(PoolPrefix, 0) == 0)
            ours.push_back(entry.path());
    }
    std::map<std::string, bool> enabled;
    for (const auto& path : ours)
    {
        std::string text;
        if (path.extension() == ".json" && ReadText(path, text))
        {
            const auto pool = nlohmann::json::parse(text, nullptr, false);
            if (pool.is_object() && pool.contains("enabled") && pool["enabled"].is_boolean())
                enabled[path.filename().string()] = pool["enabled"].get<bool>();
        }
        fs::remove(path, ec);
    }
    return enabled;
}

// Letters, digits, - and _ only (used in file names)
std::string FileSafe(std::string_view aText)
{
    std::string out;
    for (char c : aText)
        out += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
    return out;
}

std::string PoolName(const std::string& aArchiveRelative, const std::string& aCategory)
{
    return std::string(PoolPrefix) + Naming::ArchiveId(aArchiveRelative).substr(0, 8) + "-" +
           FileSafe(fs::path(aArchiveRelative).stem().string()) + "-" + FileSafe(aCategory);
}

// Writes one pool per mod archive and category, with the mod's weight and the "enabled" of the previous file.
// Records the written files in g_poolFiles
unsigned WritePools(const fs::path& aPoolDir,
                    const std::map<std::pair<std::string, std::string>, std::vector<std::string>>& aPools,
                    const Settings::Parsed& aSettings, const std::map<std::string, bool>& aEnabled)
{
    unsigned written = 0;
    for (const auto& [key, paths] : aPools)
    {
        const auto& [archiveRelative, category] = key;
        const auto name = PoolName(archiveRelative, category);
        const auto fileName = name + ".json";
        const auto enabled = aEnabled.find(fileName);
        const auto weight = Settings::Get(aSettings, archiveRelative).weight;
        nlohmann::json pool;
        pool["name"] = name;
        pool["enabled"] = enabled == aEnabled.end() || enabled->second;
        pool["category"] = category;
        pool["variants"] = nlohmann::json::array();
        for (const auto& path : paths)
            pool["variants"].push_back({{"resourcePath", path}, {"appearance", "default"}, {"weight", weight}});
        if (WriteText(aPoolDir / fileName, pool.dump(2)))
        {
            g_poolFiles[archiveRelative].push_back(aPoolDir / fileName);
            ++written;
        }
    }
    return written;
}

std::vector<std::string> PoolNames(const std::string& aArchiveRelative)
{
    std::vector<std::string> names;
    if (const auto it = g_poolFiles.find(aArchiveRelative); it != g_poolFiles.end())
    {
        for (const auto& path : it->second)
            names.push_back(path.stem().string());
    }
    return names;
}

// Loads the generated archive as a group before the mods
uint32_t LoadGenerated(RED4ext::ResourceDepot* aDepot, int32_t aFirstModGroup, const fs::path& aCacheDir)
{
    const auto insertIndex = static_cast<uint32_t>(aFirstModGroup >= 0 ? aFirstModGroup : 0);
    const auto scope = aDepot->groups[insertIndex].scope;
    aDepot->groups.Emplace(aDepot->groups.Begin() + insertIndex);
    auto& group = aDepot->groups[insertIndex];
    group.basePath = (aCacheDir.string() + "\\").c_str();
    group.scope = scope;
    RED4ext::DynArray<RED4ext::CString> paths;
    paths.PushBack(RED4ext::CString((aCacheDir / ArchiveName).string().c_str()));
    RED4ext::DynArray<RED4ext::ResourcePath> loaded;
    g_loadArchives(nullptr, group, paths, loaded, 0, 2);
    return static_cast<uint32_t>(loaded.size());
}

fs::path CetDir(const fs::path& aGameDir)
{
    return aGameDir / L"bin" / L"x64" / L"plugins" / L"cyber_engine_tweaks" / L"mods" / L"PropCoexist";
}

// settings.tsv in our CET mod's folder (the defaults if there is none)
Settings::Parsed ReadSettings(const fs::path& aCetDir)
{
    std::string text;
    if (!ReadText(aCetDir / SettingsName, text))
        return {};
    auto settings = Settings::Parse(text);
    for (const auto& line : settings.errors)
        LOG_WARN("settings: line not read: %s", line.c_str());
    return settings;
}

void WriteState(const fs::path& aCetDir, const std::vector<Settings::StateRow>& aRows)
{
    std::error_code ec;
    if (!fs::is_directory(aCetDir, ec))
    {
        LOG_WARN("PropCoexist's CET mod folder was not found (%s). The settings screen will not work",
                 aCetDir.string().c_str());
        return;
    }
    WriteText(aCetDir / StateName, Settings::FormatState(aRows));
}

// What this start did, for the report
struct Outcome
{
    std::string result = "nothing was done";
    std::string categories = "not read";
    unsigned modArchives = 0;
    std::vector<std::string> converted;
    std::vector<std::string> turnedOff;
    std::vector<std::string> noPicture;
};

std::string TargetCount(size_t aCount)
{
    return std::to_string(aCount) + " target(s)";
}

// Converts the mods. Adds a row to aRows for each mod with targets to convert
void Process(RED4ext::ResourceDepot* aDepot, const fs::path& aGameDir, const Settings::Parsed& aSettings,
             std::vector<Settings::StateRow>& aRows, Outcome& aOutcome)
{
    const auto started = GetTickCount64();
    const auto cacheDir = aGameDir / L"r6" / L"cache" / L"PropCoexist";
    const auto irfData = aGameDir / L"bin" / L"x64" / L"plugins" / L"cyber_engine_tweaks" / L"mods" /
                         L"InfiniteRandomizerFramework" / L"data";
    const auto categoryDir = irfData / L"categories";
    const auto poolDir = irfData / L"variantPools";

    std::error_code ec;
    fs::create_directories(cacheDir, ec);
    fs::remove(cacheDir / ArchiveName, ec);
    if (!fs::is_directory(categoryDir, ec) || !fs::is_directory(poolDir, ec))
    {
        LOG_ERROR("IRF's data folders were not found (%s). Is Infinite Randomizer Framework installed?",
                  irfData.string().c_str());
        aOutcome.result = "IRF's data folders were not found";
        return;
    }
    const auto previousEnabled = RemoveOurPools(poolDir);

    // Targets from IRF's categories
    const auto targets = Targets::ReadCategories(categoryDir);
    for (const auto& line : targets.skipped)
        LOG_INFO("category not handled: %s", line.c_str());
    for (const auto& line : targets.errors)
        LOG_WARN("category: %s", line.c_str());
    std::set<std::string> handled;
    for (const auto& target : targets.targets)
        handled.insert(target.category);
    aOutcome.categories = std::to_string(handled.size()) + " handled (" + TargetCount(targets.targets.size()) + "), " +
                          std::to_string(targets.skipped.size()) + " not handled";
    if (targets.targets.empty())
    {
        LOG_INFO("no categories to handle");
        aOutcome.result = "no IRF categories to handle";
        return;
    }

    auto archives = CollectArchives(aDepot, aGameDir);
    aOutcome.modArchives = static_cast<unsigned>(archives.mods.size());
    const auto vanilla = ReadIndexes(archives);
    std::unordered_set<uint64_t> allModHashes;
    for (const auto& mod : archives.mods)
        allModHashes.insert(mod.hashes.begin(), mod.hashes.end());

    // Chains from the targets to their textures, in the vanilla files
    const Chain::Exists vanillaExists = [&](uint64_t aHash) { return vanilla.Contains(aHash); };
    const Chain::Reader readVanillaCr2w = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                              std::vector<std::vector<uint8_t>>& aBuffers) {
        Archive::File file;
        return vanilla.ReadOne(aHash, file) && Decompress(file, aMain, aBuffers);
    };
    std::vector<std::string> roots;
    for (const auto& target : targets.targets)
        roots.push_back(target.path);
    const auto graph = Chain::Follow(roots, readVanillaCr2w, vanillaExists);
    for (const auto& line : graph.errors)
        LOG_WARN("chain: %s", line.c_str());
    LOG_INFO("%u target(s) in IRF's categories, %u file(s) in their chains, %u mod archive(s)",
             static_cast<unsigned>(targets.targets.size()), static_cast<unsigned>(graph.references.size()),
             static_cast<unsigned>(archives.mods.size()));

    std::unordered_map<std::string, bool> pictureCache;
    const Detect::IsPicture isPicture = [&](const std::string& aPath) {
        if (const auto it = pictureCache.find(aPath); it != pictureCache.end())
            return it->second;
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        const bool picture = readVanillaCr2w(Naming::PathHash(aPath), main, buffers) && Detect::HasGamma(main);
        return pictureCache[aPath] = picture;
    };
    const Convert::FileReader readVanilla = [&](uint64_t aHash, Archive::File& aOut) {
        return vanilla.ReadOne(aHash, aOut);
    };

    std::vector<Archive::File> files;
    std::unordered_set<uint64_t> written; // hashes already in files
    std::unordered_set<uint64_t> restore;
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> pools; // (archive, category) -> paths
    std::vector<std::pair<std::string, unsigned>> convertedMods;                     // (archive, targets)
    unsigned convertedTargets = 0;
    for (const auto& mod : archives.mods)
    {
        const Detect::AddsFiles addsFiles = [&](const std::string& aPath) {
            Archive::File file;
            std::vector<uint8_t> main;
            std::vector<std::vector<uint8_t>> buffers;
            std::vector<std::string> references;
            std::string error;
            const Chain::Exists anyFile = [&](uint64_t aHash) {
                return vanilla.Contains(aHash) || allModHashes.contains(aHash);
            };
            if (!ReadModFile(mod, Naming::PathHash(aPath), file) || !Decompress(file, main, buffers) ||
                !Chain::References(main, buffers, anyFile, references, error))
            {
                return false;
            }
            return std::any_of(references.begin(), references.end(), [&](const std::string& aReference) {
                const auto hash = Naming::PathHash(aReference);
                return !vanilla.Contains(hash) && allModHashes.contains(hash);
            });
        };
        const auto hits = Detect::Find(targets.targets, graph, mod.hashes, isPicture, addsFiles);
        if (hits.empty())
            continue;

        unsigned skipped = 0;
        for (const auto& hit : hits)
            skipped += hit.convert ? 0 : 1;
        if (skipped > 0)
        {
            LOG_INFO("%s: %u target(s) not converted (replaces no picture)", mod.relative.c_str(), skipped);
            aOutcome.noPicture.push_back(mod.relative + ": " + TargetCount(skipped));
        }
        if (skipped == hits.size())
            continue;
        const auto setting = Settings::Get(aSettings, mod.relative);
        aRows.push_back({mod.relative, static_cast<unsigned>(hits.size()) - skipped, setting.convert, {}});
        if (!setting.convert)
        {
            LOG_INFO("%s: %u target(s) not converted (turned off in the settings)", mod.relative.c_str(),
                     aRows.back().targets);
            aOutcome.turnedOff.push_back(mod.relative + ": " + TargetCount(aRows.back().targets));
            continue;
        }

        const Convert::FileReader readMod = [&](uint64_t aHash, Archive::File& aOut) {
            return ReadModFile(mod, aHash, aOut);
        };
        auto result = Convert::Build(hits, graph, mod.relative, readMod, readVanilla);
        for (const auto& line : result.errors)
            LOG_ERROR("%s: %s", mod.relative.c_str(), line.c_str());
        for (auto& file : result.copies)
        {
            if (written.insert(file.hash).second)
                files.push_back(std::move(file));
        }
        restore.insert(result.restore.begin(), result.restore.end());
        for (const auto& candidate : result.candidates)
            pools[{mod.relative, candidate.category}].push_back(candidate.path);
        convertedTargets += static_cast<unsigned>(result.candidates.size());
        convertedMods.emplace_back(mod.relative, static_cast<unsigned>(result.candidates.size()));
        LOG_INFO("%s: converted %u target(s), %u file(s) copied, weight %g", mod.relative.c_str(),
                 static_cast<unsigned>(result.candidates.size()), static_cast<unsigned>(result.copied.size()),
                 setting.weight);
        for (const auto& [original, newPath] : result.copied)
            LOG_INFO("  %s -> %s", original.c_str(), newPath.c_str());
    }
    if (convertedTargets == 0)
    {
        LOG_INFO("nothing to convert (%llu ms)", static_cast<unsigned long long>(GetTickCount64() - started));
        aOutcome.result = "nothing to convert";
        return;
    }

    // The vanilla versions at the original paths
    for (auto hash : restore)
    {
        Archive::File file;
        if (written.contains(hash))
            continue;
        if (vanilla.ReadOne(hash, file))
        {
            written.insert(hash);
            files.push_back(std::move(file));
        }
        else
        {
            LOG_ERROR("vanilla file %016llx to restore was not found", static_cast<unsigned long long>(hash));
        }
    }

    const auto archivePath = cacheDir / ArchiveName;
    auto temp = archivePath;
    temp += L".tmp";
    std::string error;
    if (!Archive::Write(temp, files, error))
    {
        LOG_ERROR("write %s: %s", archivePath.string().c_str(), error.c_str());
        aOutcome.result = "the generated archive could not be written";
        return;
    }
    if (!Commit(temp, archivePath))
    {
        aOutcome.result = "the generated archive could not be written";
        return;
    }
    const auto poolsWritten = WritePools(poolDir, pools, aSettings, previousEnabled);
    for (auto& row : aRows)
        row.pools = PoolNames(row.archive);
    for (const auto& [archive, count] : convertedMods)
    {
        // Pools the user turned off in IRF's screen (kept from the previous files)
        std::string off;
        for (const auto& [key, paths] : pools)
        {
            const auto enabled = previousEnabled.find(PoolName(key.first, key.second) + ".json");
            if (key.first == archive && enabled != previousEnabled.end() && !enabled->second)
                off += (off.empty() ? "" : ", ") + key.second;
        }
        char weight[32];
        std::snprintf(weight, sizeof(weight), "%g", Settings::Get(aSettings, archive).weight);
        aOutcome.converted.push_back(archive + ": " + TargetCount(count) + ", weight " + weight +
                                     (off.empty() ? "" : ", turned off in IRF: " + off));
    }
    aOutcome.result = "converted " + TargetCount(convertedTargets) + " from " + std::to_string(convertedMods.size()) +
                      " mod(s)";
    const auto loaded = LoadGenerated(aDepot, archives.firstModGroup, cacheDir);
    LOG_INFO("converted %u target(s): %u file(s) in the archive (%u restored), %u pool(s) written, loaded=%u, %llu ms",
             convertedTargets, static_cast<unsigned>(files.size()), static_cast<unsigned>(restore.size()), poolsWritten,
             loaded, static_cast<unsigned long long>(GetTickCount64() - started));
}

// ---- Report -----------------------------------------------------------------------------------------------------
// Now, ModuleVersion and ModManager are copied from AdCoexist (commit f885f45, plugin/src/Coexist.cpp)

std::string Now()
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char text[32];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay, time.wHour,
                  time.wMinute, time.wSecond);
    return text;
}

// The product version of a loaded DLL, e.g. "1.31.1"
std::string ModuleVersion(const wchar_t* aName)
{
    const auto module = GetModuleHandleW(aName);
    if (!module)
        return "not loaded";
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    DWORD ignored = 0;
    const auto size = GetFileVersionInfoSizeW(path, &ignored);
    std::vector<uint8_t> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (size == 0 || !GetFileVersionInfoW(path, 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info)
    {
        return "loaded, version unknown";
    }
    return std::to_string(HIWORD(info->dwProductVersionMS)) + "." + std::to_string(LOWORD(info->dwProductVersionMS)) +
           "." + std::to_string(HIWORD(info->dwProductVersionLS));
}

// How the mods were installed. MO2 loads its virtual file system DLL into the game. Vortex puts a marker file in
// the folders it deploys to, so the marker in our own folder means PropCoexist was deployed by Vortex
std::string ModManager()
{
    if (GetModuleHandleW(L"usvfs_x64.dll"))
        return "MO2";
    HMODULE self = nullptr;
    wchar_t path[MAX_PATH]{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ModManager), &self) &&
        GetModuleFileNameW(self, path, MAX_PATH))
    {
        std::error_code ec;
        if (fs::exists(fs::path(path).parent_path() / L"__folder_managed_by_vortex", ec))
            return "Vortex";
    }
    return "manual";
}

// IRF's DLL has no version resource, so the version is read from its CET mod (version = "1.1.1" in init.lua)
std::string IrfVersion(const fs::path& aGameDir)
{
    if (!GetModuleHandleW(L"InfiniteRandomizerFrameworkNative.dll"))
        return "not loaded";
    std::string text;
    const auto init = aGameDir / L"bin" / L"x64" / L"plugins" / L"cyber_engine_tweaks" / L"mods" /
                      L"InfiniteRandomizerFramework" / L"init.lua";
    std::smatch match;
    if (ReadText(init, text) && std::regex_search(text, match, std::regex(R"(version\s*=\s*"([^"]+)\")")))
        return match[1].str();
    return "loaded, version unknown";
}

// Writes red4ext\logs\propcoexist-report.txt
void WriteReport(const fs::path& aGameDir, const Outcome& aOutcome)
{
    const auto* game = g_sdk->runtime;
    Report::Start start;
    start.time = Now();
    start.propcoexist = std::to_string(PROPCOEXIST_VERSION_MAJOR) + "." + std::to_string(PROPCOEXIST_VERSION_MINOR) +
                        "." + std::to_string(PROPCOEXIST_VERSION_PATCH);
    start.game = std::to_string(game->major) + "." + std::to_string(game->minor) + "." + std::to_string(game->patch);
    start.red4ext = ModuleVersion(L"RED4ext.dll");
    start.cet = ModuleVersion(L"cyber_engine_tweaks.asi");
    start.irf = IrfVersion(aGameDir);
    start.modManager = ModManager();
    start.categories = aOutcome.categories;
    start.modArchives = aOutcome.modArchives;
    start.result = aOutcome.result;
    start.converted = aOutcome.converted;
    start.turnedOff = aOutcome.turnedOff;
    start.noPicture = aOutcome.noPicture;
    for (const auto& problem : g_problems)
        start.problems.push_back(Report::HidePath(problem, aGameDir.string()));
    // Written directly (no temporary file): only people read it
    std::ofstream(aGameDir / L"red4ext" / L"logs" / L"propcoexist-report.txt", std::ios::binary | std::ios::trunc)
        << Report::Compose(start);
}

void OnInitializeArchives(RED4ext::ResourceDepot* aDepot)
{
    g_initializeArchivesOriginal(aDepot);
    const auto gameDir = GameDir();
    const auto cetDir = CetDir(gameDir);
    std::vector<Settings::StateRow> rows;
    Outcome outcome;
    Process(aDepot, gameDir, ReadSettings(cetDir), rows, outcome);
    WriteState(cetDir, rows);
    WriteReport(gameDir, outcome);
}
} // namespace

void Coexist::ApplyWeights()
{
    const auto settings = ReadSettings(CetDir(GameDir()));
    for (const auto& [archiveRelative, files] : g_poolFiles)
    {
        const auto weight = Settings::Get(settings, archiveRelative).weight;
        unsigned changed = 0;
        for (const auto& path : files)
        {
            std::string text;
            auto pool = ReadText(path, text) ? nlohmann::json::parse(text, nullptr, false) : nlohmann::json();
            if (!pool.is_object() || !pool.contains("variants") || !pool["variants"].is_array())
            {
                LOG_ERROR("cannot read %s", path.string().c_str());
                continue;
            }
            bool differs = false;
            for (auto& variant : pool["variants"])
            {
                if (variant.is_object() && (!variant.contains("weight") || variant["weight"] != weight))
                {
                    variant["weight"] = weight;
                    differs = true;
                }
            }
            if (differs && WriteText(path, pool.dump(2)))
                ++changed;
        }
        if (changed > 0)
            LOG_INFO("%s: weight %g written to %u pool file(s)", archiveRelative.c_str(), weight, changed);
    }
}

bool Coexist::Attach(RED4ext::v1::PluginHandle aHandle, const RED4ext::v1::Sdk* aSdk)
{
    g_handle = aHandle;
    g_sdk = aSdk;

    g_loadArchives = reinterpret_cast<LoadArchives_t>(RED4ext::UniversalRelocBase::Resolve(LoadArchivesId));
    g_initializeArchivesAddr = reinterpret_cast<void*>(RED4ext::UniversalRelocBase::Resolve(InitializeArchivesId));
    if (!g_loadArchives || !g_initializeArchivesAddr ||
        !g_sdk->hooking->Attach(g_handle, g_initializeArchivesAddr, reinterpret_cast<void*>(&OnInitializeArchives),
                                reinterpret_cast<void**>(&g_initializeArchivesOriginal)))
    {
        LOG_ERROR("failed to hook ResourceDepot::InitializeArchives");
        g_initializeArchivesAddr = nullptr;
        return false;
    }
    return true;
}

void Coexist::Detach()
{
    if (g_sdk && g_initializeArchivesAddr)
        g_sdk->hooking->Detach(g_handle, g_initializeArchivesAddr);
}
