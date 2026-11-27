// Development tool: runs the target and detection steps outside the game and prints the result.
// It only reads the game directory, the categories and the mod archives, and never writes to them.
//
// Usage:
//   PropCoexistScanTool --game <game dir> --categories <IRF data\categories dir> --mods <dir with .archive files>
#include <Windows.h>

#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Convert.hpp"
#include "Detect.hpp"
#include "Util.hpp"
#include "Naming.hpp"
#include "Oodle.hpp"
#include "Targets.hpp"

namespace fs = std::filesystem;

int main(int argc, char** argv)
{
    std::map<std::string, std::string> args;
    for (int i = 1; i + 1 < argc; i += 2)
        args[argv[i]] = argv[i + 1];
    if (!args.contains("--game") || !args.contains("--categories") || !args.contains("--mods"))
    {
        std::fprintf(stderr, "usage: --game <dir> --categories <dir> --mods <dir>\n");
        return 2;
    }
    const fs::path game = args["--game"];
    if (!LoadLibraryW((game / L"bin" / L"x64" / L"oo2ext_7_win64.dll").c_str()))
    {
        std::fprintf(stderr, "cannot load oo2ext_7_win64.dll\n");
        return 1;
    }

    // Targets
    const auto targets = Targets::ReadCategories(args["--categories"]);
    std::printf("targets: %zu\n", targets.targets.size());
    for (const auto& line : targets.skipped)
        std::printf("  skipped category: %s\n", line.c_str());
    for (const auto& line : targets.errors)
        std::printf("  category error: %s\n", line.c_str());

    // Vanilla index (content and ep1, first archive wins)
    std::unordered_map<uint64_t, fs::path> vanilla;
    for (const auto* dir : {L"content", L"ep1"})
    {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(game / L"archive" / L"pc" / dir, ec))
        {
            if (entry.path().extension() != L".archive")
                continue;
            std::vector<uint64_t> hashes;
            std::string error;
            if (Archive::ReadHashes(entry.path(), hashes, error))
                for (auto hash : hashes)
                    vanilla.try_emplace(hash, entry.path());
        }
    }
    const Chain::Exists exists = [&](uint64_t aHash) { return vanilla.contains(aHash); };
    const Chain::Reader read = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                   std::vector<std::vector<uint8_t>>& aBuffers) {
        const auto it = vanilla.find(aHash);
        if (it == vanilla.end())
            return false;
        const std::unordered_set<uint64_t> only{aHash};
        std::vector<Archive::File> files;
        std::string error;
        if (!Archive::Read(it->second, files, error, &only) || files.empty() || files[0].segments.empty())
            return false;
        aBuffers.clear();
        for (size_t i = 0; i < files[0].segments.size(); ++i)
        {
            std::vector<uint8_t> data;
            if (!Oodle::DecompressSegment(files[0].segments[i].data, files[0].segments[i].size, data, error))
                return false;
            if (i == 0)
                aMain = std::move(data);
            else
                aBuffers.push_back(std::move(data));
        }
        return true;
    };

    std::vector<std::string> roots;
    for (const auto& target : targets.targets)
        roots.push_back(target.path);
    const auto graph = Chain::Follow(roots, read, exists);
    std::printf("files in the chains: %zu\n", graph.references.size());
    for (const auto& line : graph.errors)
        std::printf("  chain error: %s\n", line.c_str());

    // With --chains <text>: the files reachable from each target whose path contains <text> ("picture" marks the
    // textures that Detect treats as pictures)
    if (args.contains("--chains"))
    {
        for (const auto& target : targets.targets)
        {
            if (target.path.find(args["--chains"]) == std::string::npos)
                continue;
            std::printf("chain of %s (%s)\n", target.path.c_str(), target.category.c_str());
            for (const auto& path : Chain::Reachable(graph, target.path))
            {
                std::vector<uint8_t> main;
                std::vector<std::vector<uint8_t>> buffers;
                const bool picture = path.ends_with(".xbm") && read(Naming::PathHash(path), main, buffers) &&
                                     Detect::HasGamma(main);
                std::printf("  %s%s\n", path.c_str(), picture ? "  picture" : "");
            }
        }
    }

    // Mods: read all indexes first (files that some mod adds are needed to judge a replaced .mi or .mesh)
    std::vector<std::pair<fs::path, std::unordered_set<uint64_t>>> mods;
    std::unordered_set<uint64_t> allModHashes;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(args["--mods"], ec); it != fs::recursive_directory_iterator();
         it.increment(ec))
    {
        if (ec || it->path().extension() != L".archive")
            continue;
        std::vector<uint64_t> list;
        std::string error;
        if (!Archive::ReadHashes(it->path(), list, error))
        {
            std::printf("%s: %s\n", it->path().string().c_str(), error.c_str());
            continue;
        }
        allModHashes.insert(list.begin(), list.end());
        mods.emplace_back(it->path(), std::unordered_set<uint64_t>(list.begin(), list.end()));
    }

    std::unordered_map<std::string, bool> pictureCache;
    const Detect::IsPicture isPicture = [&](const std::string& aPath) {
        if (const auto it = pictureCache.find(aPath); it != pictureCache.end())
            return it->second;
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        const bool picture = read(Naming::PathHash(aPath), main, buffers) && Detect::HasGamma(main);
        return pictureCache[aPath] = picture;
    };

    for (const auto& [modPath, hashes] : mods)
    {
        const Detect::AddsFiles addsFiles = [&](const std::string& aPath) {
            const std::unordered_set<uint64_t> only{Naming::PathHash(aPath)};
            std::vector<Archive::File> files;
            std::string error;
            if (!Archive::Read(modPath, files, error, &only) || files.empty())
                return false;
            std::vector<uint8_t> main;
            std::vector<std::vector<uint8_t>> buffers;
            for (size_t i = 0; i < files[0].segments.size(); ++i)
            {
                std::vector<uint8_t> data;
                if (!Oodle::DecompressSegment(files[0].segments[i].data, files[0].segments[i].size, data, error))
                    return false;
                (i == 0 ? main : buffers.emplace_back()) = std::move(data);
            }
            std::vector<std::string> references;
            const Chain::Exists anyFile = [&](uint64_t aHash) {
                return vanilla.contains(aHash) || allModHashes.contains(aHash);
            };
            if (!Chain::References(main, buffers, anyFile, references, error))
                return false;
            for (const auto& reference : references)
            {
                const auto hash = Naming::PathHash(reference);
                if (!vanilla.contains(hash) && allModHashes.contains(hash))
                    return true;
            }
            return false;
        };

        const auto hits = Detect::Find(targets.targets, graph, hashes, isPicture, addsFiles);
        size_t converted = 0;
        for (const auto& hit : hits)
            converted += hit.convert ? 1 : 0;
        std::printf("\n%s: %zu files, %zu targets touched, %zu converted\n", modPath.filename().string().c_str(),
                    hashes.size(), hits.size(), converted);

        // Group the targets by the files that changed them
        std::map<std::string, std::vector<std::string>> groups;
        for (const auto& hit : hits)
        {
            std::string key = hit.convert ? "[convert] " : "[skip] ";
            for (size_t i = 0; i < hit.replaced.size(); ++i)
                key += (i ? " + " : "") + fs::path(hit.replaced[i]).filename().string();
            groups[key].push_back(hit.target.category + ":" + fs::path(hit.target.path).filename().string());
        }
        for (const auto& [key, list2] : groups)
        {
            std::printf("  %s\n   ->", key.c_str());
            for (const auto& target : list2)
                std::printf(" %s", target.c_str());
            std::printf("\n");
        }

        // Conversion, and a check of the copies: every reference to a copied original must now point to its copy
        const auto relative = fs::relative(modPath, args["--mods"]).string();
        const Convert::FileReader readMod = [&](uint64_t aHash, Archive::File& aOut) {
            const std::unordered_set<uint64_t> only{aHash};
            std::vector<Archive::File> files;
            std::string error;
            if (!Archive::Read(modPath, files, error, &only) || files.empty())
                return false;
            aOut = std::move(files[0]);
            return true;
        };
        const Convert::FileReader readVanilla = [&](uint64_t aHash, Archive::File& aOut) {
            const auto it = vanilla.find(aHash);
            if (it == vanilla.end())
                return false;
            const std::unordered_set<uint64_t> only{aHash};
            std::vector<Archive::File> files;
            std::string error;
            if (!Archive::Read(it->second, files, error, &only) || files.empty())
                return false;
            aOut = std::move(files[0]);
            return true;
        };
        const auto conversion = Convert::Build(hits, graph, relative, readMod, readVanilla);
        std::printf("  conversion: %zu copies, %zu restored, %zu candidates, %zu errors\n", conversion.copies.size(),
                    conversion.restore.size(), conversion.candidates.size(), conversion.errors.size());
        for (const auto& line : conversion.errors)
            std::printf("    error: %s\n", line.c_str());

        std::unordered_map<std::string, std::string> newOf(conversion.copied.begin(), conversion.copied.end());
        std::unordered_set<uint64_t> copyHashes;
        for (const auto& file : conversion.copies)
            copyHashes.insert(file.hash);
        size_t checked = 0, bad = 0;
        for (size_t i = 0; i < conversion.copies.size(); ++i)
        {
            const auto& [original, newPath] = conversion.copied[i];
            if (Util::EndsWith(Util::Lower(original), ".xbm"))
                continue;
            const auto& file = conversion.copies[i];
            std::vector<uint8_t> main;
            std::vector<std::vector<uint8_t>> buffers;
            std::string error;
            for (size_t s = 0; s < file.segments.size(); ++s)
            {
                std::vector<uint8_t> data;
                Oodle::DecompressSegment(file.segments[s].data, file.segments[s].size, data, error);
                (s == 0 ? main : buffers.emplace_back()) = std::move(data);
            }
            const Chain::Exists anyFile = [&](uint64_t aHash) {
                return vanilla.contains(aHash) || copyHashes.contains(aHash);
            };
            std::vector<std::string> references;
            if (!Chain::References(main, buffers, anyFile, references, error))
            {
                std::printf("    cannot read the copy of %s: %s\n", original.c_str(), error.c_str());
                ++bad;
                continue;
            }
            ++checked;
            for (const auto& reference : references)
            {
                if (newOf.contains(reference))
                {
                    std::printf("    %s still references the original %s\n", newPath.c_str(), reference.c_str());
                    ++bad;
                }
            }
            if (fs::path(original).filename() == "poster_f.mesh" || fs::path(original).filename() == "poster_03.mi")
            {
                std::printf("    sample %s -> %s\n", original.c_str(), newPath.c_str());
                for (const auto& reference : references)
                    std::printf("      refs %s\n", reference.c_str());
            }
        }
        std::printf("  checked %zu rewritten copies, %zu problems\n", checked, bad);
    }
    return 0;
}
