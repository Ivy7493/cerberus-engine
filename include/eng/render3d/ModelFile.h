#pragma once

// Model files: binary glTF 2.0 (.glb), what Blender and nearly everything else
// exports. One file is one MeshData: every mesh in it, where its node puts it,
// in the engine's axes (glTF's: +Y up, facing +Z, metres).
//
// Colours are the material's base colour times the vertex colours times the
// base colour texture *as it is at each corner*: right for flat colours and
// palette textures, which is what the styles here are for; a painted texture
// loses its detail. Bones, animation, lights and the rest are left out.

#include "eng/render3d/Mesh3D.h"

#include <filesystem>
#include <string>

namespace eng {

// False (and why, and `out` as it was) if it can't be read, or has no triangles in it.
bool loadModel(const std::filesystem::path& file, MeshData& out, std::string& why);

// With its colours on the corners, as one mesh called `name`.
bool saveModel(const std::filesystem::path& file, const MeshData& mesh, const std::string& name, std::string& why);

}  // namespace eng
