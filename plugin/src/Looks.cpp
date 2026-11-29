#include "Looks.hpp"

#include <map>
#include <memory>
#include <unordered_map>

#include "Cr2wTree.hpp"
#include "Naming.hpp"
#include "RedPackage.hpp"
#include "Util.hpp"

namespace
{
using Cr2wTree::Value;

struct Loaded
{
    bool ok = false;
    std::string error;
    Cr2wTree::File file;
    std::vector<std::vector<uint8_t>> buffers;
};

// An .ent: Entity Appearance name -> (.app path, .app appearance name), and the default appearance
struct Ent
{
    std::string error;
    std::string defaultAppearance;
    std::map<std::string, std::pair<std::string, std::string>> appearances;
};

// An .app: appearance name -> mesh components
struct App
{
    std::string error;
    std::map<std::string, std::vector<Looks::Part>> appearances;
};

// A mesh: mesh appearance name -> textures
struct Mesh
{
    std::string error;
    std::map<std::string, std::set<std::string>> appearances;
};

class Resolver
{
public:
    explicit Resolver(const Chain::Reader& aRead)
        : m_read(aRead)
    {
    }

    Looks::Row Row(const std::string& aEnt, const std::string& aName)
    {
        Looks::Row row;
        row.ent = aEnt;
        row.name = aName;
        const auto& ent = GetEnt(aEnt);
        if (!ent.error.empty())
            return row.error = ent.error, row;
        const auto name = aName == "default" ? ent.defaultAppearance : aName;
        const auto it = ent.appearances.find(name);
        if (it == ent.appearances.end())
            return row.error = aEnt + ": no appearance " + name, row;
        row.app = it->second.first;
        row.appAppearance = it->second.second;
        const auto& app = GetApp(row.app);
        if (!app.error.empty())
            return row.error = app.error, row;
        const auto parts = app.appearances.find(row.appAppearance);
        if (parts == app.appearances.end())
            return row.error = row.app + ": no appearance " + row.appAppearance, row;
        row.parts = parts->second;
        for (auto& part : row.parts)
        {
            const auto& mesh = GetMesh(part.mesh);
            if (!mesh.error.empty())
                return row.error = mesh.error, row;
            const auto textures = mesh.appearances.find(part.meshAppearance);
            if (textures == mesh.appearances.end())
            {
                std::string names;
                for (const auto& [name, unused] : mesh.appearances)
                    names += (names.empty() ? "" : ", ") + name;
                return row.error = part.mesh + ": no mesh appearance " + part.meshAppearance + " (has " + names + ")", row;
            }
            part.textures = textures->second;
            row.textures.insert(textures->second.begin(), textures->second.end());
        }
        return row;
    }

private:
    Loaded Load(const std::string& aPath)
    {
        Loaded loaded;
        std::vector<uint8_t> main;
        if (!m_read(Naming::PathHash(aPath), main, loaded.buffers))
            return loaded.error = aPath + ": not found in the vanilla archives", loaded;
        std::string error;
        if (!Cr2wTree::Read(main, loaded.file, error))
            return loaded.error = aPath + ": " + error, loaded;
        if (loaded.file.exports.empty())
            return loaded.error = aPath + ": no objects", loaded;
        loaded.ok = true;
        return loaded;
    }

    const Value* Export(const Loaded& aLoaded, const Value& aHandle)
    {
        if (aHandle.kind != Value::Kind::Handle || aHandle.index < 0 ||
            static_cast<size_t>(aHandle.index) >= aLoaded.file.exports.size())
            return nullptr;
        return &aLoaded.file.exports[aHandle.index];
    }

    static std::string Text(const Value* aValue)
    {
        return aValue ? aValue->text : std::string();
    }

    // Every texture path referenced anywhere in a value
    static void CollectTextures(const Value& aValue, std::set<std::string>& aOut)
    {
        if (aValue.kind == Value::Kind::Ref && Util::EndsWith(Util::Lower(aValue.text), ".xbm"))
            aOut.insert(aValue.text);
        for (const auto& item : aValue.items)
            CollectTextures(item, aOut);
        for (const auto& [name, field] : aValue.fields)
            CollectTextures(field, aOut);
    }

