#include "Settings.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

#include "Util.hpp"

namespace
{
std::vector<std::string_view> Split(std::string_view aText, char aSeparator)
{
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (true)
    {
        const auto end = aText.find(aSeparator, start);
        parts.push_back(aText.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
        if (end == std::string_view::npos)
            return parts;
        start = end + 1;
    }
}

// The whole field as a finite number (from_chars does not depend on the locale)
bool ReadNumber(std::string_view aField, double& aOut)
{
    const auto end = aField.data() + aField.size();
    const auto result = std::from_chars(aField.data(), end, aOut);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(aOut);
}
} // namespace

Settings::Parsed Settings::Parse(std::string_view aText)
{
    Parsed parsed;
    for (auto line : Split(aText, '\n'))
    {
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line.front() == '#')
            continue;
        const auto fields = Split(line, '\t');
        double number = 0;
        if (fields.size() == 2 && fields[0] == "max-weight" && ReadNumber(fields[1], number) && number >= MinWeight)
        {
            parsed.maxWeight = number;
            continue;
        }
        if (fields.size() == 2 && fields[0] == "vanilla" && (fields[1] == "0" || fields[1] == "1"))
        {
            parsed.vanilla = fields[1] == "1";
            continue;
        }
        if (fields.size() != 3 || !ReadNumber(fields[1], number) || (fields[0] != "0" && fields[0] != "1") ||
            fields[2].empty())
        {
            parsed.errors.emplace_back(line);
            continue;
        }
        parsed.mods[Util::Lower(fields[2])] = {fields[0] == "1", number};
    }
    // After all lines, since max-weight may come after the mods
    for (auto& [archive, mod] : parsed.mods)
        mod.weight = std::clamp(mod.weight, MinWeight, parsed.maxWeight);
    return parsed;
}

Settings::Mod Settings::Get(const Parsed& aSettings, std::string_view aArchiveRelative)
{
    const auto it = aSettings.mods.find(Util::Lower(aArchiveRelative));
    return it == aSettings.mods.end() ? Mod{} : it->second;
}

std::map<std::string, bool> Settings::ParsePools(std::string_view aText)
{
    std::map<std::string, bool> enabled;
    for (auto line : Split(aText, '\n'))
    {
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line.front() == '#')
            continue;
        const auto fields = Split(line, '\t');
        if (fields.size() == 2 && !fields[0].empty() && (fields[1] == "0" || fields[1] == "1"))
            enabled[std::string(fields[0])] = fields[1] == "1";
    }
    return enabled;
}

std::string Settings::FormatPools(const std::map<std::string, bool>& aEnabled)
{
    std::string text = "# Written by PropCoexist when the game exits: pool<TAB>enabled\n";
    for (const auto& [name, enabled] : aEnabled)
        text += name + "\t" + (enabled ? "1" : "0") + "\n";
    return text;
}

std::string Settings::FormatState(const std::vector<StateRow>& aRows, bool aVanilla)
{
    std::string text = "# Written by PropCoexist on every start. vanilla used, then archive<TAB>targets<TAB>convert used"
                       "<TAB>pools\n";
    text += std::string("vanilla\t") + (aVanilla ? "1" : "0") + "\n";
    for (const auto& row : aRows)
    {
        text += row.archive + "\t" + std::to_string(row.targets) + "\t" + (row.convert ? "1" : "0") + "\t";
        for (size_t i = 0; i < row.pools.size(); ++i)
            text += (i > 0 ? " " : "") + row.pools[i];
        text += "\n";
    }
    return text;
}
