#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

// The files shared with the CET mod (the settings screen)
//   settings.tsv: written by the CET mod. One mod per line: convert (1/0) <TAB> weight <TAB> archive relative path.
//                 Also one line "max-weight <TAB> value": the upper limit of the weights (users may edit it)
//   state.tsv:    written by the plugin on every start. One mod per line:
//                 archive relative path <TAB> targets <TAB> convert used at this start (1/0) <TAB> pool names (space separated)
// Lines starting with # are comments
namespace Settings
{
constexpr double DefaultWeight = 1.0;
constexpr double MinWeight = 0.1;
constexpr double DefaultMaxWeight = 100.0;

struct Mod
{
    bool convert = true;
    double weight = DefaultWeight;
};

struct Parsed
{
    std::map<std::string, Mod> mods; // by the lowercase archive relative path
    double maxWeight = DefaultMaxWeight;
    std::vector<std::string> errors; // lines that could not be read
};

// Reads settings.tsv. Weights are clamped to MinWeight..maxWeight
Parsed Parse(std::string_view aText);

// The setting for an archive (the defaults if it has none)
Mod Get(const Parsed& aSettings, std::string_view aArchiveRelative);

struct StateRow
{
    std::string archive;
    unsigned targets = 0;
    bool convert = true;
    std::vector<std::string> pools;
};

std::string FormatState(const std::vector<StateRow>& aRows);
} // namespace Settings