    const Ent& GetEnt(const std::string& aPath)
    {
        if (const auto it = m_ents.find(aPath); it != m_ents.end())
            return it->second;
        auto& ent = m_ents[aPath];
        const auto loaded = Load(aPath);
        if (!loaded.ok)
            return ent.error = loaded.error, ent;
        const auto& root = loaded.file.exports[0];
        ent.defaultAppearance = Text(root.Field("defaultAppearance"));
        const auto* appearances = root.Field("appearances");
        if (!appearances || appearances->kind != Value::Kind::Array)
            return ent.error = aPath + ": no appearances", ent;
        for (const auto& item : appearances->items)
        {
            ent.appearances[Text(item.Field("name"))] = {Text(item.Field("appearanceResource")),
                                                         Text(item.Field("appearanceName"))};
        }
        return ent;
    }

    const App& GetApp(const std::string& aPath)
    {
        if (const auto it = m_apps.find(aPath); it != m_apps.end())
            return it->second;
        auto& app = m_apps[aPath];
        const auto loaded = Load(aPath);
        if (!loaded.ok)
            return app.error = loaded.error, app;
        // The components refer to meshes by path hash; the paths are in the import table
        std::unordered_map<uint64_t, std::string> pathOf;
        for (const auto& path : loaded.file.imports)
            pathOf.emplace(Naming::PathHash(path), path);
        const auto* appearances = loaded.file.exports[0].Field("appearances");
        if (!appearances || appearances->kind != Value::Kind::Array)
            return app.error = aPath + ": no appearances", app;
        for (const auto& handle : appearances->items)
        {
            const auto* definition = Export(loaded, handle);
            if (!definition)
                return app.error = aPath + ": an appearance handle points nowhere", app;
            const auto name = Text(definition->Field("name"));
            auto& parts = app.appearances[name];
            const auto* compiled = definition->Field("compiledData");
            if (!compiled || compiled->index < 0)
                continue; // an appearance without components
            if (static_cast<size_t>(compiled->index) >= loaded.buffers.size())
                return app.error = aPath + ": " + name + ": compiledData buffer is missing", app;
            RedPackage::Package package;
            std::string error;
            if (!RedPackage::Read(loaded.buffers[compiled->index], package, error))
                return app.error = aPath + ": " + name + ": " + error, app;
            for (const auto& chunk : package.chunks)
            {
                const auto mesh = chunk.fields.find("mesh");
                if (mesh == chunk.fields.end() || !mesh->second.decoded || mesh->second.hash == 0)
                    continue;
                const auto path = pathOf.find(mesh->second.hash);
                if (path == pathOf.end())
                    return app.error = aPath + ": " + name + ": a mesh is not in the import table", app;
                const auto meshAppearance = chunk.fields.find("meshAppearance");
                const auto component = chunk.fields.find("name");
                parts.push_back({component != chunk.fields.end() ? component->second.text : std::string(), path->second,
                                 meshAppearance != chunk.fields.end() ? meshAppearance->second.text : "default"});
            }
        }
        return app;
    }

