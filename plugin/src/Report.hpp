// FitLines and HidePath are copied from AdCoexist (commit f885f45, plugin/src/Report.hpp). Fix bugs in both copies.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Builds the short report for bug reports (red4ext\logs\propcoexist-report.txt). It fits in one Nexus comment
// (5000 characters) and contains no folder paths. Reading the environment and writing the file is up to the caller
namespace Report
{
constexpr size_t MaxLength = 5000; // the whole report
constexpr size_t LineLength = 300; // one line of a list

// Joins as many lines as fit in aBudget characters (each line is indented and ends with "\n").
// Long lines are cut. If some lines don't fit, the last line says how many were left out
std::string FitLines(const std::vector<std::string>& aLines, size_t aBudget);

// Replaces every occurrence of aDirectory (ignoring case) with "<game>"
std::string HidePath(std::string_view aText, std::string_view aDirectory);

struct Start
{
    std::string time;
    std::string propcoexist;   // version
    std::string game;          // version
    std::string red4ext;       // version or "not loaded"
    std::string cet;           // version or "not loaded"
    std::string irf;           // version or "not loaded"
    std::string modManager;    // "MO2", "Vortex" or "manual"
    std::string categories;    // e.g. "13 handled (79 target(s), 210 entity row(s)), 9 not handled"
    bool vanilla = false;      // PropCoexist's vanilla switch used at this start
    unsigned modArchives = 0;
    std::string result;        // what this start did
    std::vector<std::string> converted;  // one line per converted mod
    std::vector<std::string> turnedOff;  // mods not converted because of PropCoexist's settings
    std::vector<std::string> noPicture;  // mods (or parts of them) not converted because they replace no picture
    std::vector<std::string> problems;   // warnings and errors of this start
};

// The whole report. At most MaxLength characters
std::string Compose(const Start& aStart);
} // namespace Report
