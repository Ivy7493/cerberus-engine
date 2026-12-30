#pragma once

#include "eng/render/Renderer2D.h"
#include "eng/render3d/Camera3D.h"
#include "eng/render3d/Mesh3D.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace eng {

using MeshId = uint32_t;  // 0 = none

// How the lit scene is turned into a picture. Every look runs the same
// passes; these are only numbers, so a game can blend, tweak or offer them.
struct Style3D {
    // Rows of "pixels" the scene is drawn at (each a whole number of screen
    // pixels, so the real count is the nearest that fits). 0 = full resolution.
    int pixelRows = 0;
    int lightBands = 0;         // direct light falls in this many flat steps (0 = smooth)
    float bandSoftness = 0.0f;  // 0 = hard edges between the bands, 1 = smooth again
    float bandDither = 0.0f;    // breaks the bands' edges up in a checker pattern (0..1)
    float outline = 0.0f;       // darkens silhouettes (0..1)
    float crease = 0.0f;        // brightens edges within an object (0..1)
    int colorLevels = 0;        // per channel, ordered-dithered (0 = all of them)
    float saturation = 1.0f;

    // Colour grading, on the finished picture (as it's seen, before the palette).
    glm::vec3 tint{1.0f};  // multiplies everything
    float contrast = 1.0f;  // above 1: lights lighter, darks darker, about a dark grey
    glm::vec3 lift{0.0f};  // what black becomes: colours the shadows, and keeps them from going dead

    // Bloom: light spilling off whatever is brighter than the threshold.
    float bloom = 0.0f;           // how much (0 = off; 1 is plenty)
    float bloomThreshold = 1.0f;  // linear light: 1 = the brightest a white surface is in full light
    float bloomSpread = 0.7f;     // 0 = close about it, 1 = as much far off as near
    float glowBoost = 1.0f;       // while there's bloom, strong DrawParams3D::emissive is this many times brighter, to pass the threshold

    // Ambient occlusion: corners, and the ground at the foot of things, get
    // less ambient light. The sun, lamps and what glows aren't dimmed.
    float occlusion = 0.0f;        // how much (0 = off, 1 = no ambient light left in the deepest corners)
    float occlusionRadius = 0.7f;  // how far something shuts in what's beside it, world units

    static Style3D smooth() { return {}; }
    static Style3D cel() {
        Style3D s;
        s.lightBands = 3;
        s.bandSoftness = 0.06f;
        s.outline = 0.85f;
        s.crease = 0.12f;
        s.saturation = 1.1f;
        return s;
    }
    static Style3D pixelArt() {
        Style3D s;
        s.pixelRows = 360;
        s.lightBands = 4;
        s.bandDither = 0.35f;
        s.outline = 0.7f;
        s.crease = 0.3f;
        s.colorLevels = 24;
        s.saturation = 1.1f;
        return s;
    }
};

// Everything that lights a scene as a whole. Colors are sRGB.
struct Environment3D {
    glm::vec3 sunDirection{0.4f, 0.8f, 0.3f};  // toward the light; needn't be unit
    glm::vec3 sunColor{1.0f, 0.95f, 0.85f};
    float sunIntensity = 1.0f;
    glm::vec3 ambientSky{0.32f, 0.36f, 0.46f};     // on faces looking up
    glm::vec3 ambientGround{0.18f, 0.15f, 0.16f};  // and down
    glm::vec3 background{0.03f, 0.03f, 0.05f};
    // Geometry sinks into the background color below `fogTop`, fully gone
    // `fogDepth` further down (chasms, the foot of cliffs). 0 = no fog.
    float fogTop = 0.0f;
    float fogDepth = 0.0f;
    // And into it with distance from the eye, for cameras that see far:
    // from `farFogStart`, fully gone at `farFogEnd`. 0 = off.
    float farFogStart = 0.0f;
    float farFogEnd = 0.0f;
    // What stands between the eye and this spot dissolves, this wide around it. 0 = off.
    glm::vec3 clearTo{0.0f};
    float clearRadius = 0.0f;
    // Light along the edges of what's drawn with DrawParams3D::rim, to stand it
    // out from what's behind. In flat steps when the style's light is banded. 0 = off.
    glm::vec3 rimColor{1.0f};
    float rimIntensity = 0.0f;
    float rimWidth = 0.4f;  // how far in from the edge it reaches (0..1: only where a surface turns away .. all of it)
    // The sun's shadow map covers this far around the camera's target.
    float shadowRadius = 24.0f;
    float shadowStrength = 1.0f;  // 0 = no shadows
};

