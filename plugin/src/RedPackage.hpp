#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Reads the objects (chunks) of a RedPackage buffer, such as the compiledData of an .app appearance.
// Only top-level fields of a few kinds are decoded: CName, resource references and integers
namespace RedPackage
{
struct Field
{
    std::string type;  // the type name written in the buffer
    std::string text;  // CName: the name
    uint64_t hash = 0; // rRef:/raRef:: the referenced path hash (when the package stores references as hashes)
    int64_t number = 0;
    bool decoded = false;
};

struct Chunk
{
    std::string type;
    std::map<std::string, Field> fields;
};

struct Package
{
    std::vector<uint64_t> refs; // the referenced path hashes (8-byte references only)
    std::vector<std::string> names;
    std::vector<Chunk> chunks;
};

// False with aError if the buffer can't be read
bool Read(const std::vector<uint8_t>& aBuffer, Package& aOut, std::string& aError);
} // namespace RedPackage
