// GameDir, Commit, WriteText and Detach are copied from AdCoexist (commit b91dac9, plugin/src/Coexist.cpp).
// Fix bugs in both copies. CollectArchives, LoadGenerated and Attach started as copies and differ now (AdCoexist's
// also notes the ep1 archives, registers its TweakXL file, and logs its ad catalog).
#include "Coexist.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#include <RED4ext/ResourceDepot.hpp>
#include <nlohmann/json.hpp>

#include "Archive.hpp"
#include "Convert.hpp"
#include "Naming.hpp"
#include "Pools.hpp"
#include "Report.hpp"
#include "Scan.hpp"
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
// Our pool files in IRF's data\variantPools start with this. They are removed and written again on every start, and
// removed when the game exits normally
constexpr std::string_view PoolPrefix = "PropCoexist-";
// The pools of the vanilla rows of entity categories that would otherwise have no enabled pool
constexpr std::string_view KeepOnPrefix = "PropCoexist-KeepOn-";
// In our CET mod's folder: shared with the settings screen, and pools.tsv for the plugin itself
constexpr const wchar_t* SettingsName = L"settings.tsv";
constexpr const wchar_t* StateName = L"state.tsv";
constexpr const wchar_t* PoolsName = L"pools.tsv";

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
std::vector<std::string> g_problems; // warnings and errors of this start, for the report

// What PropCoexistNative's functions and the exit use while the game runs. Process sets poolDir and previousEnabled
// when it has read our pools of the last starts, and the rest when it writes the pools
struct Runtime
{
    fs::path poolDir; // IRF's data\variantPools (empty if IRF's folders were not found)
    // The "enabled" of our mod pools at the last starts, by pool name. Kept in pools.tsv at the exit, so that a pool
    // not written at this start keeps it too
    std::map<std::string, bool> previousEnabled;
    // Our pool files of each mod, by the archive relative path (for ApplyWeights)
    std::map<std::string, std::vector<fs::path>> poolFiles;
    // For UpdateKeepOnPools: the vanilla rows of each entity category, and whether a converted mod changes an entity
    // row at this start
    std::map<std::string, std::vector<Pools::Variant>> entityCategories;
    bool entityChanges = false;
};
Runtime g_runtime;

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

fs::path CetModsDir(const fs::path& aGameDir)
{
    return aGameDir / L"bin" / L"x64" / L"plugins" / L"cyber_engine_tweaks" / L"mods";
}

// Our CET mod's folder
fs::path CetDir(const fs::path& aGameDir)
{
    return CetModsDir(aGameDir) / L"PropCoexist";
}

// IRF's CET mod folder
fs::path IrfDir(const fs::path& aGameDir)
{
    return CetModsDir(aGameDir) / L"InfiniteRandomizerFramework";
}

