// Small tests that run without the game. They use synthetic data and cover the archive format,
// CR2W path replacement, CRCs and path hashes.
// The tests of the copied files are copied from AdCoexist (commit b91dac9, tests/UnitTests.cpp).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

#include <RED4ext/ResourcePath.hpp>

#include <set>
#include <unordered_map>

#include "Archive.hpp"
#include "Chain.hpp"
#include "Convert.hpp"
#include "Cr2w.hpp"
#include "Cr2wTree.hpp"
#include "Detect.hpp"
#include "Looks.hpp"
#include "Naming.hpp"
#include "Pools.hpp"
#include "RedPackage.hpp"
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
    write("g.json", R"({"name":"Mixed","entries":[{"resourcePath":"base\\v\\v.ent","appearance":"x"},{"resourcePath":"base\\v\\w.ent"}]})");

    const auto result = Targets::ReadCategories(dir);
    CHECK(result.targets.size() == 2);
    if (result.targets.size() == 2)
    {
        CHECK(result.targets[0].category == "Posters" && result.targets[0].path == "base\\p\\a.mesh");
        CHECK(result.targets[1].path == "base\\p\\b.mesh");
    }
    // .ent paths with an appearance on every entry are entity rows
    CHECK(result.entityRows.size() == 1);
    if (result.entityRows.size() == 1)
    {
        CHECK(result.entityRows[0].category == "Vending" && result.entityRows[0].path == "base\\v\\v.ent" &&
              result.entityRows[0].appearance == "x");
    }
    CHECK(result.skipped.size() == 3); // .mesh with appearance, not .mesh, and an .ent entry without appearance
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

// ---- Cr2wTree, RedPackage and Looks ----------------------------------------------------------------------------

// Builds a CR2W file with names, imports and exports whose data is written with the helpers below
class Cr2wBuilder
{
public:
    Cr2wBuilder()
    {
        Name(""); // index 0 is the empty name
    }

    uint16_t Name(const std::string& aName)
    {
        for (size_t i = 0; i < m_names.size(); ++i)
            if (m_names[i] == aName)
                return static_cast<uint16_t>(i);
        m_names.push_back(aName);
        return static_cast<uint16_t>(m_names.size() - 1);
    }

    uint16_t Import(const std::string& aPath) // 1-based, as references store it
    {
        m_imports.push_back(aPath);
        return static_cast<uint16_t>(m_imports.size());
    }

    // Values
    std::vector<uint8_t> U16(uint16_t aValue) { return Raw(&aValue, 2); }
    std::vector<uint8_t> U32(uint32_t aValue) { return Raw(&aValue, 4); }
    std::vector<uint8_t> CName(const std::string& aName) { return U16(Name(aName)); }
    std::vector<uint8_t> Handle(int32_t aExport) { return U32(static_cast<uint32_t>(aExport + 1)); }
    std::vector<uint8_t> Array(const std::vector<std::vector<uint8_t>>& aItems)
    {
        auto out = U32(static_cast<uint32_t>(aItems.size()));
        for (const auto& item : aItems)
            out.insert(out.end(), item.begin(), item.end());
        return out;
    }
    using Fields = std::vector<std::tuple<std::string, std::string, std::vector<uint8_t>>>; // name, type, value
    std::vector<uint8_t> Object(const Fields& aFields)
    {
        std::vector<uint8_t> out{0};
        for (const auto& [name, type, value] : aFields)
        {
            Append(out, U16(Name(name)));
            Append(out, U16(Name(type)));
            Append(out, U32(static_cast<uint32_t>(value.size() + 4)));
            Append(out, value);
        }
        Append(out, U16(0));
        return out;
    }

    void Export(const std::string& aClass, const std::vector<uint8_t>& aData)
    {
        m_exports.emplace_back(Name(aClass), aData);
    }

    std::vector<uint8_t> Build()
    {
        std::string strings(1, '\0');
        std::vector<uint32_t> nameOffsets, importOffsets;
        auto add = [&](const std::string& aText) {
            if (aText.empty())
                return uint32_t{0};
            const auto offset = static_cast<uint32_t>(strings.size());
            strings += aText;
            strings += '\0';
            return offset;
        };
        for (const auto& name : m_names)
            nameOffsets.push_back(add(name));
        for (const auto& path : m_imports)
            importOffsets.push_back(add(path));

        std::vector<uint8_t> main(40 + 10 * 12, 0);
        Set<uint32_t>(main, 0, 0x57325243);
        Set<uint32_t>(main, 4, 195);
        auto table = [&](size_t aIndex, uint32_t aCount) {
            Set<uint32_t>(main, 40 + aIndex * 12, static_cast<uint32_t>(main.size()));
            Set<uint32_t>(main, 40 + aIndex * 12 + 4, aCount);
        };
        table(0, static_cast<uint32_t>(strings.size()));
        main.insert(main.end(), strings.begin(), strings.end());
        table(1, static_cast<uint32_t>(m_names.size()));
        for (auto offset : nameOffsets)
            Append(main, U32(offset)), Append(main, U32(0));
        table(2, static_cast<uint32_t>(m_imports.size()));
        for (auto offset : importOffsets)
            Append(main, U32(offset)), Append(main, U32(0));
        table(4, static_cast<uint32_t>(m_exports.size()));
        const size_t exportTable = main.size();
        main.resize(main.size() + m_exports.size() * 24, 0);
        for (size_t i = 0; i < m_exports.size(); ++i)
        {
            const auto& [className, data] = m_exports[i];
            Set<uint16_t>(main, exportTable + i * 24, className);
            Set<uint32_t>(main, exportTable + i * 24 + 8, static_cast<uint32_t>(data.size()));
            Set<uint32_t>(main, exportTable + i * 24 + 12, static_cast<uint32_t>(main.size()));
            Append(main, data);
        }
        Set<uint32_t>(main, 24, static_cast<uint32_t>(main.size())); // objectsEnd
        Set<uint32_t>(main, 28, static_cast<uint32_t>(main.size())); // buffersEnd (no buffers in the file)
        return main;
    }