struct PointLight3D {
    glm::vec3 pos{0.0f};
    float radius = 5.0f;  // reaches zero here
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
};

struct DrawParams3D {
    TextureId texture = Renderer2D::kWhite;
    glm::vec4 tint{1.0f};  // alpha < 1 fades by dithering, so nothing needs sorting
    glm::vec3 emissive{0.0f};  // added after lighting
    float outline = 1.0f;      // scales the style's outlines and creases on this object
    bool castShadow = true;
    float rim = 0.0f;  // how much of the environment's rim light it catches (characters: 1)
    float glow = 1.0f;  // how much of the style's glowBoost it gets (a bright sky: 0)
};

// The 3D scene: lit, shadowed, instanced meshes, drawn into an offscreen
// target, styled (pixel art, cel, plain) and laid into Renderer2D's frame as
// one picture. HUD, text and 2D world drawing go on top as usual.
//
//   if (!r2d.beginFrame()) continue;
//   r3d.begin(camera, environment, style);     // points r2d's world at the scene, and lays the
//                                              // scene's picture into the 2D stream: 2D drawn
//                                              // from here on is over it
//   r3d.draw(mesh, transform, {...});  r3d.addLight({...});
//   r2d.beginScene(lit) ... r2d.endScene();    // 2D drawing *inside* the scene
//   r3d.end();
//   r2d.draw...(world or screen)               // over the scene
//   r2d.endFrame();
//
// Conventions (axes, units, winding) are Camera3D.h's. One per Renderer2D.
class Renderer3D final : public FramePass {
public:
    static constexpr int kMaxLights = 64;           // per frame; the ones nearest the target win
    static constexpr uint32_t kMaxInstances = 16384;  // per frame; more are dropped and counted

    explicit Renderer3D(Renderer2D& renderer2D);
    ~Renderer3D() override;
    Renderer3D(const Renderer3D&) = delete;
    Renderer3D& operator=(const Renderer3D&) = delete;

    // Uploads once; keep the id. Destroying is safe at any time (the GPU copy
    // goes when no frame uses it), so terrain can be rebuilt mid-game.
    MeshId createMesh(const MeshData& data);
    void destroyMesh(MeshId id);

    void begin(const Camera3D& camera, const Environment3D& environment, const Style3D& style);
    void draw(MeshId mesh, const glm::mat4& transform, const DrawParams3D& params = {});
    void addLight(const PointLight3D& light);
    void end();

    struct Stats {
        uint32_t instances = 0, drawCalls = 0, triangles = 0, lights = 0, droppedInstances = 0;
        glm::ivec2 resolution{0};  // the scene target's
    };
    const Stats& lastStats() const { return m_stats; }

    void record(VkCommandBuffer cmd, uint32_t frame) override;  // called by Renderer2D

private:
    struct Mesh {
        VkBuffer buffer = VK_NULL_HANDLE;  // vertices, then indices
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize indexOffset = 0;
        uint32_t indexCount = 0;
    };
    struct Retired {
        Mesh mesh;
        int framesLeft;
    };
    struct Instance {
        glm::mat4 transform;
        glm::vec4 tint;
        glm::vec4 emissive;  // a = outline
        float rim;
    };
    struct Item {
        MeshId mesh;
        TextureId texture;
        bool castShadow;
        Instance instance;
    };
    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    struct Frame {
        VkBuffer uniforms = VK_NULL_HANDLE, instances = VK_NULL_HANDLE;
        VkDeviceMemory uniformMemory = VK_NULL_HANDLE, instanceMemory = VK_NULL_HANDLE;
        void* uniformMapped = nullptr;
        void* instanceMapped = nullptr;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };

