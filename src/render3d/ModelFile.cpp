#include "eng/render3d/ModelFile.h"

#include <glm/gtc/type_ptr.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace eng {
namespace {

// glTF's colours are linear; ours are sRGB.
float toSrgb(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}
float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
uint8_t byteOf(float v) { return uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

struct Picture {
    int w = 0, h = 0;
    std::unique_ptr<stbi_uc, void (*)(void*)> px{nullptr, stbi_image_free};
    glm::vec4 at(glm::vec2 uv) const {  // linear
        const int x = std::clamp(int((uv.x - std::floor(uv.x)) * float(w)), 0, w - 1), y = std::clamp(int((uv.y - std::floor(uv.y)) * float(h)), 0, h - 1);
        const stbi_uc* p = px.get() + (size_t(y) * size_t(w) + size_t(x)) * 4;
        return {toLinear(p[0] / 255.0f), toLinear(p[1] / 255.0f), toLinear(p[2] / 255.0f), p[3] / 255.0f};
    }
};

template <typename T> void put(std::string& out, T v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); }

}  // namespace

bool loadModel(const std::filesystem::path& file, MeshData& out, std::string& why) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return why = "it can't be opened", false;
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});

    cgltf_options options{};
    cgltf_data* raw = nullptr;
    if (bytes.size() < 12 || bytes.compare(0, 4, "glTF") != 0) return why = "it isn't a .glb (export as glTF Binary)", false;
    if (cgltf_parse(&options, bytes.data(), bytes.size(), &raw) != cgltf_result_success) return why = "it isn't a .glb that can be read", false;
    const std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> data(raw, cgltf_free);
    for (size_t i = 0; i < data->extensions_required_count; ++i)
        if (const std::string e = data->extensions_required[i]; e != "KHR_materials_unlit" && e != "KHR_mesh_quantization") return why = "it needs " + e + ": export it without compression", false;
    // (Only what's inside the file: a .glb that points at others would load here and not on someone else's machine.)
    for (size_t i = 0; i < data->buffers_count; ++i)
        if (data->buffers[i].uri && std::strncmp(data->buffers[i].uri, "data:", 5) != 0) return why = "part of it is in another file", false;
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success || cgltf_validate(data.get()) != cgltf_result_success) return why = "it's damaged", false;
    for (size_t i = 0; i < data->accessors_count; ++i) {  // (the format says they're aligned; cgltf takes it at its word)
        const cgltf_accessor& a = data->accessors[i];
        const size_t unit = cgltf_component_size(a.component_type);
        if (a.is_sparse) return why = "it has sparse data: export it without shape keys", false;
        if (!unit || (a.offset + (a.buffer_view ? a.buffer_view->offset : 0)) % unit || a.stride % unit) return why = "it's damaged", false;
    }

    std::map<const cgltf_image*, Picture> pictures;
    MeshData made;
    for (size_t n = 0; n < data->nodes_count; ++n) {
        const cgltf_node& node = data->nodes[n];
        if (!node.mesh) continue;
        glm::mat4 where;
        cgltf_node_transform_world(&node, glm::value_ptr(where));
        const glm::mat3 linear(where);
        const bool mirrored = glm::determinant(linear) < 0.0f;
        if (std::fabs(glm::determinant(linear)) < 1e-12f) continue;  // (squashed flat: nothing to see)
        const glm::mat3 normals = glm::transpose(glm::inverse(linear));
        for (size_t m = 0; m < node.mesh->primitives_count; ++m) {
            const cgltf_primitive& prim = node.mesh->primitives[m];
            if (prim.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor *pos = nullptr, *nor = nullptr, *uv = nullptr, *col = nullptr;
            const cgltf_material* mat = prim.material;
            const cgltf_texture_view* view = mat && mat->has_pbr_metallic_roughness ? &mat->pbr_metallic_roughness.base_color_texture : nullptr;
            for (size_t a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& at = prim.attributes[a];
                if (at.type == cgltf_attribute_type_position) pos = at.data;
                if (at.type == cgltf_attribute_type_normal) nor = at.data;
                if (at.type == cgltf_attribute_type_color && at.index == 0) col = at.data;
                if (at.type == cgltf_attribute_type_texcoord && at.index == (view ? view->texcoord : 0)) uv = at.data;
            }
            if (!pos) continue;
            const glm::vec4 base = mat && mat->has_pbr_metallic_roughness ? glm::make_vec4(mat->pbr_metallic_roughness.base_color_factor) : glm::vec4(1.0f);
            const Picture* picture = nullptr;
            if (view && view->texture && view->texture->image) {
                const cgltf_image* image = view->texture->image;
                Picture& p = pictures[image];
                if (!p.px) {
                    if (!image->buffer_view) return why = "a texture is in another file", false;
                    int channels = 0;
                    p.px.reset(stbi_load_from_memory(cgltf_buffer_view_data(image->buffer_view), int(image->buffer_view->size), &p.w, &p.h, &channels, 4));
                    if (!p.px) return why = "a texture in it can't be read (use PNG or JPEG)", false;
                }
                picture = &p;
            }
            auto corner = [&](size_t i) {
                Vertex3D v;
                glm::vec3 p(0.0f), nn(0.0f);
                glm::vec4 c(1.0f);
                cgltf_accessor_read_float(pos, i, glm::value_ptr(p), 3);
                if (nor) cgltf_accessor_read_float(nor, i, glm::value_ptr(nn), 3);
                if (uv) cgltf_accessor_read_float(uv, i, glm::value_ptr(v.uv), 2);
                if (col) cgltf_accessor_read_float(col, i, glm::value_ptr(c), cgltf_num_components(col->type));
                c *= base;
                if (picture) c *= picture->at(v.uv);
                v.pos = glm::vec3(where * glm::vec4(p, 1.0f));
                if (const glm::vec3 t = normals * nn; glm::length(t) > 1e-9f) v.normal = glm::normalize(t);
                v.color = {byteOf(toSrgb(c.x)), byteOf(toSrgb(c.y)), byteOf(toSrgb(c.z)), byteOf(mat && mat->alpha_mode == cgltf_alpha_mode_opaque ? 1.0f : c.w)};
                return v;
            };
            const size_t count = prim.indices ? prim.indices->count : pos->count;
            auto index = [&](size_t i) { return prim.indices ? cgltf_accessor_read_index(prim.indices, i) : i; };
            const uint32_t first = uint32_t(made.vertices.size());
            if (nor)
                for (size_t i = 0; i < pos->count; ++i) made.vertices.push_back(corner(i));
            for (size_t i = 0; i + 2 < count; i += 3) {
                size_t t[3] = {index(i), index(i + 1), index(i + 2)};
                if (std::max({t[0], t[1], t[2]}) >= pos->count) return why = "it's damaged", false;
                if (mirrored) std::swap(t[1], t[2]);
                if (nor) {
                    for (size_t k : t) made.indices.push_back(first + uint32_t(k));
                    continue;
                }
                Vertex3D v[3] = {corner(t[0]), corner(t[1]), corner(t[2])};  // no normals: flat
                const glm::vec3 up = glm::cross(v[1].pos - v[0].pos, v[2].pos - v[0].pos);
                for (Vertex3D& c : v) {
                    if (glm::length(up) > 1e-12f) c.normal = glm::normalize(up);
                    made.indices.push_back(uint32_t(made.vertices.size())), made.vertices.push_back(c);
                }
            }
        }
    }
    for (const Vertex3D& v : made.vertices)
        if (!std::isfinite(v.pos.x + v.pos.y + v.pos.z)) return why = "it's damaged", false;
    if (made.empty()) return why = "there are no triangles in it", false;
    out = std::move(made);
    return true;
}

