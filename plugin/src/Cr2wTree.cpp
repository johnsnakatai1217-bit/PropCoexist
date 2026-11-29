#include "Cr2wTree.hpp"

#include "Util.hpp"

namespace
{
constexpr uint32_t Magic = 0x57325243; // "CR2W"
constexpr size_t HeaderSize = 40;      // magic (4) + file header (36)
constexpr size_t TableCount = 10;
constexpr size_t TableSize = 12; // offset, itemCount, crc32
constexpr size_t StringsTable = 0;
constexpr size_t NamesTable = 1;
constexpr size_t ImportsTable = 2;
constexpr size_t ExportsTable = 4;
constexpr size_t NameSize = 8;    // offset in the string table, hash
constexpr size_t ImportSize = 8;  // offset in the string table, class name index, flags
constexpr size_t ExportSize = 24; // class name, flags, parent, dataSize, dataOffset, template, crc32

using Cr2wTree::Value;

// Bytes of the fixed-size types, by the type name written in the file
size_t FixedSize(std::string_view aType)
{
    if (aType == "Bool" || aType == "Uint8" || aType == "Int8")
        return 1;
    if (aType == "Uint16" || aType == "Int16")
        return 2;
    if (aType == "Uint32" || aType == "Int32" || aType == "Float")
        return 4;
    if (aType == "Uint64" || aType == "Int64" || aType == "Double" || aType == "CRUID" || aType == "TweakDBID" ||
        aType == "CDateTime")
        return 8;
    return 0;
}

class Parser
{
public:
    Parser(const std::vector<uint8_t>& aData, const Cr2wTree::File& aFile)
        : m_data(aData)
        , m_file(aFile)
    {
    }

    // An object (struct or export): a zero byte, then fields (name, type, size, value) until a name of 0
    bool Object(size_t& aPos, size_t aEnd, const std::string& aType, Value& aOut)
    {
        aOut = {};
        aOut.kind = Value::Kind::Object;
        aOut.type = aType;
        uint8_t zero = 0;
        if (!Take(aPos, aEnd, zero) || zero != 0)
            return Fail("an object does not start with a zero byte");
        while (true)
        {
            uint16_t name = 0;
            if (!Take(aPos, aEnd, name))
                return false;
            if (name == 0)
                return true;
            uint16_t type = 0;
            uint32_t size = 0;
            if (!Take(aPos, aEnd, type) || !Take(aPos, aEnd, size) || size < 4 || aPos + size - 4 > aEnd)
                return Fail("a field does not fit in its object");
            const size_t valueEnd = aPos + size - 4;
            Value value;
            size_t valuePos = aPos;
            if (!Typed(valuePos, valueEnd, Name(type), true, value))
                return false;
            aOut.fields.emplace_back(Name(name), std::move(value));
            aPos = valueEnd;
        }
    }

