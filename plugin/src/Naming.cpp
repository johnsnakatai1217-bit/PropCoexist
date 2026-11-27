// PathHash and ArchiveId are copied from AdCoexist (commit b91dac9, plugin/src/Naming.cpp). Fix bugs in both copies.
#include "Naming.hpp"

#include <cstdio>

#include "Util.hpp"

namespace
{
constexpr size_t MaxPathLength = 216; // same as ResourcePath
} // namespace

uint64_t Naming::PathHash(std::string_view aPath)
{
    // Same normalization as ResourcePath::HashSanitized in RED4ext.SDK:
    // strip leading quotes and separators, collapse repeated separators, turn / into \, lowercase letters,
    // stop at a quote, at most 216 characters
    std::string buffer;
    size_t i = 0;
    if (i < aPath.size() && (aPath[i] == '"' || aPath[i] == '\''))
        ++i;
    while (i < aPath.size() && (aPath[i] == '/' || aPath[i] == '\\'))
        ++i;
    while (i < aPath.size() && aPath[i] != '\0' && aPath[i] != '"' && aPath[i] != '\'')
    {
        if (aPath[i] == '/' || aPath[i] == '\\')
        {
            buffer += '\\';
            ++i;
            while (i < aPath.size() && (aPath[i] == '/' || aPath[i] == '\\'))
                ++i;
        }
        else
        {
            const char c = aPath[i++];
            buffer += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
        }
        if (buffer.size() == MaxPathLength)
            break;
    }
    return buffer.empty() ? 0 : Util::Fnv1a64(buffer);
}

std::string Naming::ArchiveId(std::string_view aRelativePath)
{
    char id[17];
    std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(Util::Fnv1a64(Util::Lower(aRelativePath))));
    return id;
}

std::string Naming::NewPath(std::string_view aOriginal, std::string_view aArchiveRelativePath)
{
    if (aOriginal.size() <= NewPathHeadLength)
        return {};
    const auto head = aOriginal.substr(0, NewPathHeadLength);
    const auto key = Util::Lower(aArchiveRelativePath) + "|" + Util::Lower(head);
    char digits[17];
    std::snprintf(digits, sizeof(digits), "%016llx", static_cast<unsigned long long>(Util::Fnv1a64(key)));
    auto path = std::string("pcx\\") + digits + "\\" + std::string(aOriginal.substr(NewPathHeadLength));
    return path; // "pcx\" (4) + 16 + "\" (1) = 21 characters replace the head, so the length is unchanged
}