bool saveModel(const std::filesystem::path& file, const MeshData& mesh, const std::string& name, std::string& why) {
    if (mesh.empty()) return why = "there are no triangles in it", false;
    const size_t count = mesh.vertices.size();
    glm::vec3 lo(mesh.vertices[0].pos), hi(lo);
    std::string bin;
    for (const auto& v : mesh.vertices) lo = glm::min(lo, v.pos), hi = glm::max(hi, v.pos), put(bin, v.pos.x), put(bin, v.pos.y), put(bin, v.pos.z);
    for (const auto& v : mesh.vertices) {
        const glm::vec3 n = glm::length(v.normal) > 1e-9f ? glm::normalize(v.normal) : glm::vec3(0, 1, 0);
        put(bin, n.x), put(bin, n.y), put(bin, n.z);
    }
    for (const auto& v : mesh.vertices) put(bin, v.uv.x), put(bin, v.uv.y);
    for (const auto& v : mesh.vertices) {
        for (int c = 0; c < 3; ++c) put(bin, uint16_t(std::lround(toLinear(float(v.color[c]) / 255.0f) * 65535.0f)));
        put(bin, uint16_t(v.color[3] * 257));
    }
    for (uint32_t i : mesh.indices) put(bin, i);

    std::string called;
    for (char c : name)
        if (static_cast<unsigned char>(c) >= 32 && c != '"' && c != '\\') called += c;
    auto num = [](float v) { char s[32]; std::snprintf(s, sizeof s, "%.9g", double(v)); return std::string(s); };
    auto vec = [&](glm::vec3 v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; };
    std::string json = R"({"asset":{"version":"2.0","generator":"eng"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"name":")" + called + R"("}],"materials":[{"name":"colours","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":1}}],"meshes":[{"name":")" + called +
                       R"(","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2,"COLOR_0":3},"indices":4,"material":0}]}],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}],\"bufferViews\":[";
    const size_t sizes[] = {count * 12, count * 12, count * 8, count * 8, mesh.indices.size() * 4};
    size_t at = 0;
    for (int i = 0; i < 5; ++i) json += std::string(i ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(at) + ",\"byteLength\":" + std::to_string(sizes[i]) + ",\"target\":" + (i == 4 ? "34963}" : "34962}"), at += sizes[i];
    const std::string n = std::to_string(count);
    json += R"(],"accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":)" + n + ",\"min\":" + vec(lo) + ",\"max\":" + vec(hi) + R"(},{"bufferView":1,"componentType":5126,"type":"VEC3","count":)" + n +
            R"(},{"bufferView":2,"componentType":5126,"type":"VEC2","count":)" + n + R"(},{"bufferView":3,"componentType":5123,"normalized":true,"type":"VEC4","count":)" + n + R"(},{"bufferView":4,"componentType":5125,"type":"SCALAR","count":)" + std::to_string(mesh.indices.size()) + "}]}";
    while (json.size() % 4) json += ' ';
    std::string all = "glTF";
    put(all, uint32_t(2)), put(all, uint32_t(12 + 8 + json.size() + 8 + bin.size()));
    put(all, uint32_t(json.size())), all += "JSON", all += json;
    put(all, uint32_t(bin.size())), all.append("BIN\0", 4), all += bin;
    std::error_code ignored;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ignored);
    std::ofstream to(file, std::ios::binary);
    to.write(all.data(), std::streamsize(all.size()));
    to.close();
    return to ? true : (why = "it can't be written", false);
}

}  // namespace eng