    const std::string& Error() const
    {
        return m_error;
    }

private:
    // A value of type aType. aSized: the value fills aPos..aEnd exactly (a field), so unknown types can be skipped
    bool Typed(size_t& aPos, size_t aEnd, const std::string& aType, bool aSized, Value& aOut)
    {
        aOut = {};
        aOut.type = aType;
        if (aType == "CName")
        {
            uint16_t index = 0;
            if (!Take(aPos, aEnd, index))
                return false;
            aOut.kind = Value::Kind::Name;
            aOut.text = Name(index);
            return true;
        }
        if (const auto size = FixedSize(aType); size > 0)
        {
            if (aPos + size > aEnd)
                return Fail("a value does not fit: " + aType);
            int64_t number = 0;
            if (aType == "Float")
                number = static_cast<int64_t>(Util::Get<float>(m_data, aPos));
            else if (aType == "Double")
                number = static_cast<int64_t>(Util::Get<double>(m_data, aPos));
            else if (aType.starts_with("Int"))
                number = size == 1 ? Util::Get<int8_t>(m_data, aPos)
                       : size == 2 ? Util::Get<int16_t>(m_data, aPos)
                       : size == 4 ? Util::Get<int32_t>(m_data, aPos)
                                   : Util::Get<int64_t>(m_data, aPos);
            else
                number = size == 1 ? Util::Get<uint8_t>(m_data, aPos)
                       : size == 2 ? Util::Get<uint16_t>(m_data, aPos)
                       : size == 4 ? Util::Get<uint32_t>(m_data, aPos)
                                   : static_cast<int64_t>(Util::Get<uint64_t>(m_data, aPos));
            aPos += size;
            aOut.kind = Value::Kind::Number;
            aOut.number = number;
            return true;
        }
        if (aType.starts_with("array:"))
        {
            int32_t count = 0;
            if (!Take(aPos, aEnd, count) || count < 0)
                return Fail("bad array count: " + aType);
            aOut.kind = Value::Kind::Array;
            const auto element = aType.substr(6);
            for (int32_t i = 0; i < count; ++i)
            {
                Value item;
                if (!Typed(aPos, aEnd, element, false, item))
                    return false;
                aOut.items.push_back(std::move(item));
            }
            return true;
        }
        if (aType.starts_with("handle:") || aType.starts_with("whandle:"))
        {
            int32_t pointer = 0;
            if (!Take(aPos, aEnd, pointer))
                return false;
            aOut.kind = Value::Kind::Handle;
            aOut.index = pointer - 1;
            return true;
        }
        if (aType.starts_with("rRef:") || aType.starts_with("raRef:"))
        {
            uint16_t index = 0;
            if (!Take(aPos, aEnd, index))
                return false;
            aOut.kind = Value::Kind::Ref;
            if (index > 0 && index <= m_file.imports.size())
                aOut.text = m_file.imports[index - 1];
            return true;
        }
        if (aType == "DataBuffer")
        {
            uint32_t value = 0;
            if (!Take(aPos, aEnd, value))
                return false;
            aOut.kind = Value::Kind::Buffer;
            if (value > 0x80000000u)
                aOut.index = static_cast<int64_t>(value ^ 0x80000000u) - 1;
            else if (value < 0x80000000u)
                aPos += value; // inline data
            return aPos <= aEnd || Fail("inline data does not fit");
        }
        if (aType == "Variant" || aType == "CVariant")
        {
            // The value's type name, its size (including these 4 bytes), then the value
            uint16_t type = 0;
            uint32_t size = 0;
            if (!Take(aPos, aEnd, type) || !Take(aPos, aEnd, size) || size < 4 || aPos + size - 4 > aEnd)
                return Fail("a variant does not fit");
            const size_t valueEnd = aPos + size - 4;
            if (size > 4 && !Typed(aPos, valueEnd, Name(type), true, aOut))
                return false;
            aPos = valueEnd;
            return true;
        }
        if (aType == "serializationDeferredDataBuffer")
        {
            uint16_t pointer = 0;
            if (!Take(aPos, aEnd, pointer))
                return false;
            aOut.kind = Value::Kind::Buffer;
            aOut.index = static_cast<int64_t>(pointer) - 1;
            return true;
        }
        // Other types: a struct if it reads as one and, for a field, fills it exactly. Otherwise skipped (fields only)
        if (aSized)
        {
            const auto start = aPos;
            const auto error = m_error;
            if (aPos < aEnd && m_data[aPos] == 0 && Object(aPos, aEnd, aType, aOut) && aPos == aEnd)
                return true;
            m_error = error;
            aOut = {};
            aOut.type = aType;
            aPos = start;
            return true;
        }
        return Object(aPos, aEnd, aType, aOut);
    }

    template<typename T>
    bool Take(size_t& aPos, size_t aEnd, T& aOut)
    {
        if (aPos + sizeof(T) > aEnd)
            return Fail("unexpected end of data");
        aOut = Util::Get<T>(m_data, aPos);
        aPos += sizeof(T);
        return true;
    }

    const std::string& Name(size_t aIndex)
    {
        static const std::string none;
        return aIndex < m_file.names.size() ? m_file.names[aIndex] : none;
    }

    bool Fail(const std::string& aError)
    {
        m_error = aError;
        return false;
    }

