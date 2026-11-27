#pragma once

#include <filesystem>
#include <string>
#include <vector>

// The targets that IRF replaces, read from IRF's category JSON files
namespace Targets
{
struct Target
{
    std::string category; // the category's name (the pools we write point to it)
    std::string path;     // the target resource path, as written in the category
};

struct Result
{
    std::vector<Target> targets;
    std::vector<std::string> skipped; // categories not handled, with the reason
    std::vector<std::string> errors;  // files that could not be read
};

// Reads every *.json in aDirectory. Handles only categories whose entries are all .mesh paths without
// "appearance" (one candidate list per category, so a path in such a category matches any appearance)
Result ReadCategories(const std::filesystem::path& aDirectory);
} // namespace Targets
