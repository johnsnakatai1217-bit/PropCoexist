#include "Targets.hpp"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

#include "Util.hpp"

namespace fs = std::filesystem;

Targets::Result Targets::ReadCategories(const fs::path& aDirectory)
{
    Result result;
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(aDirectory, ec))
    {
        if (entry.is_regular_file() && Util::Lower(entry.path().extension().string()) == ".json")
            files.push_back(entry.path());
    }
    if (ec)
    {
        result.errors.push_back(aDirectory.string() + ": " + ec.message());
        return result;
    }
    std::sort(files.begin(), files.end());

    for (const auto& file : files)
    {
        const auto label = file.filename().string();
        nlohmann::json json;
        try
        {
            std::ifstream in(file, std::ios::binary);
            json = nlohmann::json::parse(in);
        }
        catch (const std::exception& e)
        {
            result.errors.push_back(label + ": " + e.what());
            continue;
        }
        if (!json.is_object() || !json.contains("name") || !json["name"].is_string() || !json.contains("entries") ||
            !json["entries"].is_array())
        {
            result.errors.push_back(label + ": not a category (needs name and entries)");
            continue;
        }

        const auto name = json["name"].get<std::string>();

        // .ent paths with an appearance on every entry
        std::vector<EntityRow> rows;
        for (const auto& entry : json["entries"])
        {
            if (!entry.is_object() || !entry.contains("resourcePath") || !entry["resourcePath"].is_string() ||
                !entry.contains("appearance") || !entry["appearance"].is_string() ||
                !Util::EndsWith(Util::Lower(entry["resourcePath"].get<std::string>()), ".ent"))
            {
                rows.clear();
                break;
            }
            rows.push_back({name, entry["resourcePath"].get<std::string>(), entry["appearance"].get<std::string>()});
        }
        if (!rows.empty())
        {
            result.entityRows.insert(result.entityRows.end(), rows.begin(), rows.end());
            continue;
        }

        std::vector<std::string> paths;
        std::string reason;
        for (const auto& entry : json["entries"])
        {
            if (!entry.is_object() || !entry.contains("resourcePath") || !entry["resourcePath"].is_string())
            {
                reason = "an entry has no resourcePath";
                break;
            }
            if (entry.contains("appearance"))
            {
                reason = "filters by appearance";
                break;
            }
            const auto path = entry["resourcePath"].get<std::string>();
            if (!Util::EndsWith(Util::Lower(path), ".mesh"))
            {
                reason = "not a .mesh category";
                break;
            }
            paths.push_back(path);
        }
        if (reason.empty() && paths.empty())
            reason = "no entries";
        if (!reason.empty())
        {
            result.skipped.push_back(name + " (" + label + "): " + reason);
            continue;
        }
        for (auto& path : paths)
            result.targets.push_back({name, std::move(path)});
    }
    return result;
}
