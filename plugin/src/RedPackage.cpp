#include "RedPackage.hpp"

#include "Util.hpp"

namespace
{
size_t IntSize(std::string_view aType)
{
    if (aType == "Bool" || aType == "Uint8" || aType == "Int8")
        return 1;
    if (aType == "Uint16" || aType == "Int16")
        return 2;
    if (aType == "Uint32" || aType == "Int32")
        return 4;
    if (aType == "Uint64" || aType == "Int64")
        return 8;
    return 0;
}
} // namespace

bool RedPackage::Read(const std::vector<uint8_t>& aBuffer, Package& aOut, std::string& aError)
{
    aOut = {};
    const auto& data = aBuffer;
    const auto fits = [&](size_t aPos, size_t aSize) { return aPos + aSize <= data.size(); };
    if (!fits(0, 8))
    {
        aError = "too short for a RedPackage";
        return false;
    }
    const auto version = data[0];
    const auto sections = Util::Get<uint16_t>(data, 2);
    if (version < 2 || version > 4 || (sections != 6 && sections != 7))
    {
        aError = "not a RedPackage (version " + std::to_string(version) + ", " + std::to_string(sections) + " sections)";
        return false;
    }
    size_t pos = 8; // version, unknown byte, sections, component count
    uint32_t refDesc = 0, refData = 0;
    if (sections == 7)
    {
        if (!fits(pos, 8))
            return aError = "truncated header", false;
        refDesc = Util::Get<uint32_t>(data, pos);
        refData = Util::Get<uint32_t>(data, pos + 4);
        pos += 8;
    }
    if (!fits(pos, 20))
        return aError = "truncated header", false;
    const auto nameDesc = Util::Get<uint32_t>(data, pos);
    const auto nameData = Util::Get<uint32_t>(data, pos + 4);
    const auto chunkDesc = Util::Get<uint32_t>(data, pos + 8);
    const auto chunkData = Util::Get<uint32_t>(data, pos + 12);
    pos += 16;
    // Root CRUIDs: index (2), count (2), then 8 bytes each
    const auto cruids = Util::Get<uint16_t>(data, pos + 2);
    pos += 4 + cruids * size_t{8};
    const size_t base = pos;
    if (refData < refDesc || nameData < nameDesc || chunkData < chunkDesc || !fits(base + chunkData, 0))
        return aError = "unexpected section layout", false;

    for (size_t i = 0; i < (refData - refDesc) / 4; ++i)
    {
        const auto bits = Util::Get<uint32_t>(data, base + refDesc + i * 4);
        const size_t offset = bits & 0x7FFFFFu;
        const size_t size = (bits >> 23) & 0xFFu;
        aOut.refs.push_back(size == 8 && fits(base + offset, 8) ? Util::Get<uint64_t>(data, base + offset) : 0);
    }
    for (size_t i = 0; i < (nameData - nameDesc) / 4; ++i)
    {
        const auto bits = Util::Get<uint32_t>(data, base + nameDesc + i * 4);
        std::string name;
        for (size_t p = base + (bits & 0xFFFFFFu); p < data.size() && data[p] != 0; ++p)
            name += static_cast<char>(data[p]);
        aOut.names.push_back(std::move(name));
    }
    const auto nameOf = [&](size_t aIndex) { return aIndex < aOut.names.size() ? aOut.names[aIndex] : std::string(); };

    for (size_t i = 0; i < (chunkData - chunkDesc) / 8; ++i)
    {
        const size_t header = base + chunkDesc + i * 8;
        Chunk chunk;
        chunk.type = nameOf(Util::Get<uint32_t>(data, header));
        const size_t start = base + Util::Get<uint32_t>(data, header + 4);
        if (!fits(start, 2))
            return aError = "chunk " + std::to_string(i) + " is outside the buffer", false;
        const auto fieldCount = Util::Get<uint16_t>(data, start);
        if (!fits(start + 2, fieldCount * size_t{8}))
            return aError = "chunk " + std::to_string(i) + " field table is outside the buffer", false;
        for (size_t f = 0; f < fieldCount; ++f)
        {
            const size_t entry = start + 2 + f * 8;
            Field field;
            field.type = nameOf(Util::Get<uint16_t>(data, entry + 2));
            const size_t at = start + Util::Get<uint32_t>(data, entry + 4);
            if (field.type == "CName" && fits(at, 2))
            {
                field.text = nameOf(Util::Get<uint16_t>(data, at));
                field.decoded = true;
            }
            else if ((field.type.starts_with("rRef:") || field.type.starts_with("raRef:")) && fits(at, 2))
            {
                const auto index = Util::Get<int16_t>(data, at);
                field.hash = index >= 0 && static_cast<size_t>(index) < aOut.refs.size() ? aOut.refs[index] : 0;
                field.decoded = true;
            }
            else if (const auto size = IntSize(field.type); size > 0 && fits(at, size))
            {
                field.number = size == 1 ? data[at]
                             : size == 2 ? Util::Get<uint16_t>(data, at)
                             : size == 4 ? Util::Get<uint32_t>(data, at)
                                         : static_cast<int64_t>(Util::Get<uint64_t>(data, at));
                field.decoded = true;
            }
            chunk.fields.emplace(nameOf(Util::Get<uint16_t>(data, entry)), std::move(field));
        }
        aOut.chunks.push_back(std::move(chunk));
    }
    return true;
}
