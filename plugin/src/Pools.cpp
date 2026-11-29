#include "Pools.hpp"

#include <set>

std::string Pools::VanillaPoolName(const std::string& aCategory)
{
    return "Vanilla-" + aCategory;
}

Pools::Plan Pools::Make(const Input& aInput)
{
    std::set<std::string> irfVanillaOn; // categories whose IRF vanilla pool is enabled
    std::set<std::string> covered;      // categories with an enabled pool
    for (const auto& pool : aInput.irfPools)
    {
        if (!pool.enabled)
            continue;
        covered.insert(pool.category);
        if (pool.name == VanillaPoolName(pool.category))
            irfVanillaOn.insert(pool.category);
    }

    Plan plan;
    for (const auto& [key, variants] : aInput.copies)
    {
        auto& pool = plan.modPools[key];
        pool.insert(pool.end(), variants.begin(), variants.end());
    }
    for (const auto& [key, variants] : aInput.kept)
    {
        if (irfVanillaOn.contains(key.second))
            continue;
        auto& pool = plan.modPools[key];
        pool.insert(pool.end(), variants.begin(), variants.end());
    }
    for (const auto& [key, variants] : plan.modPools)
    {
        if (!variants.empty() && (!aInput.enabled || aInput.enabled(key)))
            covered.insert(key.second);
    }

    if (aInput.entityChanges)
    {
        for (const auto& [category, rows] : aInput.entityCategories)
        {
            if (!covered.contains(category) && !rows.empty())
                plan.keepOnPools[category] = rows;
        }
    }
    return plan;
}

std::vector<Pools::KeepOnChange> Pools::KeepOnChanges(
    const std::vector<IrfPool>& aPools, const std::map<std::string, std::vector<Variant>>& aEntityCategories,
    const std::function<std::string(const std::string&)>& aKeepOnName)
{
    std::set<std::string> keepOnNames, keepOnEnabled, covered;
    for (const auto& [category, rows] : aEntityCategories)
        keepOnNames.insert(aKeepOnName(category));
    for (const auto& pool : aPools)
    {
        if (!pool.enabled)
            continue;
        if (keepOnNames.contains(pool.name))
            keepOnEnabled.insert(pool.name);
        else
            covered.insert(pool.category);
    }
    std::vector<KeepOnChange> changes;
    for (const auto& [category, rows] : aEntityCategories)
    {
        if (rows.empty())
            continue;
        const bool needed = !covered.contains(category);
        if (needed != keepOnEnabled.contains(aKeepOnName(category)))
            changes.push_back({category, needed});
    }
    return changes;
}
