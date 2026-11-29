// Development tool: runs the target and detection steps outside the game and prints the result.
// It only reads the game directory, the categories and the mod archives, and never writes to them.
// The steps themselves are in Scan (shared with the plugin); this file only chooses the inputs and prints.
//
// Usage:
//   PropCoexistScanTool --game <game dir> --categories <IRF data\categories dir> --mods <dir with .archive files>
#include <Windows.h>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Convert.hpp"
#include "Cr2w.hpp"
#include "Cr2wTree.hpp"
#include "Detect.hpp"
#include "Looks.hpp"
#include "Util.hpp"
#include "Naming.hpp"
#include "Scan.hpp"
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
    std::printf("targets: %zu, entity rows: %zu\n", targets.targets.size(), targets.entityRows.size());
    for (const auto& line : targets.skipped)
        std::printf("  skipped category: %s\n", line.c_str());
    for (const auto& line : targets.errors)
        std::printf("  category error: %s\n", line.c_str());

    // Vanilla index (content and ep1, first archive wins)
    Scan::FileSource vanilla;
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
                vanilla.Add(entry.path(), hashes);
        }
    }
    const Chain::Exists exists = [&](uint64_t aHash) { return vanilla.Contains(aHash); };
    const Chain::Reader read = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                   std::vector<std::vector<uint8_t>>& aBuffers) {
        return vanilla.ReadCr2w(aHash, aMain, aBuffers);
    };

    const auto followed = Scan::Follow(targets, vanilla);
    const auto& graph = followed.graph;
    const auto& looks = followed.looks;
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

    // With --looks <text>: for each entity row of a category whose name contains <text> ("" for all), what the row
    // shows: the .app appearance, the mesh components and the textures, tab separated
    if (args.contains("--looks"))
    {
        std::vector<std::pair<std::string, std::string>> pairs;
        std::vector<const Targets::EntityRow*> rows;
        for (const auto& row : targets.entityRows)
        {
            if (row.category.find(args["--looks"]) == std::string::npos)
                continue;
            pairs.emplace_back(row.path, row.appearance);
            rows.push_back(&row);
        }
        const auto looks = Looks::Resolve(pairs, read);
        for (size_t i = 0; i < looks.size(); ++i)
        {
            const auto& look = looks[i];
            if (!look.error.empty())
            {
                std::printf("look-error\t%s\t%s\t%s\t%s\n", rows[i]->category.c_str(), look.ent.c_str(),
                            look.name.c_str(), look.error.c_str());
                continue;
            }
            std::string parts;
            for (const auto& part : look.parts)
                parts += (parts.empty() ? "" : ";") + part.component + "=" + part.mesh + "@" + part.meshAppearance;
            std::string textures;
            for (const auto& texture : look.textures)
                textures += (textures.empty() ? "" : ";") + texture;
            std::printf("look\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", rows[i]->category.c_str(), look.ent.c_str(),
                        look.name.c_str(), look.app.c_str(), look.appAppearance.c_str(), parts.c_str(),
                        textures.c_str());
        }
    }

    // With --tree <path>: the objects of the vanilla file at <path> as Cr2wTree reads them (two levels of fields)
    if (args.contains("--tree"))
    {
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        Cr2wTree::File file;
        std::string error;
        if (!read(Naming::PathHash(args["--tree"]), main, buffers))
            std::printf("cannot read %s\n", args["--tree"].c_str());
        else if (!Cr2wTree::Read(main, file, error))
            std::printf("cannot read the objects of %s: %s\n", args["--tree"].c_str(), error.c_str());
        else
        {
            const std::function<std::string(const Cr2wTree::Value&, int)> show = [&](const Cr2wTree::Value& aValue,
                                                                                     int aDepth) -> std::string {
                using Kind = Cr2wTree::Value::Kind;
                switch (aValue.kind)
                {
                case Kind::Name:
                case Kind::Ref:
                    return "\"" + aValue.text + "\"";
                case Kind::Number:
                    return std::to_string(aValue.number);
                case Kind::Handle:
                    return "#" + std::to_string(aValue.index);
                case Kind::Buffer:
                    return "buffer " + std::to_string(aValue.index);
                case Kind::Array:
                {
                    std::string out = "[" + std::to_string(aValue.items.size()) + "]";
                    if (aDepth > 0)
                        for (size_t i = 0; i < aValue.items.size() && i < 3; ++i)
                            out += " " + show(aValue.items[i], aDepth - 1);
                    return out;
                }
                case Kind::Object:
                {
                    std::string out = aValue.type + "{";
                    if (aDepth > 0)
                        for (const auto& [name, field] : aValue.fields)
                            out += " " + name + "=" + show(field, aDepth - 1);
                    return out + " }";
                }
                default:
                    return "(" + aValue.type + ")";
                }
            };
            for (size_t i = 0; i < file.exports.size(); ++i)
                std::printf("export %zu: %s\n", i, show(file.exports[i], 2).c_str());
        }
    }

    // With --nested <path>: the CR2W files embedded one after another in the buffers of the vanilla file at <path>
    // (a mesh's local materials): their sizes, buffer counts and whether their header checksum is valid
    if (args.contains("--nested"))
    {
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        if (!read(Naming::PathHash(args["--nested"]), main, buffers))
            std::printf("cannot read %s\n", args["--nested"].c_str());
        for (size_t b = 0; b < buffers.size(); ++b)
        {
            const auto& data = buffers[b];
            size_t count = 0, valid = 0, withBuffers = 0, endsDiffer = 0;
            for (size_t pos = 0; pos < data.size();)
            {
                const auto size = Cr2wTree::FileSize(data, pos);
                if (size == 0)
                    break;
                const std::vector<uint8_t> file(data.begin() + pos, data.begin() + pos + size);
                ++count;
                withBuffers += Util::Get<uint32_t>(file, 40 + 5 * 12 + 4) != 0 ? 1 : 0;
                endsDiffer += Util::Get<uint32_t>(file, 24) != Util::Get<uint32_t>(file, 28) ? 1 : 0;
                // Header checksum as Cr2w::ReplacePaths writes it
                std::vector<uint8_t> header(file.begin(), file.begin() + 32);
                const uint32_t deadBeef = 0xDEADBEEF;
                header.insert(header.end(), reinterpret_cast<const uint8_t*>(&deadBeef),
                              reinterpret_cast<const uint8_t*>(&deadBeef) + 4);
                header.insert(header.end(), file.begin() + 36, file.begin() + 40 + 10 * 12);
                valid += Util::Get<uint32_t>(file, 32) == Cr2w::Crc32(header.data(), header.size()) ? 1 : 0;
                pos += size;
            }
            if (count > 0)
                std::printf("buffer %zu: %zu embedded CR2W files, %zu with a valid header checksum, %zu with buffers, "
                            "%zu with objectsEnd != buffersEnd\n",
                            b, count, valid, withBuffers, endsDiffer);
        }
    }

    // With --strings <path>: the printable strings (4 or more characters) in the vanilla file at <path>
    if (args.contains("--strings"))
    {
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        if (!read(Naming::PathHash(args["--strings"]), main, buffers))
            std::printf("cannot read %s\n", args["--strings"].c_str());
        std::string run;
        for (const uint8_t c : main)
        {
            if (c >= 0x20 && c < 0x7f)
            {
                run += static_cast<char>(c);
                continue;
            }
            if (run.size() >= 4)
                std::printf("string: %s\n", run.c_str());
            run.clear();
        }
    }

    // With --refs <path>: the paths that the vanilla file at <path> references (the same reading as the chains)
    if (args.contains("--refs"))
    {
        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        std::vector<std::string> references;
        std::string error;
        if (!read(Naming::PathHash(args["--refs"]), main, buffers))
            std::printf("cannot read %s\n", args["--refs"].c_str());
        else if (!Chain::References(main, buffers, exists, references, error))
            std::printf("cannot read the references of %s: %s\n", args["--refs"].c_str(), error.c_str());
        else
            for (const auto& reference : references)
                std::printf("ref: %s\n", reference.c_str());
    }

    // Mods: read all indexes first (files that some mod adds are needed to judge a replaced .mi or .mesh)
    std::vector<Scan::Mod> mods;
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
        mods.push_back({it->path(), fs::relative(it->path(), args["--mods"]).string(),
                        std::unordered_set<uint64_t>(list.begin(), list.end())});
    }

    Scan::Detector detector(targets, followed, vanilla, allModHashes);
    for (const auto& mod : mods)
    {
        const auto& modPath = mod.path;
        const auto changes = detector.Find(mod);
        const auto& hits = changes.hits;
        const auto& rowHits = changes.rowHits;
        size_t converted = 0;
        for (const auto& hit : hits)
            converted += hit.convert ? 1 : 0;
        std::printf("\n%s: %zu files, %zu targets touched, %zu converted\n", modPath.filename().string().c_str(),
                    mod.hashes.size(), hits.size(), converted);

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

        // Entity rows (vending machines): rows touched and converted per category, and the pictures replaced
        if (!rowHits.empty())
        {
            std::map<std::string, std::pair<size_t, size_t>> byCategory; // touched, converted
            std::set<std::string> pictures, notPictures;
            for (const auto& hit : rowHits)
            {
                auto& [touched, converted] = byCategory[targets.entityRows[hit.row].category];
                ++touched;
                converted += hit.convert ? 1 : 0;
                pictures.insert(hit.pictures.begin(), hit.pictures.end());
                for (const auto& path : hit.replaced)
                    if (std::find(hit.pictures.begin(), hit.pictures.end(), path) == hit.pictures.end())
                        notPictures.insert(path);
            }
            std::printf("  entity rows touched (converted):");
            for (const auto& [category, counts] : byCategory)
                std::printf(" %s %zu (%zu)", category.c_str(), counts.first, counts.second);
            std::printf("\n  pictures replaced: %zu\n", pictures.size());
            for (const auto& path : notPictures)
                std::printf("  replaced, not a picture: %s\n", path.c_str());
        }

        // Conversion, and a check of the copies: every reference to a copied original must now point to its copy
        const auto& relative = mod.relative;
        const Convert::FileReader readMod = [&](uint64_t aHash, Archive::File& aOut) {
            return Scan::ReadModFile(mod, aHash, aOut);
        };
        const Convert::FileReader readVanilla = [&](uint64_t aHash, Archive::File& aOut) {
            return vanilla.ReadOne(aHash, aOut);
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
            std::string error = "cannot decompress";
            const Chain::Exists anyFile = [&](uint64_t aHash) {
                return vanilla.Contains(aHash) || copyHashes.contains(aHash);
            };
            std::vector<std::string> references;
            if (!Scan::Decompress(file, main, buffers) || !Chain::References(main, buffers, anyFile, references, error))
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

        // Entity rows: copies, then each candidate followed again from the copied .ent (copies first, then vanilla).
        // Every replaced picture of the row must now be the copy, and no replaced original may be left
        if (!rowHits.empty())
        {
            std::vector<std::string> rowCategories;
            for (const auto& row : targets.entityRows)
                rowCategories.push_back(row.category);
            const auto rows = Convert::BuildRows(looks, rowCategories, rowHits, relative, readMod, readVanilla);
            std::printf("  row conversion: %zu copies, %zu restored, %zu candidates, %zu errors\n", rows.copies.size(),
                        rows.restore.size(), rows.candidates.size(), rows.errors.size());
            for (const auto& line : rows.errors)
                std::printf("    error: %s\n", line.c_str());
            std::unordered_map<uint64_t, const Archive::File*> copyOf;
            for (const auto& file : rows.copies)
                copyOf[file.hash] = &file;
            std::unordered_map<std::string, std::string> newPathOf(rows.copied.begin(), rows.copied.end());
            const Chain::Reader readCopies = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                                 std::vector<std::vector<uint8_t>>& aBuffers) {
                const auto it = copyOf.find(aHash);
                if (it == copyOf.end())
                    return read(aHash, aMain, aBuffers);
                return Scan::Decompress(*it->second, aMain, aBuffers);
            };
            std::vector<std::pair<std::string, std::string>> again;
            for (const auto& candidate : rows.candidates)
                again.emplace_back(candidate.path, candidate.appearance);
            const auto followed = Looks::Resolve(again, readCopies);
            size_t good = 0, problems = 0;
            for (size_t c = 0; c < followed.size(); ++c)
            {
                const auto& look = followed[c];
                // The hit of this candidate: the row with the same .ent and appearance
                const Detect::RowHit* hit = nullptr;
                for (const auto& h : rowHits)
                    if (h.convert && looks[h.row].ent == rows.candidates[c].original &&
                        looks[h.row].name == rows.candidates[c].appearance)
                        hit = &h;
                std::string problem = look.error;
                if (problem.empty() && hit)
                {
                    for (const auto& picture : hit->pictures)
                    {
                        if (look.textures.contains(picture))
                            problem = "still shows the original " + picture;
                        else if (!newPathOf.contains(picture) || !look.textures.contains(newPathOf[picture]))
                            problem = "does not show the copy of " + picture;
                    }
                }
                if (problem.empty())
                    ++good;
                else if (++problems <= 5)
                    std::printf("    %s %s: %s\n", look.ent.c_str(), look.name.c_str(), problem.c_str());
            }
            std::printf("  candidates followed from the copies: %zu good, %zu problems\n", good, problems);

            // The CR2W files embedded in the copied meshes (their materials) keep valid header checksums
            size_t embedded = 0, invalid = 0;
            for (const auto& file : rows.copies)
            {
                std::vector<uint8_t> main;
                std::vector<std::vector<uint8_t>> buffers;
                if (!readCopies(file.hash, main, buffers))
                    continue;
                for (const auto& data : buffers)
                {
                    for (size_t pos = 0; pos < data.size();)
                    {
                        const auto size = Cr2wTree::FileSize(data, pos);
                        if (size == 0)
                            break;
                        std::vector<uint8_t> header(data.begin() + pos, data.begin() + pos + 32);
                        const uint32_t deadBeef = 0xDEADBEEF;
                        header.insert(header.end(), reinterpret_cast<const uint8_t*>(&deadBeef),
                                      reinterpret_cast<const uint8_t*>(&deadBeef) + 4);
                        header.insert(header.end(), data.begin() + pos + 36, data.begin() + pos + 40 + 10 * 12);
                        ++embedded;
                        invalid += Util::Get<uint32_t>(data, pos + 32) != Cr2w::Crc32(header.data(), header.size());
                        pos += size;
                    }
                }
            }
            std::printf("  embedded CR2W files in the copies: %zu, invalid header checksums: %zu\n", embedded, invalid);
        }
    }
    return 0;
}