    const Mesh& GetMesh(const std::string& aPath)
    {
        if (const auto it = m_meshes.find(aPath); it != m_meshes.end())
            return it->second;
        auto& mesh = m_meshes[aPath];
        const auto loaded = Load(aPath);
        if (!loaded.ok)
            return mesh.error = loaded.error, mesh;
        const auto& root = loaded.file.exports[0];

        // Textures of each local material: the materials are CR2W files one after another in a buffer
        std::vector<std::set<std::string>> local;
        if (const auto* buffer = root.Field("localMaterialBuffer"))
        {
            const auto* raw = buffer->Field("rawData");
            if (raw && raw->index >= 0)
            {
                if (static_cast<size_t>(raw->index) >= loaded.buffers.size())
                    return mesh.error = aPath + ": the material buffer is missing", mesh;
                const auto& data = loaded.buffers[raw->index];
                for (size_t pos = 0; pos < data.size();)
                {
                    const auto size = Cr2wTree::FileSize(data, pos);
                    if (size == 0)
                        return mesh.error = aPath + ": unexpected data in the material buffer", mesh;
                    const std::vector<uint8_t> material(data.begin() + pos, data.begin() + pos + size);
                    Cr2wTree::File file;
                    std::string error;
                    if (!Cr2wTree::ReadTables(material, file, error))
                        return mesh.error = aPath + ": a material: " + error, mesh;
                    std::set<std::string> textures;
                    for (const auto& path : file.imports)
                    {
                        if (Util::EndsWith(Util::Lower(path), ".xbm"))
                            textures.insert(path);
                    }
                    local.push_back(std::move(textures));
                    pos += size;
                }
            }
        }
        // Or the local materials are objects in the mesh file itself
        if (local.empty())
        {
            if (const auto* instances = root.Field("preloadLocalMaterialInstances");
                instances && instances->kind == Value::Kind::Array)
            {
                for (const auto& handle : instances->items)
                {
                    std::set<std::string> textures;
                    if (const auto* instance = Export(loaded, handle))
                        CollectTextures(*instance, textures);
                    local.push_back(std::move(textures));
                }
            }
        }
        std::vector<std::string> external;
        if (const auto* materials = root.Field("externalMaterials"); materials && materials->kind == Value::Kind::Array)
        {
            for (const auto& item : materials->items)
                external.push_back(item.text);
        }

        // Material name -> textures
        std::map<std::string, std::set<std::string>> byName;
        if (const auto* entries = root.Field("materialEntries"); entries && entries->kind == Value::Kind::Array)
        {
            for (const auto& entry : entries->items)
            {
                const auto* index = entry.Field("index");
                const auto* isLocal = entry.Field("isLocalInstance");
                const auto i = index ? static_cast<size_t>(index->number) : 0;
                auto& textures = byName[Text(entry.Field("name"))];
                if (isLocal && isLocal->number != 0)
                {
                    if (i < local.size())
                        textures.insert(local[i].begin(), local[i].end());
                }
                else if (i < external.size())
                {
                    textures.insert(external[i]); // an external material: its own path (not followed here)
                }
            }
        }

        const auto* appearances = root.Field("appearances");
        if (!appearances || appearances->kind != Value::Kind::Array)
            return mesh.error = aPath + ": no appearances", mesh;
        for (const auto& handle : appearances->items)
        {
            const auto* appearance = Export(loaded, handle);
            if (!appearance)
                return mesh.error = aPath + ": an appearance handle points nowhere", mesh;
            // A name that is the default value ("default") is not written
            const auto* name = appearance->Field("name");
            auto& textures = mesh.appearances[name ? name->text : "default"];
            if (const auto* chunkMaterials = appearance->Field("chunkMaterials");
                chunkMaterials && chunkMaterials->kind == Value::Kind::Array)
            {
                for (const auto& material : chunkMaterials->items)
                {
                    const auto it = byName.find(material.text);
                    if (it != byName.end())
                        textures.insert(it->second.begin(), it->second.end());
                }
            }
        }
        return mesh;
    }

    const Chain::Reader& m_read;
    std::map<std::string, Ent> m_ents;
    std::map<std::string, App> m_apps;
    std::map<std::string, Mesh> m_meshes;
};
} // namespace

std::vector<Looks::Row> Looks::Resolve(const std::vector<std::pair<std::string, std::string>>& aRows,
                                       const Chain::Reader& aRead)
{
    Resolver resolver(aRead);
    std::vector<Row> rows;
    for (const auto& [ent, name] : aRows)
        rows.push_back(resolver.Row(ent, name));
    return rows;
}

Chain::Graph Looks::ToGraph(const std::vector<Row>& aRows)
{
    std::map<std::string, std::set<std::string>> references;
    for (const auto& row : aRows)
    {
        if (!row.error.empty())
            continue;
        references[row.ent].insert(row.app);
        for (const auto& part : row.parts)
        {
            references[row.app].insert(part.mesh);
            references[part.mesh].insert(part.textures.begin(), part.textures.end());
            for (const auto& texture : part.textures)
                references[texture];
        }
    }
    Chain::Graph graph;
    for (const auto& [path, children] : references)
        graph.references[path] = {children.begin(), children.end()};
    return graph;
}
