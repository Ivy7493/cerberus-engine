// eng::loadModel and saveModel: a model Blender made (where things end up, which way they face, materials, a palette
// texture, a mirrored part), a round trip, and damaged files refused. `zig build test`; argument: tests/models.
#include "eng/render3d/ModelFile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

static bool near(glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-3f; }

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::filesystem::path dir = argv[1], tmp = std::filesystem::temp_directory_path() / "eng_model_test";
    std::filesystem::create_directories(tmp);
    eng::MeshData m;
    std::string why;
    CHECK(eng::loadModel(dir / "blender.glb", m, why));
    if (!why.empty()) std::fprintf(stderr, "%s\n", why.c_str());
    CHECK(m.indices.size() == (12 + 12 + 2) * 3);
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (const auto& v : m.vertices) lo = glm::min(lo, v.pos), hi = glm::max(hi, v.pos);
    CHECK(near(lo, {-0.5f, 0.0f, -0.5f}) && near(hi, {0.5f, 2.5f, 0.7f}));  // standing on the ground, its nose along +Z
    int red = 0, grey = 0, green = 0;
    for (const auto& v : m.vertices) {
        const glm::ivec3 c(v.color);
        red += c == glm::ivec3(255, 0, 0), green += c == glm::ivec3(0, 255, 0);
        grey += std::abs(c.x - 128) <= 1 && c.x == c.y && c.y == c.z;
        CHECK(v.color.a == 255);
    }
    CHECK(red == 24 && grey == 24 && green == 4);
    // Every triangle faces the way its normals do (the mirrored nose too).
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const auto &a = m.vertices[m.indices[i]], &b = m.vertices[m.indices[i + 1]], &c = m.vertices[m.indices[i + 2]];
        CHECK(glm::dot(glm::cross(b.pos - a.pos, c.pos - a.pos), a.normal) > 0.0f);
    }

    eng::MeshData made, back;
    made.addSphere(glm::mat4(1.0f), 1.3f, 2, {0.2f, 0.47f, 0.9f, 0.5f}, true, 0.2f, 7);
    made.addBox(glm::mat4(1.0f), {1, 2, 3}, {0.01f, 1.0f, 0.3f, 1.0f});
    for (size_t i = 0; i < made.vertices.size(); ++i) made.vertices[i].color = glm::u8vec4(i % 256, (i * 7) % 256, (i * 31) % 256, 255);  // every level
    const auto file = tmp / "a" / "round.glb";
    CHECK(eng::saveModel(file, made, "a \"name\"", why) && eng::loadModel(file, back, why));
    CHECK(back.indices == made.indices && back.vertices.size() == made.vertices.size());
    for (size_t i = 0; i < std::min(back.vertices.size(), made.vertices.size()); ++i)
        CHECK(back.vertices[i].pos == made.vertices[i].pos && near(back.vertices[i].normal, made.vertices[i].normal) && back.vertices[i].color == made.vertices[i].color);

    // Cut short or scribbled on: refused or read, never a crash, and `out` left alone when refused.
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    for (int k = 0; k < 400; ++k) {
        std::string bad = bytes;
        if (k < 100) bad.resize(bytes.size() * size_t(k) / 100);
        else bad[(size_t(k) * 7919) % std::min<size_t>(bytes.size(), 1400)] ^= char(1 + k % 200);
        const auto f = tmp / "bad.glb";
        std::ofstream(f, std::ios::binary) << bad;
        eng::MeshData kept;
        why.clear();
        if (!eng::loadModel(f, kept, why)) CHECK(kept.empty() && !why.empty());
        else CHECK(k >= 100);
    }
    CHECK(!eng::loadModel(tmp / "nowhere.glb", back, why) && !eng::saveModel(file, {}, "x", why));
    std::filesystem::remove_all(tmp);
    std::printf(g_failures ? "model tests: %d FAILED\n" : "model tests: all ok\n", g_failures);
    return g_failures != 0;
}
