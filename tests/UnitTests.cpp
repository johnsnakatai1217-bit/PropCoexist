// Small tests that run without the game. They use synthetic data and cover the archive format,
// CR2W path replacement, CRCs and path hashes.
// The tests of the copied files are copied from AdCoexist (commit b91dac9, tests/UnitTests.cpp).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

#include <RED4ext/ResourcePath.hpp>

#include <set>
#include <unordered_map>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Convert.hpp"
#include "Cr2w.hpp"
#include "Detect.hpp"
#include "Naming.hpp"
#include "Report.hpp"
#include "Settings.hpp"
#include "Targets.hpp"
#include "Util.hpp"

namespace fs = std::filesystem;

namespace
{
int g_failures = 0;

#define CHECK(aCondition)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(aCondition))                                                                                             \
        {                                                                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #aCondition);                                          \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (false)

std::vector<uint8_t> Bytes(std::string_view aText)
{
    return {aText.begin(), aText.end()};
}

using Util::Get;
using Util::Set;

std::vector<uint8_t> ReadAll(const fs::path& aPath)
{
    std::ifstream in(aPath, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

uint32_t Crc32(const std::vector<uint8_t>& aData, size_t aOffset, size_t aSize)
{
    return Cr2w::Crc32(aData.data() + aOffset, aSize);
}

// ---- CRC ------------------------------------------------------------------------------------------------------

void TestCrc()
{
    const auto check = Bytes("123456789");
    // Standard check values (CRC-32/IEEE and CRC-64/XZ)
    CHECK(Cr2w::Crc32(check.data(), check.size()) == 0xCBF43926u);
    CHECK(Archive::Crc64(check.data(), check.size()) == 0x995DC9BBDF1939FAull);
}

// ---- Archive -------------------------------------------------------------------------------------------------

void TestArchiveRoundTrip()
{
    const auto path = fs::temp_directory_path() / "propcoexist_unittest.archive";

    std::vector<Archive::File> files(2);
    files[0].hash = 0x30;
    files[0].segments.push_back({5, Bytes("hello")});
    files[1].hash = 0x10;
    files[1].inlineBuffers = 1;
    files[1].segments.push_back({100, Bytes("KARK-like compressed bytes")}); // segment copied as stored
    files[1].segments.push_back({3, Bytes("abc")});

    std::string error;
    CHECK(Archive::Write(path, files, error));

    // Header and index layout
    const auto raw = ReadAll(path);
    CHECK(raw.size() % 0x1000 == 0);
    CHECK(Get<uint32_t>(raw, 0) == 0x52414452); // RDAR
    CHECK(Get<uint32_t>(raw, 4) == 12);
    const auto indexPos = static_cast<size_t>(Get<uint64_t>(raw, 8));
    const auto indexSize = Get<uint32_t>(raw, 16);
    CHECK(indexPos % 0x1000 == 0);
    CHECK(Get<uint64_t>(raw, 32) == raw.size());
    const auto tableSize = Get<uint32_t>(raw, indexPos + 4);
    CHECK(indexSize == tableSize + 8);
    CHECK(Get<uint64_t>(raw, indexPos + 8) == Archive::Crc64(raw.data() + indexPos + 16, tableSize - 8));

    // Read back: sorted by hash, segments as written
    std::vector<Archive::File> read;
    CHECK(Archive::Read(path, read, error));
    CHECK(read.size() == 2);
    if (read.size() == 2)
    {
        CHECK(read[0].hash == 0x10 && read[1].hash == 0x30);
        CHECK(read[0].inlineBuffers == 1);
        CHECK(read[0].segments.size() == 2);
        if (read[0].segments.size() == 2)
        {
            CHECK(read[0].segments[0].size == 100);
            CHECK(read[0].segments[0].data == Bytes("KARK-like compressed bytes"));
            CHECK(read[0].segments[1].data == Bytes("abc"));
        }
        CHECK(read[1].segments.size() == 1 && read[1].segments[0].data == Bytes("hello"));
    }

    // Read only the given hashes
    const std::unordered_set<uint64_t> only{0x30};
    CHECK(Archive::Read(path, read, error, &only));
    CHECK(read.size() == 1 && read[0].hash == 0x30);

    // Read only the hashes in the index
    std::vector<uint64_t> hashes;
    CHECK(Archive::ReadHashes(path, hashes, error));
    CHECK(hashes == (std::vector<uint64_t>{0x10, 0x30}));

    // Not an archive
    {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << "not an archive at all, just some text";
    }
    CHECK(!Archive::Read(path, read, error));
    CHECK(!Archive::ReadHashes(path, hashes, error));

    std::error_code ec;
    fs::remove(path, ec);
}

// ---- CR2W ------------------------------------------------------------------------------------------------------

// Builds a minimal CR2W file with only a string table, an import table and a buffer table.
// Each import points to the string at that offset in the string table
std::vector<uint8_t> MakeCr2w(const std::string& aStrings, uint32_t aBufferCount,
                              const std::vector<uint32_t>& aImports = {})
{
    constexpr size_t tablesEnd = 40 + 10 * 12;
    std::vector<uint8_t> main(tablesEnd, 0);
    Set<uint32_t>(main, 0, 0x57325243); // CR2W
    Set<uint32_t>(main, 4, 195);

    const auto stringsOffset = static_cast<uint32_t>(main.size());
    main.insert(main.end(), aStrings.begin(), aStrings.end());
    Set<uint32_t>(main, 40, stringsOffset);
    Set<uint32_t>(main, 44, static_cast<uint32_t>(aStrings.size()));

    const auto importTable = static_cast<uint32_t>(main.size());
    for (auto offset : aImports)
    {
        main.resize(main.size() + 8, 0);
        Set<uint32_t>(main, main.size() - 8, offset);
    }
    Set<uint32_t>(main, 40 + 2 * 12, importTable);
    Set<uint32_t>(main, 40 + 2 * 12 + 4, static_cast<uint32_t>(aImports.size()));

    const auto bufferTable = static_cast<uint32_t>(main.size());
    main.resize(main.size() + aBufferCount * 24, 0);
    Set<uint32_t>(main, 40 + 5 * 12, bufferTable);
    Set<uint32_t>(main, 40 + 5 * 12 + 4, aBufferCount);

    Set<uint32_t>(main, 24, static_cast<uint32_t>(main.size())); // objectsEnd
    return main;
}

uint32_t HeaderCrc(const std::vector<uint8_t>& aMain)
{
    std::vector<uint8_t> header(aMain.begin(), aMain.begin() + 32);
    const uint32_t deadBeef = 0xDEADBEEF;
    header.insert(header.end(), reinterpret_cast<const uint8_t*>(&deadBeef),
                  reinterpret_cast<const uint8_t*>(&deadBeef) + 4);
    header.insert(header.end(), aMain.begin() + 36, aMain.begin() + 40 + 10 * 12);
    return Crc32(header, 0, header.size());
}

void TestCr2wReplacePaths()
{
    const std::string from = "base\\x\\a.xbm";
    const std::string to = "adco\\y\\a.xbm"; // same length
    auto main = MakeCr2w(std::string("\0", 1) + from + std::string("\0other\0", 7), 2);
    std::vector<std::vector<uint8_t>> buffers{Bytes("zz" + from + "zz"), Bytes("no path here")};

    std::string error;
    CHECK(Cr2w::ReplacePaths(main, buffers, {{from, to}}, error) == 2);

    const auto stringsOffset = Get<uint32_t>(main, 40);
    const auto stringsSize = Get<uint32_t>(main, 44);
    const std::string strings(reinterpret_cast<const char*>(main.data() + stringsOffset), stringsSize);
    CHECK(strings.find(to) != std::string::npos);
    CHECK(strings.find(from) == std::string::npos);
    CHECK(buffers[0] == Bytes("zz" + to + "zz"));

    // Checksums and the buffer table
    CHECK(Get<uint32_t>(main, 48) == Crc32(main, stringsOffset, stringsSize));
    const auto objectsEnd = Get<uint32_t>(main, 24);
    const auto bufferTable = Get<uint32_t>(main, 40 + 5 * 12);
    uint32_t position = objectsEnd;
    for (uint32_t i = 0; i < 2; ++i)
    {
        const size_t entry = bufferTable + i * 24;
        const auto size = static_cast<uint32_t>(buffers[i].size());
        CHECK(Get<uint32_t>(main, entry + 8) == position);
        CHECK(Get<uint32_t>(main, entry + 12) == size);
        CHECK(Get<uint32_t>(main, entry + 16) == size);
        CHECK(Get<uint32_t>(main, entry + 20) == Crc32(buffers[i], 0, size));
        position += size;
    }
    CHECK(Get<uint32_t>(main, 40 + 5 * 12 + 8) == Crc32(main, bufferTable, 2 * 24));
    CHECK(Get<uint32_t>(main, 28) == position); // buffersEnd
    CHECK(Get<uint32_t>(main, 32) == HeaderCrc(main));
}

void TestCr2wRejects()
{
    std::string error;
    auto main = MakeCr2w(std::string("\0base\\x\\a.xbm\0", 14), 0);
    std::vector<std::vector<uint8_t>> buffers;
    CHECK(Cr2w::ReplacePaths(main, buffers, {{"base\\x\\a.xbm", "longer\\path\\a.xbm"}}, error) == -1); // different length

    auto notCr2w = Bytes(std::string(200, 'x'));
    CHECK(Cr2w::ReplacePaths(notCr2w, buffers, {}, error) == -1);

    std::vector<std::vector<uint8_t>> extraBuffer{Bytes("x")};
    CHECK(Cr2w::ReplacePaths(main, extraBuffer, {}, error) == -1); // buffer count doesn't match the table
}
// ---- Naming -------------------------------------------------------------------------------------------------

void TestCr2wReadImports()
{
    // String table: "\0base\x\a.inkatlas\0base\x\b.xbm\0"
    const std::string atlas = "base\\x\\a.inkatlas";
    const std::string image = "base\\x\\b.xbm";
    const auto strings = std::string("\0", 1) + atlas + std::string("\0", 1) + image + std::string("\0", 1);
    const auto imageOffset = static_cast<uint32_t>(1 + atlas.size() + 1);
    std::vector<std::string> paths;
    std::string error;
    CHECK(Cr2w::ReadImports(MakeCr2w(strings, 0, {1, imageOffset}), paths, error));
    CHECK(paths == (std::vector<std::string>{atlas, image}));

    CHECK(Cr2w::ReadImports(MakeCr2w(strings, 0), paths, error)); // no imports
    CHECK(paths.empty());

    CHECK(!Cr2w::ReadImports(MakeCr2w(strings, 0, {1000}), paths, error)); // outside the string table
    CHECK(!Cr2w::ReadImports(MakeCr2w(std::string("\0abc", 4), 0, {1}), paths, error)); // not terminated in the table
    CHECK(!Cr2w::ReadImports(Bytes(std::string(200, 'x')), paths, error));
}

void TestPathHash()
{
    // Same normalization as the game's ResourcePath
    for (const char* path : {"base\\gameplay\\gui\\world\\adverts\\naranjita\\naranjita_atlas.xbm",
                             "Base\\Gameplay\\GUI\\a.XBM", "base/gameplay//gui\\\\a.xbm", "\\\\base\\a.xbm",
                             "\"base\\a.xbm\"", "'base\\a.xbm'", "adcoexist\\0dccafac2a19c9da\\advt\\x\\y.inkwidget"})
    {
        CHECK(Naming::PathHash(path) == RED4ext::ResourcePath::HashSanitized(path));
    }
    CHECK(Naming::PathHash("") == 0);
    const std::string longPath(300, 'a');
    CHECK(Naming::PathHash(longPath) == RED4ext::ResourcePath::HashSanitized(longPath.c_str()));
}

void TestNaming()
{
    // ID seen in a real game run (AdCoexist)
    CHECK(Naming::ArchiveId("archive\\pc\\mod\\AdCoexistTest A\\adcoexist_test.archive") == "0dccafac2a19c9da");
    CHECK(Naming::ArchiveId("ARCHIVE\\pc\\mod\\AdCoexistTest A\\adcoexist_test.archive") == "0dccafac2a19c9da");
    CHECK(Naming::ArchiveId("archive\\pc\\mod\\AdCoexistTest B\\adcoexist_test.archive").substr(0, 6) == "0ac78e");
}

// ---- Util ------------------------------------------------------------------------------------------------

void TestUtil()
{
    // Variable-length integers: 1 byte (0x1B = 27), signed (0x9B = -27, as used for string lengths), 2 bytes (6 + 7 bits)
    size_t pos = 0;
    CHECK(Util::ReadVlq({0x1B}, pos) == 27 && pos == 1);
    pos = 0;
    CHECK(Util::ReadVlq({0x9B}, pos) == -27 && pos == 1);
    pos = 0;
    CHECK(Util::ReadVlq({0x41, 0x02}, pos) == (1 | (2 << 6)) && pos == 2);

    // FNV-1a 64 without normalization (used for names with uppercase letters, such as type names)
    CHECK(Util::Fnv1a64("") == 0xCBF29CE484222325ull);
    CHECK(Util::Fnv1a64("array:TweakDBID") != Util::Fnv1a64("array:tweakdbid"));
    CHECK(Naming::PathHash("array:TweakDBID") == Util::Fnv1a64("array:tweakdbid"));

    CHECK(Util::Lower("AbC\\Z") == "abc\\z");
    CHECK(Util::EndsWith("a.inkwidget", ".inkwidget") && !Util::EndsWith("x", ".inkwidget"));
}
// ---- Targets ------------------------------------------------------------------------------------------------

void TestTargets()
{
    const auto dir = fs::temp_directory_path() / "propcoexist_unittest_categories";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    auto write = [&](const char* aName, const char* aText) { std::ofstream(dir / aName, std::ios::binary) << aText; };
    write("a.json", R"({"name":"Posters","entries":[{"resourcePath":"base\\p\\a.mesh"},{"resourcePath":"base\\p\\b.mesh"}]})");
    write("b.json", R"({"name":"Vending","entries":[{"resourcePath":"base\\v\\v.ent","appearance":"x"}]})");
    write("c.json", R"({"name":"Holo","entries":[{"resourcePath":"base\\h\\h.mesh","appearance":"vector_a"}]})");
    write("d.json", R"({"name":"Decals","entries":[{"resourcePath":"base\\d\\d.mi"}]})");
    write("e.json", "not json");
    write("f.txt", "ignored");

    const auto result = Targets::ReadCategories(dir);
    CHECK(result.targets.size() == 2);
    if (result.targets.size() == 2)
    {
        CHECK(result.targets[0].category == "Posters" && result.targets[0].path == "base\\p\\a.mesh");
        CHECK(result.targets[1].path == "base\\p\\b.mesh");
    }
    CHECK(result.skipped.size() == 3); // appearance (2) and not .mesh (1)
    CHECK(result.errors.size() == 1);  // e.json

    fs::remove_all(dir, ec);
    CHECK(Targets::ReadCategories(dir).errors.size() == 1); // missing directory
}

// ---- Chain and detection -----------------------------------------------------------------------------------------

// A CR2W file whose import table lists aImports
std::vector<uint8_t> MakeCr2wWithImports(const std::vector<std::string>& aImports, uint32_t aBufferCount = 0)
{
    std::string strings(1, '\0');
    std::vector<uint32_t> offsets;
    for (const auto& path : aImports)
    {
        offsets.push_back(static_cast<uint32_t>(strings.size()));
        strings += path;
        strings += '\0';
    }
    return MakeCr2w(strings, aBufferCount, offsets);
}

void TestChain()
{
    // Vanilla files: two meshes share a material; the second mesh embeds its material reference in a buffer
    const std::string meshA = "base\\p\\a.mesh";
    const std::string meshB = "base\\p\\b.mesh";
    const std::string material = "base\\p\\t\\p.mi";
    const std::string picture = "base\\p\\t\\p_d.xbm";
    const std::string normal = "base\\p\\t\\p_n.xbm";
    std::unordered_map<uint64_t, std::pair<std::vector<uint8_t>, std::vector<std::vector<uint8_t>>>> files;
    files[Naming::PathHash(meshA)] = {MakeCr2wWithImports({material, "engine\\textures\\editor\\white.xbm"}), {}};
    files[Naming::PathHash(meshB)] = {MakeCr2wWithImports({}, 1),
                                      {Bytes(std::string("\x01\x02", 2) + material + std::string("\x00junk\\x.xbm", 11))}};
    files[Naming::PathHash(material)] = {MakeCr2wWithImports({picture, normal}), {}};
    files[Naming::PathHash(picture)] = {Bytes("texture"), {}};
    files[Naming::PathHash(normal)] = {Bytes("texture"), {}};

    const Chain::Exists exists = [&](uint64_t aHash) { return files.contains(aHash); };
    const Chain::Reader read = [&](uint64_t aHash, std::vector<uint8_t>& aMain, std::vector<std::vector<uint8_t>>& aBuffers) {
        const auto it = files.find(aHash);
        if (it == files.end())
            return false;
        aMain = it->second.first;
        aBuffers = it->second.second;
        return true;
    };

    // References: imports, plus existing paths found in buffers ("junk\x.xbm" doesn't exist)
    std::vector<std::string> refs;
    std::string error;
    CHECK(Chain::References(files[Naming::PathHash(meshB)].first, files[Naming::PathHash(meshB)].second, exists, refs,
                            error));
    CHECK(refs == (std::vector<std::string>{material}));

    const auto graph = Chain::Follow({meshA, meshB, "base\\p\\missing.mesh"}, read, exists);
    CHECK(graph.errors.size() == 1); // missing.mesh
    CHECK(!graph.references.contains("engine\\textures\\editor\\white.xbm"));
    const auto reachA = Chain::Reachable(graph, meshA);
    CHECK(reachA == (std::set<std::string>{meshA, material, picture, normal}));
    CHECK(Chain::Reachable(graph, meshB).contains(picture));

    // Detection
    const std::vector<Targets::Target> targets{{"Posters", meshA}, {"Posters", meshB}};
    const Detect::IsPicture isPicture = [&](const std::string& aPath) { return aPath == picture; };
    std::string addingFile; // the .mi or .mesh whose mod version references added files
    const Detect::AddsFiles addsFiles = [&](const std::string& aPath) { return aPath == addingFile; };

    // A mod replacing the picture changes both meshes
    auto hits = Detect::Find(targets, graph, {Naming::PathHash(picture), Naming::PathHash("base\\other.xbm")},
                             isPicture, addsFiles);
    CHECK(hits.size() == 2);
    if (hits.size() == 2)
    {
        CHECK(hits[0].replaced == (std::vector<std::string>{picture}) && hits[1].target.path == meshB);
        CHECK(hits[0].convert && hits[1].convert);
    }

    // A mod replacing only the normal map is found but not converted
    hits = Detect::Find(targets, graph, {Naming::PathHash(normal)}, isPicture, addsFiles);
    CHECK(hits.size() == 2 && !hits[0].convert && !hits[1].convert);

    // A mod replacing the material is converted only if its version references added files
    hits = Detect::Find(targets, graph, {Naming::PathHash(material)}, isPicture, addsFiles);
    CHECK(hits.size() == 2 && !hits[0].convert);
    addingFile = material;
    hits = Detect::Find(targets, graph, {Naming::PathHash(material)}, isPicture, addsFiles);
    CHECK(hits.size() == 2 && hits[0].convert && hits[1].convert);

    // A mod replacing nothing in the chain changes nothing
    CHECK(Detect::Find(targets, graph, {Naming::PathHash("base\\other.xbm")}, isPicture, addsFiles).empty());
}

void TestNewPath()
{
    const std::string archive = "archive\\pc\\mod\\Posters.archive";
    const std::string original = "base\\environment\\decoration\\advertising\\posters\\textures\\poster_03_d.xbm";
    const auto path = Naming::NewPath(original, archive);
    CHECK(path.size() == original.size());
    CHECK(path.rfind("pcx\\", 0) == 0 && path[20] == '\\');
    CHECK(path.substr(21) == original.substr(21));
    CHECK(Naming::NewPath(original, archive) == path);                          // stable
    CHECK(Naming::NewPath(original, "archive\\pc\\mod\\Other.archive") != path); // per archive

    // Paths that differ only in the replaced head don't collide
    const std::string a = "base\\aaaaaaaaaaaaaaaa\\same\\tail.xbm";
    const std::string b = "base\\bbbbbbbbbbbbbbbb\\same\\tail.xbm";
    CHECK(a.substr(21) == b.substr(21));
    CHECK(Naming::NewPath(a, archive) != Naming::NewPath(b, archive));

    CHECK(Naming::NewPath("base\\short\\a.xbm", archive).empty()); // 21 characters or shorter
}

void TestConvert()
{
    // Vanilla: mesh -> material -> picture, normal. The mod replaces the picture
    const std::string mesh = "base\\environment\\deco\\p\\a.mesh";
    const std::string material = "base\\environment\\deco\\p\\t\\p.mi";
    const std::string picture = "base\\environment\\deco\\p\\t\\p_d.xbm";
    const std::string normal = "base\\environment\\deco\\p\\t\\p_n.xbm";
    auto stored = [](std::vector<uint8_t> aData) {
        Archive::File file;
        const auto size = static_cast<uint32_t>(aData.size());
        file.segments.push_back({size, std::move(aData)}); // uncompressed
        return file;
    };
    std::unordered_map<uint64_t, Archive::File> vanilla;
    vanilla[Naming::PathHash(mesh)] = stored(MakeCr2wWithImports({material}));
    vanilla[Naming::PathHash(material)] = stored(MakeCr2wWithImports({picture, normal}));
    vanilla[Naming::PathHash(picture)] = stored(Bytes("vanilla picture"));
    vanilla[Naming::PathHash(normal)] = stored(Bytes("vanilla normal"));
    std::unordered_map<uint64_t, Archive::File> mod;
    mod[Naming::PathHash(picture)] = stored(Bytes("mod picture"));

    Chain::Graph graph;
    graph.references[mesh] = {material};
    graph.references[material] = {picture, normal};
    graph.references[picture] = {};
    graph.references[normal] = {};

    Detect::Hit hit{{"Posters", mesh}, {picture}, true, "replaces the picture"};
    auto reader = [](const std::unordered_map<uint64_t, Archive::File>& aFiles) {
        return [&aFiles](uint64_t aHash, Archive::File& aOut) {
            const auto it = aFiles.find(aHash);
            if (it == aFiles.end())
                return false;
            aOut = it->second;
            return true;
        };
    };
    const std::string archive = "archive\\pc\\mod\\Posters.archive";
    const auto result = Convert::Build({hit}, graph, archive, reader(mod), reader(vanilla));
    CHECK(result.errors.empty());
    CHECK(result.copies.size() == 3); // mesh, material, picture (not the normal map)
    CHECK(result.restore == (std::vector<uint64_t>{Naming::PathHash(picture)}));
    CHECK(result.candidates.size() == 1);

    const auto newMesh = Naming::NewPath(mesh, archive);
    const auto newMaterial = Naming::NewPath(material, archive);
    const auto newPicture = Naming::NewPath(picture, archive);
    if (result.candidates.size() == 1)
        CHECK(result.candidates[0].category == "Posters" && result.candidates[0].path == newMesh);

    std::unordered_map<uint64_t, const Archive::File*> copies;
    for (const auto& file : result.copies)
        copies[file.hash] = &file;
    std::vector<std::string> imports;
    std::string error;
    CHECK(copies.contains(Naming::PathHash(newMesh)) &&
          Cr2w::ReadImports(copies[Naming::PathHash(newMesh)]->segments[0].data, imports, error) &&
          imports == (std::vector<std::string>{newMaterial}));
    CHECK(copies.contains(Naming::PathHash(newMaterial)) &&
          Cr2w::ReadImports(copies[Naming::PathHash(newMaterial)]->segments[0].data, imports, error) &&
          imports == (std::vector<std::string>{newPicture, normal}));
    CHECK(copies.contains(Naming::PathHash(newPicture)) &&
          copies[Naming::PathHash(newPicture)]->segments[0].data == Bytes("mod picture"));

    // Not converted hits produce nothing
    hit.convert = false;
    const auto none = Convert::Build({hit}, graph, archive, reader(mod), reader(vanilla));
    CHECK(none.copies.empty() && none.candidates.empty() && none.restore.empty());
}

void TestHasGamma()
{
    auto names = [](const std::string& aList) { return MakeCr2w(std::string("\0", 1) + aList, 0); };
    CHECK(Detect::HasGamma(names(std::string("CBitmapTexture\0isGamma\0Bool\0", 28))));
    CHECK(!Detect::HasGamma(names(std::string("CBitmapTexture\0TEXG_Generic_Normal\0", 36))));
    CHECK(!Detect::HasGamma(names(std::string("isGammaX\0notisGamma\0", 20)))); // whole names only
    CHECK(!Detect::HasGamma(Bytes("short")));
}

void TestSettings()
{
    const auto parsed = Settings::Parse("# comment\r\n"
                                        "0\t2.5\tarchive\\pc\\mod\\A.archive\r\n"
                                        "1\t0\tarchive\\pc\\mod\\B.archive\n"
                                        "1\t999\tarchive\\pc\\mod\\C.archive\n"
                                        "\n"
                                        "2\t1\tarchive\\pc\\mod\\D.archive\n"  // not 0/1
                                        "1\t1,5\tarchive\\pc\\mod\\E.archive\n" // not a number
                                        "1\tnan\tarchive\\pc\\mod\\F.archive\n"
                                        "1\t1\n");                              // no path
    CHECK(parsed.errors.size() == 4);
    const auto a = Settings::Get(parsed, "ARCHIVE\\pc\\mod\\a.archive"); // case-insensitive
    CHECK(!a.convert && a.weight == 2.5);
    CHECK(Settings::Get(parsed, "archive\\pc\\mod\\B.archive").weight == Settings::MinWeight);
    CHECK(Settings::Get(parsed, "archive\\pc\\mod\\C.archive").weight == Settings::DefaultMaxWeight);
    const auto missing = Settings::Get(parsed, "archive\\pc\\mod\\D.archive");
    CHECK(missing.convert && missing.weight == Settings::DefaultWeight);

    // The upper limit can be changed, also on a line after the mods. Limits below MinWeight are not read
    const auto raised = Settings::Parse("1\t300\tA.archive\n1\t900\tB.archive\nmax-weight\t500\n");
    CHECK(raised.errors.empty() && raised.maxWeight == 500);
    CHECK(Settings::Get(raised, "A.archive").weight == 300 && Settings::Get(raised, "B.archive").weight == 500);
    const auto bad = Settings::Parse("max-weight\t0\nmax-weight\tx\n");
    CHECK(bad.errors.size() == 2 && bad.maxWeight == Settings::DefaultMaxWeight);

    const auto state = Settings::FormatState({{"archive\\pc\\mod\\A.archive", 65, true, {"P-1", "P-2"}},
                                              {"archive\\pc\\mod\\B.archive", 6, false, {}}});
    CHECK(state.substr(state.find('\n') + 1) ==
          "archive\\pc\\mod\\A.archive\t65\t1\tP-1 P-2\narchive\\pc\\mod\\B.archive\t6\t0\t\n");
}

// The FitLines and HidePath checks are copied from AdCoexist (commit f885f45, tests/UnitTests.cpp)
void TestReport()
{
    // Lines that fit are all kept, indented
    CHECK(Report::FitLines({"a", "b"}, 100) == "  a\n  b\n");

    // Lines that don't fit are counted in the last line
    std::vector<std::string> many(500, "archive\\pc\\mod\\Some_Poster_Replacer.archive: 65 target(s), weight 1");
    const auto fitted = Report::FitLines(many, 1000);
    CHECK(fitted.size() <= 1000);
    CHECK(fitted.find("more\n") != std::string::npos);

    // A long line is cut without splitting a UTF-8 character (each "あ" is 3 bytes)
    std::string japanese;
    for (int i = 0; i < 200; ++i)
        japanese += "あ";
    const auto cut = Report::FitLines({japanese}, 1000);
    CHECK(cut.size() <= Report::LineLength + 3);
    const auto body = cut.substr(2, cut.size() - 2 - 4); // without the indent and "...\n"
    CHECK(body.size() % 3 == 0);

    // The game directory is hidden, ignoring case
    CHECK(Report::HidePath("read D:\\Games\\Cyberpunk 2077\\archive\\pc\\content\\basegame_1.archive: bad",
                           "d:\\games\\cyberpunk 2077") == "read <game>\\archive\\pc\\content\\basegame_1.archive: bad");
    CHECK(Report::HidePath("no path", "d:\\games") == "no path");

    // The whole report stays within the limit, even with many mods and problems
    Report::Start start;
    start.result = "converted 65 target(s) from 1 mod(s)";
    start.converted = many;
    start.turnedOff = many;
    start.noPicture = many;
    start.problems = many;
    const auto full = Report::Compose(start);
    CHECK(full.size() <= Report::MaxLength);
    CHECK(full.find("Problems at this start:\n") != std::string::npos);

    // Empty lists say "none"
    const auto empty = Report::Compose(Report::Start{});
    CHECK(empty.find("Converted mods: none\n") != std::string::npos);
    CHECK(empty.find("Problems at this start: none\n") != std::string::npos);
}
} // namespace

int main()
{
    TestCrc();
    TestArchiveRoundTrip();
    TestCr2wReplacePaths();
    TestCr2wRejects();
    TestCr2wReadImports();
    TestPathHash();
    TestNaming();
    TestUtil();
    TestTargets();
    TestChain();
    TestHasGamma();
    TestNewPath();
    TestConvert();
    TestSettings();
    TestReport();
    if (g_failures == 0)
        std::printf("all tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