    static void Append(std::vector<uint8_t>& aTo, const std::vector<uint8_t>& aBytes)
    {
        aTo.insert(aTo.end(), aBytes.begin(), aBytes.end());
    }

private:
    static std::vector<uint8_t> Raw(const void* aData, size_t aSize)
    {
        const auto* bytes = static_cast<const uint8_t*>(aData);
        return {bytes, bytes + aSize};
    }

    std::vector<std::string> m_names;
    std::vector<std::string> m_imports;
    std::vector<std::pair<uint16_t, std::vector<uint8_t>>> m_exports;
};

// Builds a RedPackage (version 4, 7 sections, references as path hashes) with one chunk per entry.
// Each chunk field is (name, type, value bytes)
std::vector<uint8_t> MakeRedPackage(const std::vector<uint64_t>& aRefs, const std::vector<std::string>& aNames,
                                    const std::vector<std::pair<uint16_t, std::vector<std::tuple<uint16_t, uint16_t,
                                                                                                 std::vector<uint8_t>>>>>&
                                        aChunks)
{
    std::vector<uint8_t> body; // everything after the header, offsets are relative to its start
    auto put32 = [](std::vector<uint8_t>& aTo, uint32_t aValue) { aTo.resize(aTo.size() + 4), Set(aTo, aTo.size() - 4, aValue); };
    const uint32_t refDesc = 0;
    const uint32_t refData = static_cast<uint32_t>(aRefs.size() * 4);
    for (size_t i = 0; i < aRefs.size(); ++i)
        put32(body, static_cast<uint32_t>(refData + i * 8) | (8u << 23));
    for (auto ref : aRefs)
        body.resize(body.size() + 8), Set(body, body.size() - 8, ref);
    const auto nameDesc = static_cast<uint32_t>(body.size());
    const auto nameData = nameDesc + static_cast<uint32_t>(aNames.size() * 4);
    uint32_t offset = nameData;
    for (const auto& name : aNames)
    {
        put32(body, offset | (static_cast<uint32_t>(name.size()) << 24));
        offset += static_cast<uint32_t>(name.size() + 1);
    }
    for (const auto& name : aNames)
        body.insert(body.end(), name.begin(), name.end()), body.push_back(0);
    const auto chunkDesc = static_cast<uint32_t>(body.size());
    const auto chunkData = chunkDesc + static_cast<uint32_t>(aChunks.size() * 8);
    std::vector<uint8_t> chunks;
    for (const auto& [type, fields] : aChunks)
    {
        put32(body, type);
        put32(body, chunkData + static_cast<uint32_t>(chunks.size()));
        std::vector<uint8_t> chunk(2 + fields.size() * 8, 0);
        Set<uint16_t>(chunk, 0, static_cast<uint16_t>(fields.size()));
        for (size_t f = 0; f < fields.size(); ++f)
        {
            const auto& [name, fieldType, value] = fields[f];
            Set<uint16_t>(chunk, 2 + f * 8, name);
            Set<uint16_t>(chunk, 2 + f * 8 + 2, fieldType);
            Set<uint32_t>(chunk, 2 + f * 8 + 4, static_cast<uint32_t>(chunk.size()));
            chunk.insert(chunk.end(), value.begin(), value.end());
        }
        chunks.insert(chunks.end(), chunk.begin(), chunk.end());
    }
    body.insert(body.end(), chunks.begin(), chunks.end());

    std::vector<uint8_t> out{4, 0, 7, 0}; // version, unknown, sections
    put32(out, static_cast<uint32_t>(aChunks.size()));
    for (auto value : {refDesc, refData, nameDesc, nameData, chunkDesc, chunkData})
        put32(out, value);
    out.insert(out.end(), {0xFF, 0xFF, 0, 0}); // root CRUID index -1, no CRUIDs
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

void TestCr2wTree()
{
    Cr2wBuilder b;
    const auto texture = b.Import("base\\t\\a.xbm");
    auto variant = b.U16(b.Name("rRef:ITexture"));
    Cr2wBuilder::Append(variant, b.U32(6));
    Cr2wBuilder::Append(variant, b.U16(texture));
    b.Export("Thing", b.Object({
        {"name", "CName", b.CName("hello")},
        {"count", "Uint16", b.U16(7)},
        {"flag", "Bool", {1}},
        {"names", "array:CName", b.Array({b.CName("x"), b.CName("y")})},
        {"child", "handle:Other", b.Handle(1)},
        {"texture", "rRef:ITexture", b.U16(texture)},
        {"noTexture", "raRef:ITexture", b.U16(0)},
        {"data", "DataBuffer", b.U32(0x80000002u)},
        {"deferred", "serializationDeferredDataBuffer", b.U16(1)},
        {"inner", "SomeStruct", b.Object({{"value", "Uint32", b.U32(5)}})},
        {"items", "array:SomeStruct", b.Array({b.Object({{"value", "Uint32", b.U32(6)}})})},
        {"opaque", "SomeEnum", b.U16(3)}, // not a struct: skipped by its size
        {"variant", "Variant", variant},
    }));
    b.Export("Other", b.Object({}));

    Cr2wTree::File file;
    std::string error;
    CHECK(Cr2wTree::Read(b.Build(), file, error));
    CHECK(file.exports.size() == 2 && file.imports.size() == 1);
    if (file.exports.size() == 2)
    {
        using Kind = Cr2wTree::Value::Kind;
        const auto& thing = file.exports[0];
        CHECK(thing.type == "Thing" && file.exports[1].type == "Other");
        const auto* name = thing.Field("name");
        CHECK(name && name->kind == Kind::Name && name->text == "hello");
        CHECK(thing.Field("count") && thing.Field("count")->number == 7);
        CHECK(thing.Field("flag") && thing.Field("flag")->number == 1);
        const auto* names = thing.Field("names");
        CHECK(names && names->items.size() == 2 && names->items[1].text == "y");
        CHECK(thing.Field("child") && thing.Field("child")->kind == Kind::Handle && thing.Field("child")->index == 1);
        CHECK(thing.Field("texture") && thing.Field("texture")->text == "base\\t\\a.xbm");
        CHECK(thing.Field("noTexture") && thing.Field("noTexture")->kind == Kind::Ref &&
              thing.Field("noTexture")->text.empty());
        CHECK(thing.Field("data") && thing.Field("data")->kind == Kind::Buffer && thing.Field("data")->index == 1);
        CHECK(thing.Field("deferred") && thing.Field("deferred")->index == 0);
        const auto* inner = thing.Field("inner");
        CHECK(inner && inner->kind == Kind::Object && inner->Field("value") && inner->Field("value")->number == 5);
        const auto* items = thing.Field("items");
        CHECK(items && items->items.size() == 1 && items->items[0].Field("value") &&
              items->items[0].Field("value")->number == 6);
        CHECK(thing.Field("opaque") && thing.Field("opaque")->kind == Kind::Skipped);
        CHECK(thing.Field("variant") && thing.Field("variant")->text == "base\\t\\a.xbm");
        CHECK(!thing.Field("missing"));
    }

    // An object must start with a zero byte
    Cr2wBuilder bad;
    bad.Export("Thing", {1, 0, 0});
    CHECK(!Cr2wTree::Read(bad.Build(), file, error) && !error.empty());
    CHECK(!Cr2wTree::Read(Bytes("not a CR2W file at all, but long enough to have a header and tables........"
                                "......................................................................"
                                "..................................................."),
                          file, error));

    // FileSize reads buffersEnd
    const auto built = b.Build();
    CHECK(Cr2wTree::FileSize(built, 0) == built.size());
    CHECK(Cr2wTree::FileSize(built, 1) == 0);
}

void TestRedPackage()
{
    // names: 0 "", 1 entMeshComponent, 2 name, 3 CName, 4 mesh, 5 raRef:CMesh, 6 body, 7 count, 8 Uint32
    const std::vector<std::string> names{"", "entMeshComponent", "name", "CName", "mesh", "raRef:CMesh", "body",
                                         "count", "Uint32"};
    std::vector<uint8_t> nameValue(2), refValue(2), countValue(4);
    Set<uint16_t>(nameValue, 0, 6);
    Set<int16_t>(refValue, 0, 1);
    Set<uint32_t>(countValue, 0, 42);
    const auto data = MakeRedPackage({0x1111, 0x2222}, names,
                                     {{1, {{2, 3, nameValue}, {4, 5, refValue}, {7, 8, countValue}}}});
    RedPackage::Package package;
    std::string error;
    CHECK(RedPackage::Read(data, package, error));
    CHECK(package.refs == (std::vector<uint64_t>{0x1111, 0x2222}));
    CHECK(package.chunks.size() == 1);
    if (package.chunks.size() == 1)
    {
        const auto& chunk = package.chunks[0];
        CHECK(chunk.type == "entMeshComponent");
        CHECK(chunk.fields.contains("name") && chunk.fields.at("name").text == "body");
        CHECK(chunk.fields.contains("mesh") && chunk.fields.at("mesh").hash == 0x2222);
        CHECK(chunk.fields.contains("count") && chunk.fields.at("count").number == 42);
    }
    CHECK(!RedPackage::Read(Bytes("\x09\x00\x07\x00xxxx"), package, error)); // unsupported version
    CHECK(!RedPackage::Read({}, package, error));
}

void TestLooks()
{
    const std::string entPath = "base\\v\\v.ent", appPath = "base\\v\\v.app", meshPath = "base\\v\\body.mesh";
    const std::string picture = "base\\v\\pic_a.xbm", other = "base\\v\\pic_b.xbm";
    std::unordered_map<uint64_t, std::pair<std::vector<uint8_t>, std::vector<std::vector<uint8_t>>>> files;

    // .ent: e_a -> a, e_b -> b, default e_a
    {
        Cr2wBuilder b;
        const auto app = b.Import(appPath);
        auto appearance = [&](const char* aName, const char* aAppearance) {
            return b.Object({{"name", "CName", b.CName(aName)},
                             {"appearanceResource", "raRef:appearanceAppearanceResource", b.U16(app)},
                             {"appearanceName", "CName", b.CName(aAppearance)}});
        };
        b.Export("entEntityTemplate",
                 b.Object({{"appearances", "array:entTemplateAppearance",
                            b.Array({appearance("e_a", "a"), appearance("e_b", "b")})},
                           {"defaultAppearance", "CName", b.CName("e_a")}}));
        files[Naming::PathHash(entPath)] = {b.Build(), {}};
    }
    // .app: a uses body.mesh@dev, b uses body.mesh with the default mesh appearance (field not written)
    {
        Cr2wBuilder b;
        b.Import(meshPath);
        b.Export("appearanceAppearanceResource",
                 b.Object({{"appearances", "array:handle:appearanceAppearanceDefinition",
                            b.Array({b.Handle(1), b.Handle(2)})}}));
        b.Export("appearanceAppearanceDefinition",
                 b.Object({{"name", "CName", b.CName("a")},
                           {"compiledData", "serializationDeferredDataBuffer", b.U16(1)}}));
        b.Export("appearanceAppearanceDefinition",
                 b.Object({{"name", "CName", b.CName("b")},
                           {"compiledData", "serializationDeferredDataBuffer", b.U16(2)}}));
        const std::vector<std::string> names{"", "entMeshComponent", "name", "CName", "mesh", "raRef:CMesh", "body",
                                             "meshAppearance", "dev"};
        std::vector<uint8_t> component(2), ref(2), devName(2);
        Set<uint16_t>(component, 0, 6);
        Set<int16_t>(ref, 0, 0);
        Set<uint16_t>(devName, 0, 8);
        const auto withDev = MakeRedPackage({Naming::PathHash(meshPath)}, names,
                                            {{1, {{2, 3, component}, {4, 5, ref}, {7, 3, devName}}}});
        const auto withDefault =
            MakeRedPackage({Naming::PathHash(meshPath)}, names, {{1, {{2, 3, component}, {4, 5, ref}}}});
        files[Naming::PathHash(appPath)] = {b.Build(), {withDev, withDefault}};
    }
    // mesh: material "m" (local 0) shows pic_a, "n" (local 1) shows pic_b. Appearance "dev" uses m, "default" uses n
    {
        Cr2wBuilder material0, material1;
        material0.Import(picture);
        material1.Import(other);
        auto list = material0.Build();
        Cr2wBuilder::Append(list, material1.Build());

        Cr2wBuilder b;
        auto entry = [&](const char* aName, uint16_t aIndex) {
            Cr2wBuilder::Fields fields{{"name", "CName", b.CName(aName)}, {"isLocalInstance", "Bool", {1}}};
            if (aIndex != 0) // the default value is not written
                fields.insert(fields.begin() + 1, {"index", "Uint16", b.U16(aIndex)});
            return b.Object(fields);
        };
        b.Export("CMesh",
                 b.Object({{"materialEntries", "array:CMeshMaterialEntry", b.Array({entry("m", 0), entry("n", 1)})},
                           {"localMaterialBuffer", "meshMeshMaterialBuffer",
                            b.Object({{"rawData", "DataBuffer", b.U32(0x80000001u)}})},
                           {"appearances", "array:handle:meshMeshAppearance", b.Array({b.Handle(1), b.Handle(2)})}}));
        b.Export("meshMeshAppearance", b.Object({{"name", "CName", b.CName("dev")},
                                                  {"chunkMaterials", "array:CName", b.Array({b.CName("m")})}}));
        b.Export("meshMeshAppearance", b.Object({{"chunkMaterials", "array:CName", b.Array({b.CName("n")})}}));
        files[Naming::PathHash(meshPath)] = {b.Build(), {list}};
    }

    const Chain::Reader read = [&](uint64_t aHash, std::vector<uint8_t>& aMain,
                                   std::vector<std::vector<uint8_t>>& aBuffers) {
        const auto it = files.find(aHash);
        if (it == files.end())
            return false;
        aMain = it->second.first;
        aBuffers = it->second.second;
        return true;
    };
    const auto rows = Looks::Resolve({{entPath, "e_a"}, {entPath, "default"}, {entPath, "e_b"}, {entPath, "e_x"},
                                      {"base\\v\\missing.ent", "e_a"}},
                                     read);
    CHECK(rows.size() == 5);
    if (rows.size() == 5)
    {
        CHECK(rows[0].error.empty() && rows[0].appAppearance == "a" && rows[0].app == appPath);
        CHECK(rows[0].parts.size() == 1 && rows[0].parts[0].component == "body" && rows[0].parts[0].mesh == meshPath &&
              rows[0].parts[0].meshAppearance == "dev");
        CHECK(rows[0].textures == (std::set<std::string>{picture}));
        CHECK(rows[1].error.empty() && rows[1].appAppearance == "a" && rows[1].textures == rows[0].textures);
        CHECK(rows[2].error.empty() && rows[2].parts.size() == 1 && rows[2].parts[0].meshAppearance == "default" &&
              rows[2].textures == (std::set<std::string>{other}));
        CHECK(!rows[3].error.empty()); // no such appearance
        CHECK(!rows[4].error.empty()); // no such file
    }
}

void TestFindRows()
{
    auto row = [](const char* aPicture, const char* aMesh) {
        Looks::Row r;
        r.ent = "base\\v\\v.ent";
        r.app = "base\\v\\v.app";
        r.parts = {{"body", aMesh, "dev"}};
        r.textures = {aPicture, "base\\v\\normal.xbm", "engine\\textures\\editor\\white.xbm"};
        return r;
    };
    std::vector<Looks::Row> rows{row("base\\v\\a.xbm", "base\\v\\a.mesh"), row("base\\v\\b.xbm", "base\\v\\b.mesh"),
                                 row("base\\v\\c.xbm", "base\\v\\c.mesh"), row("base\\v\\a.xbm", "base\\v\\a.mesh")};
    rows[3].error = "could not be followed";
    const Detect::IsPicture isPicture = [](const std::string& aPath) { return aPath.find("normal") == std::string::npos; };
    const std::unordered_set<uint64_t> mod{Naming::PathHash("base\\v\\a.xbm"), Naming::PathHash("base\\v\\b.mesh"),
                                           Naming::PathHash("base\\v\\normal.xbm"),
                                           Naming::PathHash("engine\\textures\\editor\\white.xbm")};
    const auto hits = Detect::FindRows(rows, mod, isPicture);
    CHECK(hits.size() == 3); // rows 0, 1, 2 (normal.xbm is in every row); row 3 has an error
    if (hits.size() == 3)
    {
        CHECK(hits[0].row == 0 && hits[0].convert && hits[0].pictures == std::vector<std::string>{"base\\v\\a.xbm"});
        CHECK(hits[0].replaced == (std::vector<std::string>{"base\\v\\a.xbm", "base\\v\\normal.xbm"}));
        CHECK(hits[1].row == 1 && !hits[1].convert); // only the mesh and the normal map: no picture
        CHECK(hits[1].replaced == (std::vector<std::string>{"base\\v\\b.mesh", "base\\v\\normal.xbm"}));
        CHECK(hits[2].row == 2 && !hits[2].convert && hits[2].pictures.empty());
    }
    CHECK(Detect::FindRows(rows, {}, isPicture).empty());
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

void TestChooseOwners()
{
    // In load order: A changes x and y, B changes y and z, C changes x and z
    const auto owners = Convert::ChooseOwners({{"x", "y"}, {"y", "z"}, {"x", "z"}});
    CHECK(owners.size() == 3);
    if (owners.size() == 3)
    {
        CHECK(owners[0] == (std::set<std::string>{"x", "y"}));
        CHECK(owners[1] == (std::set<std::string>{"z"}));
        CHECK(owners[2].empty());
    }
    CHECK(Convert::ChooseOwners({}).empty());
}

void TestTakeOwners()
{
    const std::vector<Looks::Row> rows{{.ent = "base\\vm_1.ent", .name = "a_x"}, {.ent = "base\\vm_1.ent", .name = "b_x"}};
    const std::vector<std::string> categories{"VM-A", "VM-B"};
    const auto hit = [](const std::string& aPath, const std::string& aReplaced) {
        Detect::Hit out;
        out.target = {"Posters", aPath};
        out.replaced = {aReplaced};
        out.convert = true;
        return out;
    };
    const auto rowHit = [](size_t aRow, const std::string& aReplaced) {
        Detect::RowHit out;
        out.row = aRow;
        out.replaced = {aReplaced};
        out.convert = true;
        return out;
    };
    // In load order: M1 and M2 change the poster and row 0, M2 also row 1. M3 is turned off and changes another poster
    const auto make = [&] {
        return std::vector<Convert::ModChanges>{
            {"M1.archive", true, {hit("base\\p.mesh", "base\\p1.xbm")}, {rowHit(0, "base\\a1.xbm")}},
            {"M2.archive", true, {hit("base\\p.mesh", "base\\p2.xbm")},
             {rowHit(0, "base\\a2.xbm"), rowHit(1, "base\\b2.xbm")}},
            {"M3.archive", false, {hit("base\\q.mesh", "base\\q3.xbm")}, {}},
        };
    };

    // Vanilla on: nothing is kept, and every hit is still converted
    auto mods = make();
    auto owners = Convert::TakeOwners(mods, rows, categories, true);
    CHECK(owners.keep.empty() && owners.kept.empty() && owners.keptTargets == 0);
    CHECK(owners.entityChanges);
    CHECK(mods[0].hits[0].convert && mods[0].rowHits[0].convert && mods[1].rowHits[1].convert);

    // Vanilla off: M1 owns the poster and row 0, M2 owns row 1, M3 owns the other poster
    mods = make();
    owners = Convert::TakeOwners(mods, rows, categories, false);
    CHECK(!mods[0].hits[0].convert && !mods[0].rowHits[0].convert);
    CHECK(mods[1].hits[0].convert && mods[1].rowHits[0].convert && !mods[1].rowHits[1].convert);
    CHECK(!mods[2].hits[0].convert);
    // The files of every owner are left as the game resolves them, those of M3 (turned off) too
    CHECK(owners.keep == (std::unordered_set<uint64_t>{Naming::PathHash("base\\p1.xbm"), Naming::PathHash("base\\a1.xbm"),
                                                      Naming::PathHash("base\\b2.xbm"), Naming::PathHash("base\\q3.xbm")}));
    // Only the owners with convert on get pool entries for the original places
    CHECK(owners.keptTargets == 3 && owners.kept.size() == 3);
    CHECK((owners.kept[{"M1.archive", "Posters"}] == std::vector<Pools::Variant>{{"base\\p.mesh", ""}}));
    CHECK((owners.kept[{"M1.archive", "VM-A"}] == std::vector<Pools::Variant>{{"base\\vm_1.ent", "a_x"}}));
    CHECK((owners.kept[{"M2.archive", "VM-B"}] == std::vector<Pools::Variant>{{"base\\vm_1.ent", "b_x"}}));
    CHECK(owners.entityChanges);

    // Entity rows changed only by a mod turned off are no entity changes
    std::vector<Convert::ModChanges> off{{"M4.archive", false, {}, {rowHit(0, "base\\a4.xbm")}}};
    CHECK(!Convert::TakeOwners(off, rows, categories, true).entityChanges);
}

void TestPools()
{
    using Pools::Variant;
    const Variant m1a{"pcx\\m1\\vm_1.ent", "a_x"}, m2a{"pcx\\m2\\vm_1.ent", "a_x"}, keptA{"base\\vm_1.ent", "a_x"};
    const Pools::Key m1A{"M1.archive", "VM-A"}, m2A{"M2.archive", "VM-A"};
    Pools::Input input;
    input.copies[m2A] = {m2a};
    input.kept[m1A] = {keptA}; // M1 wins the load order and keeps the original place
    input.entityCategories = {{"VM-A", {keptA}}, {"VM-B", {{"base\\vm_1.ent", "b_x"}}}, {"VM-C", {{"base\\vm_1.ent", "c_x"}}}};
    input.entityChanges = true;
    input.irfPools = {{"Vanilla-VM-A", "VM-A", true}, {"Vanilla-VM-B", "VM-B", false}, {"Framework-VM-C", "VM-C", true}};

    // IRF's vanilla pool of A is on: it shows M1 at the original place, so the kept row is not written.
    // B has no enabled pool: it gets a KeepOn pool. C has another mod's pool
    auto plan = Pools::Make(input);
    CHECK(plan.modPools.size() == 1 && plan.modPools[m2A] == std::vector<Variant>{m2a});
    CHECK(plan.keepOnPools.size() == 1 && plan.keepOnPools.contains("VM-B"));

    // IRF's vanilla pool of A is off: M1's pool gets the vanilla row
    input.irfPools[0].enabled = false;
    plan = Pools::Make(input);
    CHECK(plan.modPools.size() == 2 && plan.modPools[m1A] == std::vector<Variant>{keptA});
    CHECK(!plan.keepOnPools.contains("VM-A"));

    // The user turned off both of our pools of A: A is left without an enabled pool
    input.enabled = [](const Pools::Key& aKey) { return aKey.second != "VM-A"; };
    plan = Pools::Make(input);
    CHECK(plan.keepOnPools.contains("VM-A") && plan.keepOnPools["VM-A"] == std::vector<Variant>{keptA});

    // No entity changes: no KeepOn pools, even for categories without a pool
    input.entityChanges = false;
    CHECK(Pools::Make(input).keepOnPools.empty());

    CHECK(Pools::VanillaPoolName("VendingMachine-A") == "Vanilla-VendingMachine-A");

    // While the game runs: KeepOn pools to turn on where no other enabled pool is left, and off where another enabled
    // pool came back (the user turned a mod's pool on again in IRF's screen)
    const auto keepOnName = [](const std::string& aCategory) { return "PropCoexist-KeepOn-" + aCategory; };
    const std::vector<Pools::IrfPool> files{{"Vanilla-VM-A", "VM-A", false},
                                            {"PropCoexist-1-M2-VM-A", "VM-A", true},
                                            {"PropCoexist-KeepOn-VM-A", "VM-A", true}, // A has M2's pool again
                                            {"PropCoexist-KeepOn-VM-B", "VM-B", false}, // B has no enabled pool
                                            {"Framework-VM-C", "VM-C", true},
                                            {"Vanilla-Posters", "Posters", false}};
    CHECK(Pools::KeepOnChanges(files, input.entityCategories, keepOnName) ==
          (std::vector<Pools::KeepOnChange>{{"VM-A", false}, {"VM-B", true}}));
    // A KeepOn pool does not count as covering its own category
    const std::vector<Pools::IrfPool> onlyKeepOn{{"PropCoexist-KeepOn-VM-A", "VM-A", true},
                                                 {"PropCoexist-KeepOn-VM-B", "VM-B", true},
                                                 {"PropCoexist-KeepOn-VM-C", "VM-C", true}};
    CHECK(Pools::KeepOnChanges(onlyKeepOn, input.entityCategories, keepOnName).empty());
    CHECK(Pools::KeepOnChanges({}, input.entityCategories, keepOnName) ==
          (std::vector<Pools::KeepOnChange>{{"VM-A", true}, {"VM-B", true}, {"VM-C", true}}));
}

void TestConvertRows()
{
    // Vanilla: .ent -> .app -> meshA (picA) and meshB (picB). The .app's buffer refers to the meshes by path hash.
    // The mod replaces picA, which only row e_a shows
    const std::string ent = "base\\gameplay\\devices\\vm\\vm_1.ent";
    const std::string app = "base\\gameplay\\devices\\vm\\appearances\\vm.app";
    const std::string meshA = "base\\environment\\decoration\\vm\\vm_a.mesh";
    const std::string meshB = "base\\environment\\decoration\\vm\\vm_b.mesh";
    const std::string picA = "base\\environment\\decoration\\vm\\textures\\vm_a_x.xbm";
    const std::string picB = "base\\environment\\decoration\\vm\\textures\\vm_b_x.xbm";
    auto stored = [](std::vector<uint8_t> aMain, std::vector<std::vector<uint8_t>> aBuffers = {}) {
        Archive::File file;
        file.segments.push_back({static_cast<uint32_t>(aMain.size()), std::move(aMain)});
        for (auto& buffer : aBuffers)
            file.segments.push_back({static_cast<uint32_t>(buffer.size()), std::move(buffer)});
        return file;
    };
    std::vector<uint8_t> appBuffer(24, 0xEE);
    Set<uint64_t>(appBuffer, 4, Naming::PathHash(meshA));
    Set<uint64_t>(appBuffer, 13, Naming::PathHash(meshB)); // at any offset
    std::unordered_map<uint64_t, Archive::File> vanilla;
    vanilla[Naming::PathHash(ent)] = stored(MakeCr2wWithImports({app}));
    vanilla[Naming::PathHash(app)] = stored(MakeCr2wWithImports({meshA, meshB}, 1), {appBuffer});
    // meshA keeps its material as a CR2W file embedded in a buffer (with its own checksums), like the vending meshes
    auto material = MakeCr2wWithImports({picA});
    Set<uint32_t>(material, 28, static_cast<uint32_t>(material.size())); // buffersEnd
    vanilla[Naming::PathHash(meshA)] = stored(MakeCr2wWithImports({}, 1), {material});
    vanilla[Naming::PathHash(meshB)] = stored(MakeCr2wWithImports({picB}));
    vanilla[Naming::PathHash(picA)] = stored(Bytes("vanilla a"));
    vanilla[Naming::PathHash(picB)] = stored(Bytes("vanilla b"));
    std::unordered_map<uint64_t, Archive::File> mod;
    mod[Naming::PathHash(picA)] = stored(Bytes("mod a"));

    auto row = [&](const char* aName, const std::string& aMesh, const std::string& aPicture) {
        Looks::Row r;
        r.ent = ent;
        r.name = aName;
        r.app = app;
        r.parts = {{"body", aMesh, "dev", {aPicture}}};
        r.textures = {aPicture};
        return r;
    };
    const std::vector<Looks::Row> rows{row("e_a", meshA, picA), row("e_b", meshB, picB)};
    const std::unordered_set<uint64_t> modHashes{Naming::PathHash(picA)};
    const auto hits = Detect::FindRows(rows, modHashes, [](const std::string&) { return true; });
    CHECK(hits.size() == 1 && hits[0].row == 0 && hits[0].convert);

    auto reader = [](const std::unordered_map<uint64_t, Archive::File>& aFiles) {
        return [&aFiles](uint64_t aHash, Archive::File& aOut) {
            const auto it = aFiles.find(aHash);
            if (it == aFiles.end())
                return false;
            aOut = it->second;
            return true;
        };
    };
    const std::string archive = "archive\\pc\\mod\\Vending.archive";
    const auto result = Convert::BuildRows(rows, {"VendingMachine-A", "VendingMachine-A"}, hits, archive, reader(mod),
                                           reader(vanilla));
    CHECK(result.errors.empty());
    CHECK(result.copies.size() == 4); // .ent, .app, meshA, picA (not meshB, picB)
    CHECK(result.restore == (std::vector<uint64_t>{Naming::PathHash(picA)}));
    const auto newEnt = Naming::NewPath(ent, archive), newApp = Naming::NewPath(app, archive);
    const auto newMeshA = Naming::NewPath(meshA, archive), newPicA = Naming::NewPath(picA, archive);
    CHECK(result.candidates.size() == 1);
    if (result.candidates.size() == 1)
    {
        const auto& candidate = result.candidates[0];
        CHECK(candidate.category == "VendingMachine-A" && candidate.original == ent && candidate.path == newEnt &&
              candidate.appearance == "e_a");
    }

    std::unordered_map<uint64_t, const Archive::File*> copies;
    for (const auto& file : result.copies)
        copies[file.hash] = &file;
    std::vector<std::string> imports;
    std::string error;
    CHECK(copies.contains(Naming::PathHash(newEnt)) &&
          Cr2w::ReadImports(copies[Naming::PathHash(newEnt)]->segments[0].data, imports, error) &&
          imports == (std::vector<std::string>{newApp}));
    const auto* appCopy = copies.contains(Naming::PathHash(newApp)) ? copies[Naming::PathHash(newApp)] : nullptr;
    CHECK(appCopy && Cr2w::ReadImports(appCopy->segments[0].data, imports, error) &&
          imports == (std::vector<std::string>{newMeshA, meshB}));
    CHECK(appCopy && appCopy->segments.size() == 2);
    if (appCopy && appCopy->segments.size() == 2)
    {
        const auto& buffer = appCopy->segments[1].data;
        CHECK(Get<uint64_t>(buffer, 4) == Naming::PathHash(newMeshA)); // replaced
        CHECK(Get<uint64_t>(buffer, 13) == Naming::PathHash(meshB));   // kept
        // The buffer table holds the checksum of the rewritten buffer
        const auto& main = appCopy->segments[0].data;
        const auto bufferTable = Get<uint32_t>(main, 40 + 5 * 12);
        CHECK(Get<uint32_t>(main, bufferTable + 20) == Crc32(buffer, 0, buffer.size()));
    }
    // The embedded material points to the copied picture, and its own header checksum is valid
    const auto* meshCopy = copies.contains(Naming::PathHash(newMeshA)) ? copies[Naming::PathHash(newMeshA)] : nullptr;
    CHECK(meshCopy && meshCopy->segments.size() == 2);
    if (meshCopy && meshCopy->segments.size() == 2)
    {
        const auto& embedded = meshCopy->segments[1].data;
        CHECK(Cr2w::ReadImports(embedded, imports, error) && imports == (std::vector<std::string>{newPicA}));
        CHECK(Get<uint32_t>(embedded, 32) == HeaderCrc(embedded));
        CHECK(Get<uint32_t>(embedded, 28) == embedded.size()); // still one file of the same size
    }
    CHECK(copies.contains(Naming::PathHash(newPicA)) &&
          copies[Naming::PathHash(newPicA)]->segments[0].data == Bytes("mod a"));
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

    // The vanilla switch: off unless a line turns it on
    CHECK(!parsed.vanilla);
    CHECK(Settings::Parse("vanilla\t1\n").vanilla);
    CHECK(!Settings::Parse("vanilla\t1\nvanilla\t0\n").vanilla);
    const auto badVanilla = Settings::Parse("vanilla\tyes\n");
    CHECK(!badVanilla.vanilla && badVanilla.errors.size() == 1);

    const auto state = Settings::FormatState({{"archive\\pc\\mod\\A.archive", 65, true, {"P-1", "P-2"}},
                                              {"archive\\pc\\mod\\B.archive", 6, false, {}}},
                                             true);
    CHECK(state.substr(state.find('\n') + 1) ==
          "vanilla\t1\narchive\\pc\\mod\\A.archive\t65\t1\tP-1 P-2\narchive\\pc\\mod\\B.archive\t6\t0\t\n");
    const auto off = Settings::FormatState({}, false);
    CHECK(off.substr(off.find('\n') + 1) == "vanilla\t0\n");

    // pools.tsv reads back what it wrote, and skips lines it can't read
    const std::map<std::string, bool> pools{{"PropCoexist-1-A-Posters", true}, {"PropCoexist-1-A-VM-B", false}};
    CHECK(Settings::ParsePools(Settings::FormatPools(pools)) == pools);
    CHECK(Settings::ParsePools("P\t2\n\t1\nP\nQ\t0\r\n") == (std::map<std::string, bool>{{"Q", false}}));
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
    CHECK(empty.find("Vanilla versions of replaced pictures: off\n") != std::string::npos);
    Report::Start on;
    on.vanilla = true;
    CHECK(Report::Compose(on).find("Vanilla versions of replaced pictures: on\n") != std::string::npos);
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
    TestCr2wTree();
    TestRedPackage();
    TestLooks();
    TestFindRows();
    TestNewPath();
    TestConvert();
    TestChooseOwners();
    TestTakeOwners();
    TestPools();
    TestConvertRows();
    TestSettings();
    TestReport();
    if (g_failures == 0)
        std::printf("all tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
