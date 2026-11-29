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

// A row of a category that names an .ent with an appearance (e.g. IRF's vending machine categories)
struct EntityRow
{
    std::string category;
    std::string path;       // the .ent path, as written in the category
    std::string appearance; // the Entity Appearance name, as written in the category
};

struct Result
{
    std::vector<Target> targets;
    std::vector<EntityRow> entityRows; // categories whose entries are all .ent paths with an appearance
    std::vector<std::string> skipped; // categories not handled, with the reason
    std::vector<std::string> errors;  // files that could not be read
};

// Reads every *.json in aDirectory. Handles categories whose entries are all .mesh paths without "appearance" (one
// candidate list per category, so a path in such a category matches any appearance) as targets, and categories
// whose entries are all .ent paths with an "appearance" as entity rows. Other categories are skipped
Result ReadCategories(const std::filesystem::path& aDirectory);
} // namespace Targets