    void createPasses();
    void createLayouts();
    void createPipelines();
    void createShadowMap();
    void createFrames();
    void createTargets(uint32_t width, uint32_t height);
    void destroyTargets();
    void destroyTarget(Target& t);
    void destroyBuffers(Mesh& m);
    void recordScene2D(VkCommandBuffer cmd, uint32_t frame);
    void recordBloom(VkCommandBuffer cmd);
    void collectRetired(bool all);

    Renderer2D& m_r2d;
    VulkanContext& m_context;

    VkRenderPass m_shadowPass = VK_NULL_HANDLE, m_scenePass = VK_NULL_HANDLE, m_stylePass = VK_NULL_HANDLE;
    VkRenderPass m_occlusionPass = VK_NULL_HANDLE;
    VkRenderPass m_bloomPass = VK_NULL_HANDLE, m_bloomAddPass = VK_NULL_HANDLE;  // (the second keeps what's there)
    VkDescriptorSetLayout m_frameLayout = VK_NULL_HANDLE, m_styleLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_sceneLayout = VK_NULL_HANDLE, m_stylePipelineLayout = VK_NULL_HANDLE, m_bloomLayout = VK_NULL_HANDLE;
    VkPipeline m_meshPipeline = VK_NULL_HANDLE, m_shadowPipeline = VK_NULL_HANDLE, m_stylePipeline = VK_NULL_HANDLE;
    VkPipeline m_occlusionPipeline = VK_NULL_HANDLE;
    VkPipeline m_bloomPipeline = VK_NULL_HANDLE, m_bloomAddPipeline = VK_NULL_HANDLE;
    std::array<VkPipeline, 3> m_scene2DPipelines{};  // by BlendMode
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkSampler m_nearest = VK_NULL_HANDLE, m_linear = VK_NULL_HANDLE, m_shadowSampler = VK_NULL_HANDLE;

    Target m_shadow;
    VkFramebuffer m_shadowFramebuffer = VK_NULL_HANDLE;
    Target m_color, m_normal, m_depth, m_styled;
    Target m_occlusion;  // made the first time it's on, like bloom's
    VkFramebuffer m_occlusionFramebuffer = VK_NULL_HANDLE;
    VkExtent2D m_occlusionExtent{0, 0};
    int m_occlusionScale = 1;  // scene pixels to one of its
    bool m_wantOcclusion = false;
    VkFramebuffer m_sceneFramebuffer = VK_NULL_HANDLE, m_styleFramebuffer = VK_NULL_HANDLE;
    VkDescriptorSet m_styleSet = VK_NULL_HANDLE;
    // Bloom's targets, each half the one before; made the first time it's on.
    static constexpr int kMaxBloomLevels = 6;
    struct BloomLevel {
        Target target;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;  // to read it with
        VkExtent2D extent{0, 0};
    };
    std::array<BloomLevel, kMaxBloomLevels> m_bloom{};
    bool m_wantBloom = false;
    int m_bloomLevels = 0;                       // in use (0 = not made)
    VkDescriptorSet m_bloomSource = VK_NULL_HANDLE;  // the scene's colour
    TextureId m_output = 0;  // m_styled's slot in Renderer2D
    VkExtent2D m_extent{0, 0};

    std::array<Frame, Renderer2D::kFramesInFlight> m_frames{};
    std::vector<Mesh> m_meshes;  // [0] unused
    std::vector<MeshId> m_freeMeshes;
    std::vector<Retired> m_retired;

    // This frame.
    bool m_active = false;
    Camera3D m_camera;      // as given
    Camera3D m_drawCamera;  // moved onto the pixel grid
    glm::vec2 m_viewport{1.0f};  // what m_drawCamera covers, in screen pixels
    Environment3D m_environment;
    Style3D m_style;
    int m_pixel = 1;  // screen pixels per scene pixel
    glm::vec2 m_ditherOrigin{0.0f};
    std::vector<Item> m_items;
    std::vector<PointLight3D> m_lights;
    uint32_t m_dropped = 0;
    Stats m_stats;
};

}  // namespace eng