// The archives loaded by the game, split into mods and vanilla (in group order, which is the priority order)
struct Archives
{
    std::vector<Scan::Mod> mods; // relative to the game directory
    std::vector<std::string> vanilla;
    int32_t firstModGroup = -1;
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
Scan::FileSource ReadIndexes(Archives& aArchives)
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
    Scan::FileSource vanilla([](const std::string& aError) { LOG_ERROR("read %s", aError.c_str()); });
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

// Our pool files in IRF's folder (and leftovers of interrupted writes). Sets each mod pool's "enabled" in aEnabled by
// pool name (IRF's CET screen writes false when the user turns a pool off). KeepOn pools are always written enabled,
// so theirs is not kept
std::vector<fs::path> FindOurPools(const fs::path& aPoolDir, std::map<std::string, bool>& aEnabled)
{
    std::error_code ec;
    std::vector<fs::path> ours;
    for (const auto& entry : fs::directory_iterator(aPoolDir, ec))
    {
        if (entry.path().filename().string().rfind(PoolPrefix, 0) == 0)
            ours.push_back(entry.path());
    }
    for (const auto& path : ours)
    {
        const auto name = path.stem().string();
        std::string text;
        if (path.extension() == ".json" && name.rfind(KeepOnPrefix, 0) != 0 && ReadText(path, text))
        {
            const auto pool = nlohmann::json::parse(text, nullptr, false);
            if (pool.is_object() && pool.contains("enabled") && pool["enabled"].is_boolean())
                aEnabled[name] = pool["enabled"].get<bool>();
        }
    }
    return ours;
}

void RemoveFiles(const std::vector<fs::path>& aPaths)
{
    std::error_code ec;
    for (const auto& path : aPaths)
        fs::remove(path, ec);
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

std::string KeepOnName(const std::string& aCategory)
{
    return std::string(KeepOnPrefix) + FileSafe(aCategory);
}

// The pool files in IRF's folder (ours too with aIncludeOurs): name, category and enabled
std::vector<Pools::IrfPool> ReadIrfPools(const fs::path& aPoolDir, bool aIncludeOurs = false)
{
    std::vector<Pools::IrfPool> pools;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(aPoolDir, ec))
    {
        const auto fileName = entry.path().filename().string();
        if ((!aIncludeOurs && fileName.rfind(PoolPrefix, 0) == 0) || Lower(entry.path().extension().string()) != ".json")
            continue;
        std::string text;
        if (!ReadText(entry.path(), text))
            continue;
        const auto pool = nlohmann::json::parse(text, nullptr, false);
        if (!pool.is_object() || !pool.contains("name") || !pool["name"].is_string() || !pool.contains("category") ||
            !pool["category"].is_string())
            continue;
        const bool enabled = pool.contains("enabled") && pool["enabled"].is_boolean() && pool["enabled"].get<bool>();
        pools.push_back({pool["name"].get<std::string>(), pool["category"].get<std::string>(), enabled});
    }
    return pools;
}

bool WritePool(const fs::path& aFile, const std::string& aName, const std::string& aCategory, bool aEnabled,
               const std::vector<Pools::Variant>& aVariants, double aWeight)
{
    nlohmann::json pool;
    pool["name"] = aName;
    pool["enabled"] = aEnabled;
    pool["category"] = aCategory;
    pool["variants"] = nlohmann::json::array();
    for (const auto& variant : aVariants)
    {
        pool["variants"].push_back({{"resourcePath", variant.path},
                                    {"appearance", variant.appearance.empty() ? "default" : variant.appearance},
                                    {"weight", aWeight}});
    }
    return WriteText(aFile, pool.dump(2));
}

// Writes one pool per mod archive and category, with the mod's weight and the "enabled" of the previous file, and the
// KeepOn pools (always enabled, weight 1). Adds the mods' pool files to aPoolFiles
unsigned WritePools(const fs::path& aPoolDir, const Pools::Plan& aPlan, const Settings::Parsed& aSettings,
                    const std::function<bool(const Pools::Key&)>& aEnabled,
                    std::map<std::string, std::vector<fs::path>>& aPoolFiles)
{
    unsigned written = 0;
    for (const auto& [key, variants] : aPlan.modPools)
    {
        const auto& [archiveRelative, category] = key;
        const auto name = PoolName(archiveRelative, category);
        const auto file = aPoolDir / (name + ".json");
        if (WritePool(file, name, category, aEnabled(key), variants, Settings::Get(aSettings, archiveRelative).weight))
        {
            aPoolFiles[archiveRelative].push_back(file);
            ++written;
        }
    }
    for (const auto& [category, variants] : aPlan.keepOnPools)
    {
        const auto name = KeepOnName(category);
        if (WritePool(aPoolDir / (name + ".json"), name, category, true, variants, 1.0))
        {
            LOG_INFO("%s: no enabled pool, so its vanilla rows are written to %s", category.c_str(), name.c_str());
            ++written;
        }
    }
    return written;
}

std::vector<std::string> PoolNames(const std::map<std::string, std::vector<fs::path>>& aPoolFiles,
                                   const std::string& aArchiveRelative)
{
    std::vector<std::string> names;
    if (const auto it = aPoolFiles.find(aArchiveRelative); it != aPoolFiles.end())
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

void WriteState(const fs::path& aCetDir, const std::vector<Settings::StateRow>& aRows, bool aVanilla)
{
    std::error_code ec;
    if (!fs::is_directory(aCetDir, ec))
    {
        LOG_WARN("PropCoexist's CET mod folder was not found (%s). The settings screen will not work",
                 aCetDir.string().c_str());
        return;
    }
    WriteText(aCetDir / StateName, Settings::FormatState(aRows, aVanilla));
}

// What this start did, for the report
struct Outcome
{
    std::string result = "nothing was done";
    std::string categories = "not read";
    bool vanilla = false; // the vanilla switch in settings.tsv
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
    const auto irfData = IrfDir(aGameDir) / L"data";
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
    // The "enabled" of our pools at the last starts: from pools.tsv (written at the last normal exit), then from the
    // files still in IRF's folder (left by a crash or a forced exit), which are newer
    std::map<std::string, bool> previousEnabled;
    if (std::string text; ReadText(CetDir(aGameDir) / PoolsName, text))
        previousEnabled = Settings::ParsePools(text);
    RemoveFiles(FindOurPools(poolDir, previousEnabled));
    g_runtime.poolDir = poolDir;
    g_runtime.previousEnabled = previousEnabled;

    // Targets from IRF's categories: meshes (posters, magazines) and entity rows (vending machines)
    const auto targets = Targets::ReadCategories(categoryDir);
    for (const auto& line : targets.skipped)
        LOG_INFO("category not handled: %s", line.c_str());
    for (const auto& line : targets.errors)
        LOG_WARN("category: %s", line.c_str());
    std::set<std::string> handled;
    for (const auto& target : targets.targets)
        handled.insert(target.category);
    for (const auto& row : targets.entityRows)
        handled.insert(row.category);
    aOutcome.categories = std::to_string(handled.size()) + " handled (" + TargetCount(targets.targets.size()) + ", " +
                          std::to_string(targets.entityRows.size()) + " entity row(s)), " +
                          std::to_string(targets.skipped.size()) + " not handled";
    if (targets.targets.empty() && targets.entityRows.empty())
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

    // Chains from the targets to their textures, and what each entity row shows, in the vanilla files
    const auto followed = Scan::Follow(targets, vanilla);
    const auto& graph = followed.graph;
    const auto& looks = followed.looks;
    for (const auto& line : graph.errors)
        LOG_WARN("chain: %s", line.c_str());
    std::vector<std::string> rowCategories;
    std::map<std::string, std::vector<Pools::Variant>> entityCategories; // the vanilla rows of each category
    for (const auto& row : targets.entityRows)
    {
        rowCategories.push_back(row.category);
        entityCategories[row.category].push_back({row.path, row.appearance});
    }
    for (const auto& look : looks)
    {
        if (!look.error.empty())
            LOG_WARN("entity row %s %s: %s", look.ent.c_str(), look.name.c_str(), look.error.c_str());
    }
    LOG_INFO("%u target(s) and %u entity row(s) in IRF's categories, %u file(s) in the targets' chains, "
             "%u mod archive(s)",
             static_cast<unsigned>(targets.targets.size()), static_cast<unsigned>(looks.size()),
             static_cast<unsigned>(graph.references.size()), static_cast<unsigned>(archives.mods.size()));

    const Convert::FileReader readVanilla = [&](uint64_t aHash, Archive::File& aOut) {
        return vanilla.ReadOne(aHash, aOut);
    };

    // Pass 1: what each mod changes (in load order)
    Scan::Detector detector(targets, followed, vanilla, allModHashes);
    std::vector<Convert::ModChanges> changes;
    std::vector<const Scan::Mod*> changedMods; // the mod archive of each entry in changes
    for (const auto& mod : archives.mods)
    {
        auto found = detector.Find(mod);
        unsigned skipped = 0, converting = 0;
        for (const auto& hit : found.hits)
            ++(hit.convert ? converting : skipped);
        for (const auto& hit : found.rowHits)
            ++(hit.convert ? converting : skipped);
        if (skipped > 0)
        {
            LOG_INFO("%s: %u target(s) not converted (replaces no picture)", mod.relative.c_str(), skipped);
            aOutcome.noPicture.push_back(mod.relative + ": " + TargetCount(skipped));
        }
        if (converting == 0)
            continue;
        const auto setting = Settings::Get(aSettings, mod.relative);
        aRows.push_back({mod.relative, converting, setting.convert, {}});
        if (!setting.convert)
        {
            LOG_INFO("%s: %u target(s) not converted (turned off in the settings)", mod.relative.c_str(), converting);
            aOutcome.turnedOff.push_back(mod.relative + ": " + TargetCount(converting));
        }
        // Mods turned off stay here: they still take the original places in the game
        changes.push_back({mod.relative, setting.convert, std::move(found.hits), std::move(found.rowHits)});
        changedMods.push_back(&mod);
    }

    // Without PropCoexist's vanilla switch, the first mod in load order that changes a target keeps its original
    // place: it is not converted, and the files it replaces are not restored to vanilla
    auto owners = Convert::TakeOwners(changes, looks, rowCategories, aSettings.vanilla);
    if (!aSettings.vanilla)
        LOG_INFO("vanilla versions off: %u target(s) kept in the original place by the mod that wins the load order",
                 owners.keptTargets);

    // Pass 2: convert
    std::vector<Archive::File> files;
    std::unordered_set<uint64_t> written; // hashes already in files
    std::unordered_set<uint64_t> restore;
    std::map<Pools::Key, std::vector<Pools::Variant>> copies; // candidates of the copies
    std::vector<std::pair<std::string, unsigned>> convertedMods; // (archive, targets)
    unsigned convertedTargets = 0;
    for (size_t i = 0; i < changes.size(); ++i)
    {
        const auto& change = changes[i];
        if (!change.convert)
            continue;
        const auto& mod = *changedMods[i];
        const Convert::FileReader readMod = [&](uint64_t aHash, Archive::File& aOut) {
            return Scan::ReadModFile(mod, aHash, aOut);
        };
        unsigned converted = 0, copied = 0;
        std::vector<Convert::Result> results;
        results.push_back(Convert::Build(change.hits, graph, mod.relative, readMod, readVanilla));
        results.push_back(Convert::BuildRows(looks, rowCategories, change.rowHits, mod.relative, readMod, readVanilla));
        for (auto& result : results)
        {
            for (const auto& line : result.errors)
                LOG_ERROR("%s: %s", mod.relative.c_str(), line.c_str());
            for (auto& file : result.copies)
            {
                if (written.insert(file.hash).second)
                    files.push_back(std::move(file));
            }
            restore.insert(result.restore.begin(), result.restore.end());
            for (const auto& candidate : result.candidates)
                copies[{mod.relative, candidate.category}].push_back({candidate.path, candidate.appearance});
            converted += static_cast<unsigned>(result.candidates.size());
            copied += static_cast<unsigned>(result.copied.size());
            for (const auto& [original, newPath] : result.copied)
                LOG_INFO("  %s -> %s", original.c_str(), newPath.c_str());
        }
        convertedTargets += converted;
        convertedMods.emplace_back(mod.relative, converted);
        LOG_INFO("%s: converted %u target(s), %u file(s) copied, weight %g", mod.relative.c_str(), converted, copied,
                 Settings::Get(aSettings, mod.relative).weight);
    }
    if (convertedTargets == 0 && owners.keptTargets == 0)
    {
        LOG_INFO("nothing to convert (%llu ms)", static_cast<unsigned long long>(GetTickCount64() - started));
        aOutcome.result = "nothing to convert";
        return;
    }

    // The vanilla versions at the original paths (not for the files of the mods that keep the original places)
    for (auto hash : owners.keep)
        restore.erase(hash);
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

    bool archiveWritten = false;
    if (!files.empty())
    {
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
        archiveWritten = true;
    }

    // Pools: the copies, the kept targets where IRF's vanilla pool is off, and KeepOn pools for entity categories
    // that would have no enabled pool
    const std::function<bool(const Pools::Key&)> enabledOf = [&](const Pools::Key& aKey) {
        const auto it = previousEnabled.find(PoolName(aKey.first, aKey.second));
        return it == previousEnabled.end() || it->second;
    };
    std::map<std::string, unsigned> keptOf; // the targets each mod keeps in the original place, for the report
    for (const auto& [key, variants] : owners.kept)
        keptOf[key.first] += static_cast<unsigned>(variants.size());
    Pools::Input input;
    input.copies = std::move(copies);
    input.kept = std::move(owners.kept);
    input.irfPools = ReadIrfPools(poolDir);
    input.entityCategories = entityCategories;
    input.entityChanges = owners.entityChanges;
    input.enabled = enabledOf;
    const auto plan = Pools::Make(input);
    std::map<std::string, std::vector<fs::path>> poolFiles;
    const auto poolsWritten = WritePools(poolDir, plan, aSettings, enabledOf, poolFiles);
    for (auto& row : aRows)
        row.pools = PoolNames(poolFiles, row.archive);
    g_runtime.poolFiles = std::move(poolFiles);
    g_runtime.entityCategories = std::move(entityCategories);
    g_runtime.entityChanges = owners.entityChanges;
    for (const auto& [archive, count] : convertedMods)
    {
        // Pools the user turned off in IRF's screen (kept from the previous files)
        std::string off;
        for (const auto& [key, variants] : plan.modPools)
        {
            if (key.first == archive && !enabledOf(key))
                off += (off.empty() ? "" : ", ") + key.second;
        }
        char weight[32];
        std::snprintf(weight, sizeof(weight), "%g", Settings::Get(aSettings, archive).weight);
        const auto kept = keptOf[archive];
        aOutcome.converted.push_back(archive + ": " + TargetCount(count) +
                                     (kept > 0 ? ", " + std::to_string(kept) + " kept in the original place" : "") +
                                     ", weight " + weight + (off.empty() ? "" : ", turned off in IRF: " + off));
    }
    aOutcome.result = "converted " + TargetCount(convertedTargets) + " from " + std::to_string(convertedMods.size()) +
                      " mod(s)" +
                      (owners.keptTargets > 0 ? ", kept " + std::to_string(owners.keptTargets) + " in the original place"
                                              : "");
    const auto loaded = archiveWritten ? LoadGenerated(aDepot, archives.firstModGroup, cacheDir) : 0;
    LOG_INFO("converted %u target(s), kept %u: %u file(s) in the archive (%u restored), %u pool(s) written "
             "(%u KeepOn), loaded=%u, %llu ms",
             convertedTargets, owners.keptTargets, static_cast<unsigned>(files.size()),
             static_cast<unsigned>(restore.size()), poolsWritten, static_cast<unsigned>(plan.keepOnPools.size()), loaded,
             static_cast<unsigned long long>(GetTickCount64() - started));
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
    const auto init = IrfDir(aGameDir) / L"init.lua";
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
    start.vanilla = aOutcome.vanilla;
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
    const auto settings = ReadSettings(cetDir);
    outcome.vanilla = settings.vanilla;
    Process(aDepot, gameDir, settings, rows, outcome);
    WriteState(cetDir, rows, settings.vanilla);
    WriteReport(gameDir, outcome);
}
} // namespace

std::vector<std::pair<std::string, bool>> Coexist::UpdateKeepOnPools()
{
    std::vector<std::pair<std::string, bool>> written;
    if (!g_runtime.entityChanges)
        return written;
    for (const auto& change :
         Pools::KeepOnChanges(ReadIrfPools(g_runtime.poolDir, true), g_runtime.entityCategories, KeepOnName))
    {
        const auto name = KeepOnName(change.category);
        if (!WritePool(g_runtime.poolDir / (name + ".json"), name, change.category, change.enabled,
                       g_runtime.entityCategories[change.category], 1.0))
            continue;
        if (change.enabled)
            LOG_INFO("%s: no enabled pool after a change in IRF's screen, so its vanilla rows are on in %s",
                     change.category.c_str(), name.c_str());
        else
            LOG_INFO("%s: another pool is on again after a change in IRF's screen, so %s is off",
                     change.category.c_str(), name.c_str());
        written.emplace_back(name, change.enabled);
    }
    return written;
}

void Coexist::RemovePools()
{
    if (g_runtime.poolDir.empty())
        return;
    auto enabled = g_runtime.previousEnabled;
    const auto files = FindOurPools(g_runtime.poolDir, enabled);
    // Without pools.tsv, the files are the only record of the pools the user turned off: leave them for the next start
    if (!WriteText(CetDir(GameDir()) / PoolsName, Settings::FormatPools(enabled)))
    {
        LOG_ERROR("our pools are left in IRF's folder, since pools.tsv could not be written");
        return;
    }
    RemoveFiles(files);
    LOG_INFO("exit: %u pool file(s) removed from IRF's folder, %u pool(s) remembered in pools.tsv",
             static_cast<unsigned>(files.size()), static_cast<unsigned>(enabled.size()));
}

void Coexist::ApplyWeights()
{
    const auto settings = ReadSettings(CetDir(GameDir()));
    for (const auto& [archiveRelative, files] : g_runtime.poolFiles)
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
        // The report is written on every start, also when nothing can be converted
        Outcome outcome;
        outcome.result = "failed to start, nothing was converted";
        outcome.vanilla = ReadSettings(CetDir(GameDir())).vanilla;
        WriteReport(GameDir(), outcome);
        return false;
    }
    return true;
}

void Coexist::Detach()
{
    if (g_sdk && g_initializeArchivesAddr)
        g_sdk->hooking->Detach(g_handle, g_initializeArchivesAddr);
}
