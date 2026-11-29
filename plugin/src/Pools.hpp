#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Decides which pools PropCoexist writes into IRF's data\variantPools. No file access, so tests can call it directly
namespace Pools
{
struct Variant
{
    std::string path;
    std::string appearance; // empty: "default"

    bool operator==(const Variant&) const = default;
};

// A pool file that is not ours, as read from IRF's folder
struct IrfPool
{
    std::string name;
    std::string category;
    bool enabled = false;
};

using Key = std::pair<std::string, std::string>; // (mod archive relative path, category)

struct Input
{
    std::map<Key, std::vector<Variant>> copies; // candidates of the converted copies
    std::map<Key, std::vector<Variant>> kept;   // targets a mod keeps in the original place (the vanilla paths)
    std::vector<IrfPool> irfPools;
    // The rows of each entity category (vending machines), as vanilla variants. Empty without entity categories
    std::map<std::string, std::vector<Variant>> entityCategories;
    // Whether a converted mod changes any entity row (converted or kept). Without that, no entity pool is written
    bool entityChanges = false;
    // Whether our pool for a key will be written enabled (the user may have turned it off in IRF's screen)
    std::function<bool(const Key&)> enabled;
};

struct Plan
{
    std::map<Key, std::vector<Variant>> modPools;             // one pool per mod and category
    std::map<std::string, std::vector<Variant>> keepOnPools; // by category
};

// The name of IRF's bundled vanilla pool of a category
std::string VanillaPoolName(const std::string& aCategory);

// - copies always; kept targets only when IRF's vanilla pool of the category is off (when it is on, IRF's vanilla
//   pool already has the vanilla path, which shows the mod that keeps the original place)
// - with entity changes, every entity category that would have no enabled pool gets a pool of its vanilla rows, so
//   that no machine of the shared .ent files is left without a candidate in IRF
Plan Make(const Input& aInput);

struct KeepOnChange
{
    std::string category;
    bool enabled = false; // turn the category's KeepOn pool on (true) or off (false)

    bool operator==(const KeepOnChange&) const = default;
};

// While the game runs, after the user turned pools on or off in IRF's screen: the KeepOn pools to turn on (an entity
// category that no other enabled pool points to) and to turn off (the category has another enabled pool again, so the
// vanilla rows would mix in). aPools: every pool file, ours included. aKeepOnName: the KeepOn pool name of a category
std::vector<KeepOnChange> KeepOnChanges(const std::vector<IrfPool>& aPools,
                                        const std::map<std::string, std::vector<Variant>>& aEntityCategories,
                                        const std::function<std::string(const std::string&)>& aKeepOnName);
} // namespace Pools
