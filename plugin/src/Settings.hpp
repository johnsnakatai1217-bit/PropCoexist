#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

// The files shared with the CET mod (the settings screen)
//   settings.tsv: written by the CET mod. One mod per line: convert (1/0) <TAB> weight <TAB> archive relative path.
//                 Also one line "max-weight <TAB> value": the upper limit of the weights (users may edit it), and one
//                 line "vanilla <TAB> 1/0": show the vanilla versions of replaced pictures (0 if there is none)
//   state.tsv:    written by the plugin on every start. One line "vanilla <TAB> 1/0": the vanilla switch used at this
//                 start. Then one mod per line:
//                 archive relative path <TAB> targets <TAB> convert used at this start (1/0) <TAB> pool names (space separated)
//   pools.tsv:    written by the plugin when the game exits normally, before it removes its pools from IRF's folder.
//                 One pool per line: pool name <TAB> enabled (1/0). Only the plugin reads it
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
    // Show the vanilla versions of replaced pictures. When off, the mod that wins the load order keeps each target's
    // original place instead of being converted
    bool vanilla = false;
    std::vector<std::string> errors; // lines that could not be read
};

// Reads settings.tsv. Weights are clamped to MinWeight..maxWeight. The CET mod reads the same file with the same rules
// (load in cet/PropCoexist/init.lua): change both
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

// aVanilla: the vanilla switch used at this start
std::string FormatState(const std::vector<StateRow>& aRows, bool aVanilla);

// pools.tsv: the "enabled" of each pool by its name. Lines that can't be read are skipped
std::map<std::string, bool> ParsePools(std::string_view aText);
std::string FormatPools(const std::map<std::string, bool>& aEnabled);
} // namespace Settings
