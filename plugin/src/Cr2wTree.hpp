#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Reads the objects (exports) of a CR2W file into a tree of named values, using only the type names written in the
// file. Values of types it doesn't know are skipped by their size. Enough for .ent, .app and .mesh files
namespace Cr2wTree
{
struct Value
{
    enum class Kind
    {
        Skipped, // a type this reader doesn't decode
        Name,    // CName: text
        Number,  // integers, floats and bools: number (floats are truncated)
        Handle,  // handle:/whandle:: index = export index (-1 for none)
        Ref,     // rRef:/raRef:: text = the imported path (empty for none)
        Buffer,  // DataBuffer, serializationDeferredDataBuffer: index = buffer index (-1 for none or inline data)
        Array,   // items
        Object,  // type, fields
    };

    Kind kind = Kind::Skipped;
    std::string text;
    int64_t number = 0;
    int64_t index = -1;
    std::string type;                                // the type name written in the file
    std::vector<Value> items;                        // Array
    std::vector<std::pair<std::string, Value>> fields; // Object

    // The field with this name, or nullptr (Object only)
    const Value* Field(std::string_view aName) const;
};

struct File
{
    std::vector<std::string> names;   // the name table (CName values index it)
    std::vector<std::string> imports; // the imported paths
    std::vector<Value> exports;       // one Object per export, in export table order
};

// aMain: the CR2W data (decompressed). False with aError if the file can't be read
bool Read(const std::vector<uint8_t>& aMain, File& aOut, std::string& aError);

// The import table and name table only (no objects). Used for CR2W files embedded in buffers
bool ReadTables(const std::vector<uint8_t>& aMain, File& aOut, std::string& aError);

// The size of a CR2W file that starts at aOffset in aData (its buffersEnd), or 0 if there is none
size_t FileSize(const std::vector<uint8_t>& aData, size_t aOffset);
} // namespace Cr2wTree
