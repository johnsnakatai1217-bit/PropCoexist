#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Chain.hpp"

// What an entity appearance shows: from an IRF row (an .ent and an Entity Appearance name) to the textures of the
// meshes it uses: .ent appearance -> .app appearance -> mesh components (mesh, mesh appearance) -> materials -> textures
namespace Looks
{
struct Part
{
    std::string component;      // the component's name in the .app appearance
    std::string mesh;           // the mesh path
    std::string meshAppearance; // the mesh appearance the component uses
    std::set<std::string> textures; // the textures that mesh appearance uses
};

struct Row
{
    std::string ent;  // the .ent path, as written in the category
    std::string name; // the Entity Appearance name, as written in the category ("default" is the .ent's default)
    std::string app;            // the .app path
    std::string appAppearance;  // the appearance name in the .app
    std::vector<Part> parts;    // the components with a mesh
    std::set<std::string> textures; // the textures the parts' mesh appearances use (lowercase not applied)
    std::string error;          // why the row could not be followed (empty if it could)
};

// aRows: (ent, name) pairs. aRead reads vanilla files by path hash (decompressed CR2W data and buffers)
std::vector<Row> Resolve(const std::vector<std::pair<std::string, std::string>>& aRows, const Chain::Reader& aRead);

// The references between the rows' files as a chain graph: .ent -> .app -> part meshes -> their textures.
// Rows with an error are left out
Chain::Graph ToGraph(const std::vector<Row>& aRows);
} // namespace Looks