    const std::vector<uint8_t>& m_data;
    const Cr2wTree::File& m_file;
    std::string m_error;
};

std::string StringAt(const std::vector<uint8_t>& aMain, size_t aStrings, size_t aStringsSize, size_t aOffset)
{
    std::string text;
    for (size_t i = aStrings + aOffset; i < aStrings + aStringsSize && aMain[i] != 0; ++i)
        text += static_cast<char>(aMain[i]);
    return text;
}

size_t TableOffset(size_t aIndex)
{
    return HeaderSize + aIndex * TableSize;
}
} // namespace

const Cr2wTree::Value* Cr2wTree::Value::Field(std::string_view aName) const
{
    for (const auto& [name, value] : fields)
    {
        if (name == aName)
            return &value;
    }
    return nullptr;
}

bool Cr2wTree::ReadTables(const std::vector<uint8_t>& aMain, File& aOut, std::string& aError)
{
    aOut = {};
    if (aMain.size() < HeaderSize + TableCount * TableSize || Util::Get<uint32_t>(aMain, 0) != Magic)
    {
        aError = "not a CR2W file";
        return false;
    }
    const auto table = [&](size_t aIndex, size_t aItemSize, size_t& aOffset, size_t& aCount) {
        aOffset = Util::Get<uint32_t>(aMain, TableOffset(aIndex));
        aCount = Util::Get<uint32_t>(aMain, TableOffset(aIndex) + 4);
        return aOffset + aCount * aItemSize <= aMain.size();
    };
    size_t strings = 0, stringsSize = 0, names = 0, nameCount = 0, imports = 0, importCount = 0;
    if (!table(StringsTable, 1, strings, stringsSize) || !table(NamesTable, NameSize, names, nameCount) ||
        !table(ImportsTable, ImportSize, imports, importCount))
    {
        aError = "unexpected table layout";
        return false;
    }
    for (size_t i = 0; i < nameCount; ++i)
        aOut.names.push_back(StringAt(aMain, strings, stringsSize, Util::Get<uint32_t>(aMain, names + i * NameSize)));
    for (size_t i = 0; i < importCount; ++i)
        aOut.imports.push_back(
            StringAt(aMain, strings, stringsSize, Util::Get<uint32_t>(aMain, imports + i * ImportSize)));
    return true;
}

bool Cr2wTree::Read(const std::vector<uint8_t>& aMain, File& aOut, std::string& aError)
{
    if (!ReadTables(aMain, aOut, aError))
        return false;
    const size_t exports = Util::Get<uint32_t>(aMain, TableOffset(ExportsTable));
    const size_t exportCount = Util::Get<uint32_t>(aMain, TableOffset(ExportsTable) + 4);
    if (exports + exportCount * ExportSize > aMain.size())
    {
        aError = "unexpected export table layout";
        return false;
    }
    Parser parser(aMain, aOut);
    for (size_t i = 0; i < exportCount; ++i)
    {
        const size_t entry = exports + i * ExportSize;
        const auto className = Util::Get<uint16_t>(aMain, entry);
        const size_t size = Util::Get<uint32_t>(aMain, entry + 8);
        size_t pos = Util::Get<uint32_t>(aMain, entry + 12);
        if (pos + size > aMain.size())
        {
            aError = "export " + std::to_string(i) + " does not fit in the file";
            return false;
        }
        const auto type = className < aOut.names.size() ? aOut.names[className] : std::string();
        Value object;
        if (!parser.Object(pos, pos + size, type, object))
        {
            aError = "export " + std::to_string(i) + " (" + type + "): " + parser.Error();
            return false;
        }
        aOut.exports.push_back(std::move(object));
    }
    return true;
}

size_t Cr2wTree::FileSize(const std::vector<uint8_t>& aData, size_t aOffset)
{
    if (aOffset + HeaderSize > aData.size() || Util::Get<uint32_t>(aData, aOffset) != Magic)
        return 0;
    const size_t buffersEnd = Util::Get<uint32_t>(aData, aOffset + 28);
    return aOffset + buffersEnd <= aData.size() ? buffersEnd : 0;
}
