// Cut, Section, FitLines and HidePath are copied from AdCoexist (commit f885f45, plugin/src/Report.cpp).
// Fix bugs in both copies.
#include "Report.hpp"

#include "Util.hpp"

// Lengths are counted in bytes. A UTF-8 character is one or more bytes, so this never exceeds the character limit
namespace
{
constexpr std::string_view Indent = "  ";

// Cuts aText to at most aLength bytes without splitting a UTF-8 character
std::string Cut(std::string_view aText, size_t aLength)
{
    if (aText.size() <= aLength)
        return std::string(aText);
    constexpr std::string_view Ellipsis = "...";
    if (aLength < Ellipsis.size())
        return {};
    size_t end = aLength - Ellipsis.size();
    while (end > 0 && (static_cast<unsigned char>(aText[end]) & 0xC0) == 0x80)
        --end;
    return std::string(aText.substr(0, end)) + std::string(Ellipsis);
}

std::string Section(std::string_view aTitle, const std::vector<std::string>& aLines, size_t aBudget)
{
    std::string out(aTitle);
    if (aLines.empty())
        return out + " none\n";
    out += "\n";
    return out + Report::FitLines(aLines, aBudget > out.size() ? aBudget - out.size() : 0);
}
} // namespace

std::string Report::FitLines(const std::vector<std::string>& aLines, size_t aBudget)
{
    std::vector<std::string> lines;
    size_t total = 0;
    for (const auto& line : aLines)
    {
        lines.push_back(std::string(Indent) + Cut(line, LineLength) + "\n");
        total += lines.back().size();
    }
    if (total <= aBudget)
    {
        std::string out;
        for (const auto& line : lines)
            out += line;
        return out;
    }

    // Leave room for the line that tells how many were left out
    constexpr size_t MoreLength = 32;
    std::string out;
    size_t count = 0;
    while (count < lines.size() && out.size() + lines[count].size() + MoreLength <= aBudget)
        out += lines[count++];
    if (out.size() + MoreLength <= aBudget)
        out += std::string(Indent) + "... and " + std::to_string(lines.size() - count) + " more\n";
    return out;
}

std::string Report::HidePath(std::string_view aText, std::string_view aDirectory)
{
    if (aDirectory.empty())
        return std::string(aText);
    const auto text = Util::Lower(aText);
    const auto directory = Util::Lower(aDirectory);
    std::string out;
    size_t pos = 0;
    for (auto found = text.find(directory); found != std::string::npos; found = text.find(directory, pos))
    {
        out += aText.substr(pos, found - pos);
        out += "<game>";
        pos = found + directory.size();
    }
    out += aText.substr(pos);
    return out;
}

std::string Report::Compose(const Start& aStart)
{
    // The header is short (well under 1000 characters), so the lists share the rest
    constexpr size_t ConvertedLength = 1800;
    constexpr size_t TurnedOffLength = 700;
    constexpr size_t NoPictureLength = 700;

    std::string out = "PropCoexist report (contains no folder paths)\n";
    out += "Written: " + aStart.time + "\n";
    out += "PropCoexist " + aStart.propcoexist + ", game " + aStart.game + "\n";
    out += "RED4ext: " + aStart.red4ext + "\n";
    out += "CET: " + aStart.cet + "\n";
    out += "IRF: " + aStart.irf + "\n";
    out += "Installed with: " + aStart.modManager + "\n";
    out += "IRF categories: " + aStart.categories + "\n";
    out += std::string("Vanilla versions of replaced pictures: ") + (aStart.vanilla ? "on" : "off") + "\n";
    out += "Mod archives: " + std::to_string(aStart.modArchives) + "\n";
    out += "This start: " + aStart.result + "\n";
    out += Section("Converted mods:", aStart.converted, ConvertedLength);
    out += Section("Not converted (turned off in PropCoexist's settings):", aStart.turnedOff, TurnedOffLength);
    out += Section("Not converted (replaces no picture):", aStart.noPicture, NoPictureLength);
    out += Section("Problems at this start:", aStart.problems, MaxLength > out.size() ? MaxLength - out.size() : 0);
    return Cut(out, MaxLength);
}
