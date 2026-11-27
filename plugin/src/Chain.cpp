#include "Chain.hpp"

#include <algorithm>

#include "Cr2w.hpp"
#include "Naming.hpp"
#include "Util.hpp"

namespace
{
// Extensions of the files a target's picture can come from
constexpr std::string_view FollowedExtensions[] = {".mi", ".mt", ".xbm"};

bool IsEngine(const std::string& aPath)
{
    return Util::Lower(aPath).rfind("engine\\", 0) == 0;
}

bool HasFollowedExtension(const std::string& aText)
{
    const auto lower = Util::Lower(aText);
    return std::any_of(std::begin(FollowedExtensions), std::end(FollowedExtensions),
                       [&](std::string_view aExt) { return Util::EndsWith(lower, aExt); });
}
} // namespace

bool Chain::References(const std::vector<uint8_t>& aMain, const std::vector<std::vector<uint8_t>>& aBuffers,
                       const Exists& aExists, std::vector<std::string>& aOut, std::string& aError)
{
    aOut.clear();
    if (!Cr2w::ReadImports(aMain, aOut, aError))
        return false;

    // Printable runs in the buffers that look like a path to a followed file and name an existing file
    for (const auto& buffer : aBuffers)
    {
        std::string run;
        auto flush = [&] {
            if (run.find('\\') != std::string::npos && HasFollowedExtension(run) &&
                std::find(aOut.begin(), aOut.end(), run) == aOut.end() && aExists(Naming::PathHash(run)))
            {
                aOut.push_back(run);
            }
            run.clear();
        };
        for (uint8_t c : buffer)
        {
            if (c >= 0x20 && c < 0x7F)
                run += static_cast<char>(c);
            else
                flush();
        }
        flush();
    }
    return true;
}

Chain::Graph Chain::Follow(const std::vector<std::string>& aRoots, const Reader& aRead, const Exists& aExists,
                           int aDepth)
{
    Graph graph;
    std::vector<std::pair<std::string, int>> todo;
    for (const auto& root : aRoots)
        todo.emplace_back(root, 0);
    while (!todo.empty())
    {
        auto [path, depth] = todo.back();
        todo.pop_back();
        if (graph.references.contains(path) || IsEngine(path))
            continue;

        // Textures and base materials are leaves: not read
        const auto lower = Util::Lower(path);
        if (Util::EndsWith(lower, ".xbm") || Util::EndsWith(lower, ".mt"))
        {
            graph.references[path] = {};
            continue;
        }

        std::vector<uint8_t> main;
        std::vector<std::vector<uint8_t>> buffers;
        std::vector<std::string> references;
        std::string error;
        if (!aRead(Naming::PathHash(path), main, buffers))
        {
            graph.errors.push_back(path + ": not found in the vanilla archives");
            graph.references[path] = {};
            continue;
        }
        if (!References(main, buffers, aExists, references, error))
        {
            graph.errors.push_back(path + ": " + error);
            graph.references[path] = {};
            continue;
        }
        std::erase_if(references, [](const std::string& aRef) { return IsEngine(aRef) || !HasFollowedExtension(aRef); });
        graph.references[path] = references;
        if (depth + 1 <= aDepth)
        {
            for (const auto& reference : references)
                todo.emplace_back(reference, depth + 1);
        }
    }
    return graph;
}

std::set<std::string> Chain::Reachable(const Graph& aGraph, const std::string& aRoot)
{
    std::set<std::string> seen;
    std::vector<std::string> todo{aRoot};
    while (!todo.empty())
    {
        auto path = std::move(todo.back());
        todo.pop_back();
        if (!seen.insert(path).second)
            continue;
        if (const auto it = aGraph.references.find(path); it != aGraph.references.end())
            todo.insert(todo.end(), it->second.begin(), it->second.end());
    }
    return seen;
}
