#pragma once

#include "eng/render/VulkanUtils.h"
#include "eng/render3d/Camera3D.h"

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>


namespace eng {

class Window;
class VulkanContext;
class Swapchain;

using TextureId = uint32_t;
using FontId = uint32_t;
constexpr FontId kNoFont = UINT32_MAX;

// Axis-aligned rectangle by its top-left corner (y-down), for UI shapes.
struct Rect {
    glm::vec2 pos{0.0f};
    glm::vec2 size{0.0f};
};
// Per-corner radii and per-edge widths, as UI layout (Clay) hands them over.
struct CornerRadii {
    float topLeft = 0.0f, topRight = 0.0f, bottomRight = 0.0f, bottomLeft = 0.0f;
};
struct EdgeWidths {
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};
struct FontMetrics {
    float ascent = 0.0f;      // baseline below the line's top
    float descent = 0.0f;     // below the baseline (positive)
    float lineHeight = 0.0f;  // ascent + descent + line gap
};

// Modulate2x: dst × src × 2, so mid-grey (0.5) leaves what's under it as it
// was, darker greys darken and lighter ones brighten (up to double).
enum class BlendMode : uint8_t { Alpha, Additive, Modulate2x };
enum class Space : uint8_t { World, Screen };

// One textured, tinted, optionally rotated quad. `pos` is the quad's center.
struct Sprite {
    TextureId texture = 0;  // 0 = Renderer2D::kWhite
    glm::vec2 pos{0.0f};
    glm::vec2 size{1.0f};
    float rotation = 0.0f;  // radians, clockwise in y-down space
    glm::vec4 uv{0.0f, 0.0f, 1.0f, 1.0f};  // u0, v0, u1, v1 — swap to flip
    glm::vec4 color{1.0f};
    BlendMode blend = BlendMode::Alpha;
    Space space = Space::World;
};

// Work recorded into the frame's command buffer ahead of the 2D passes (the
// 3D renderer; anything else that renders to a texture). `frame` is the frame
// in flight, 0..kFramesInFlight-1: its previous GPU work has finished.
class FramePass {
public:
    virtual ~FramePass() = default;
    virtual void record(VkCommandBuffer cmd, uint32_t frame) = 0;
};

// Immediate-mode 2D sprite renderer (sprites, shapes, text) on one render pass.
//
// Coordinates are y-down in both spaces. Screen space is framebuffer
// pixels; world space is whatever unit the game picks, mapped to the screen
// by setCamera(). Sprites draw in submission order (painter's algorithm) —
// the game sorts by depth itself — and consecutive sprites sharing a
// texture/blend/space collapse into one draw call.
//
// Per frame: beginFrame() → draw*() (and eng::DrawList / eng::ui) → endFrame().
class Renderer2D {
public:
    struct Options {
        std::string appName = "eng";
        bool vsync = false;  // see setVsync
    };

    // Built-in textures, always present.
    static constexpr TextureId kWhite = 0;   // 1x1 white
    static constexpr TextureId kCircle = 1;  // soft-edged white disc
    static constexpr TextureId kGlow = 2;    // radial falloff, for big additive glows (smooth when magnified)

    Renderer2D(Window& window, const Options& options);
    ~Renderer2D();

    Renderer2D(const Renderer2D&) = delete;
    Renderer2D& operator=(const Renderer2D&) = delete;

    // PNG (or anything stb_image reads). Returns kWhite and logs on failure,
    // so a missing art file shows as a white box rather than crashing.
    TextureId loadTexture(const std::string& path);
    // `linear`: bilinear filtering (smooth when scaled or placed between
    // pixels, like text); the default is nearest, for pixel art.
    TextureId createTexture(const uint8_t* rgba, uint32_t width, uint32_t height, bool linear = false);
    glm::ivec2 textureSize(TextureId id) const;

    // Returns false if this frame should be skipped (minimized window /
    // swapchain being recreated) — don't call draw*/endFrame in that case.
    bool beginFrame();
    void endFrame();

    // What the last completed frame (beginFrame … endFrame) cost and held —
    // for the dev overlay (eng/dev/Overlay.h) and logs.
    struct FrameStats {
        uint32_t quads = 0;         // sprites, glyphs, UI shapes... (each triangle is a quad too)
        uint32_t batches = 0;       // draw calls in the main pass (a texture/blend/space/clip change starts one)
        uint32_t lightBatches = 0;  // draw calls in the lightmap pass
        uint32_t droppedQuads = 0;  // past the vertex buffer's capacity: not drawn
        uint32_t quadCapacity = 0;
        float waitMs = 0.0f;    // beginFrame: waiting for this frame slot's previous GPU work and a swapchain image (vsync)
        float submitMs = 0.0f;  // endFrame: upload, record, submit, present
        uint64_t frame = 0;     // completed frames so far (unchanged while minimized: beginFrame returned false)
    };
    const FrameStats& lastFrameStats() const { return m_lastStats; }

    // VSync on: frames wait for the display (FIFO). Off: uncapped — MAILBOX
    // (no tearing) where the driver has it, else IMMEDIATE (may tear). A
    // change rebuilds the swapchain at the next beginFrame(). Cap an
    // uncapped frame rate with eng::FrameLimiter.
    void setVsync(bool on);
    bool vsync() const;
    const char* presentModeName() const;  // what's actually in use: "FIFO (vsync)", "MAILBOX", "IMMEDIATE"

    void setClearColor(const glm::vec4& c) { m_clearColor = c; }

    // World view: `center` lands mid-screen, `pixelsPerUnit` scales world
    // units to framebuffer pixels.
    void setCamera(const glm::vec2& center, float pixelsPerUnit);
    // World view through a 3D camera: Space::World becomes the ground plane of
    // that scene, (x, y) -> (x, 0, y), so 2D world drawing lies on the floor.
    // worldToScreen / screenToWorld follow it. setCamera(vec2, float) goes back.
    void setCamera(const Camera3D& camera);
    bool is3D() const { return m_is3D; }
    const Camera3D& camera3D() const { return m_camera3D; }
    // Until clearUpright(), Space::World draws stand up facing the 3D camera
    // instead of lying on the ground: the 2D point `pivot` sits on the ground
    // at `anchor` (raised by `height`), and the rest of the drawing extends
    // from it on screen exactly as it would in 2D. Ignored in a 2D view.
    void setUpright(const glm::vec2& anchor, const glm::vec2& pivot, float height = 0.0f);
    void clearUpright() { m_upright = false; }
    // Between these, Space::World draws go into the 3D scene (Renderer3D)
    // rather than over it: hidden by what's in front, and given the scene's
    // pixel/outline style. `lit`: shaded by the scene's lights. Needs a
    // Renderer3D drawing this frame.
    void beginScene(bool lit);
    void endScene() { m_inScene = false; }

    glm::vec2 cameraCenter() const { return m_camCenter; }
    float pixelsPerUnit() const { return m_pixelsPerUnit; }
    glm::vec2 worldToScreen(const glm::vec2& world) const;  // (follows setUpright)
    glm::vec2 worldToScreen(const glm::vec3& world) const;  // 3D view only
    glm::vec2 screenToWorld(const glm::vec2& screen) const;
    glm::vec2 screenSize() const;

    void draw(const Sprite& sprite);
    void drawRect(const glm::vec2& center, const glm::vec2& size, const glm::vec4& color,
                  Space space = Space::World);
    void drawCircle(const glm::vec2& center, float radius, const glm::vec4& color,
                    Space space = Space::World, BlendMode blend = BlendMode::Alpha);
    // Soft radial glow (kGlow), additive.
    void drawGlow(const glm::vec2& center, float radius, const glm::vec4& color, Space space = Space::World);
    void drawLine(const glm::vec2& a, const glm::vec2& b, float thickness, const glm::vec4& color,
                  Space space = Space::World, BlendMode blend = BlendMode::Alpha);
    // One textured triangle (`uv` per corner), for fans and arbitrary polygons.
    void drawTriangle(const glm::vec2 (&p)[3], const glm::vec2 (&uv)[3], const glm::vec4& color,
                      TextureId texture = kWhite, Space space = Space::World, BlendMode blend = BlendMode::Alpha);

    // Untextured geometry with a color per corner (gradients, anti-aliasing
    // fringes — what eng::DrawList builds on). A quad is p0..p3 in order
    // around its edge; any convex quad works.
    void drawTriangleColors(const glm::vec2 (&p)[3], const glm::vec4 (&colors)[3], Space space = Space::Screen);
    void drawQuadColors(const glm::vec2 (&p)[4], const glm::vec4 (&colors)[4], Space space = Space::Screen);

    // ── UI shapes (Shapes.cpp) ──
    // Filled rectangle with per-corner radii (clamped to half the shorter
    // side), and a border inset into `r` with per-edge widths following the
    // same corners. Not anti-aliased.
    void drawRoundedRect(const Rect& r, const CornerRadii& radii, const glm::vec4& color,
                         Space space = Space::Screen);
    void drawRoundedBorder(const Rect& r, const CornerRadii& radii, const EdgeWidths& widths,
                           const glm::vec4& color, Space space = Space::Screen);

    // ── Clipping ──
    // Screen-pixel scissor applied to everything drawn until the matching
    // popClip(), in either space. Nested clips intersect.
    void pushClip(const Rect& screenRect);
    void popClip();

    // ── Text (Text.cpp) ──
    // TrueType/OpenType fonts via stb_truetype. Glyphs are rasterized per
    // integer pixel size on first use (Latin-1 plus common punctuation,
    // arrows and math symbols; anything else draws as '?'), 2x horizontally
    // oversampled and bilinear, so spacing stays even at small sizes; screen
    // text sits on whole-pixel rows. loadFont returns kNoFont
    // and logs if the file can't be read; text in kNoFont draws nothing.
    FontId loadFont(const std::string& path);
    // Bake every atlas this font will use up to `upToPixelSize` now (say at
    // startup) instead of on first use mid-game, where each bake is a hitch.
    void prewarmFont(FontId font, float upToPixelSize);
    FontMetrics fontMetrics(FontId font, float pixelSize);
    // Width of the widest line (lines split on '\n') and lines × lineHeight.
    glm::vec2 measureText(FontId font, float pixelSize, std::string_view utf8, float letterSpacing = 0.0f);
    // `topLeft` is the top of the first line. In Space::World, `pixelSize`
    // is in world units and glyphs are rasterized for the current zoom.
    void drawText(FontId font, float pixelSize, const glm::vec2& topLeft, const glm::vec4& color,
                  std::string_view utf8, Space space = Space::Screen, float letterSpacing = 0.0f);

    // ── Lighting ──
    // A screen-covering lightmap (half resolution, linearly filtered),
    // cleared to `ambient` each frame. Between beginLights() and endLights()
    // every draw*() goes into the lightmap instead of the scene — Additive is
    // what lights want. compositeLights() then Modulate2x's the lightmap over
    // everything drawn so far (ambient 0.5 = unchanged); whatever is drawn
    // after it stays unlit. A frame that never composites skips the pass.
    void beginLights(const glm::vec4& ambient);
    void endLights();
    void compositeLights();

    // UI scale (1 = authored at 1080p), for whoever lays out UI (eng::ui,
    // game HUDs) to multiply its sizes by. The renderer itself doesn't use it.
    void setUiScale(float scale) { m_uiScale = scale; }
    float uiScale() const { return m_uiScale; }

    // Writes the next presented frame to `path` as PNG.
    void requestScreenshot(const std::string& path) { m_screenshotPath = path; }

    VulkanContext& context() { return *m_context; }

    // ── For other renderers (Renderer3D) ──
    static constexpr int kFramesInFlight = 2;
    void setFramePass(FramePass* pass) { m_framePass = pass; }
    VkCommandPool commandPool() const { return m_commandPool; }
    VkDescriptorSetLayout textureSetLayout() const { return m_textureSetLayout; }
    // A texture slot for an image someone else owns, in
    // SHADER_READ_ONLY_OPTIMAL whenever the 2D passes run. Pass the slot back
    // to point it at a new image (after a resize, with the device idle).
    TextureId setExternalTexture(TextureId slot, VkImageView view, VkSampler sampler, uint32_t width, uint32_t height);

private:
    friend class Renderer3D;  // records the beginScene() batches inside its own pass
    struct Vertex {
        glm::vec2 pos;
        glm::vec2 uv;
        glm::vec4 color;
    };
    struct Batch {
        TextureId texture;
        BlendMode blend;
        Space space;
        uint32_t clip;  // index into m_clips; 0 = whole target
        uint32_t firstIndex;
        uint32_t indexCount;
        bool lit = false;  // scene batches only
    };
    struct Font;  // src/render/Font.h
    struct FontSize;
    // The rasterization of `font` at `px` pixels (clamped), baked on first use.
    const FontSize* fontAtSize(FontId font, int px);
    struct Texture {
        vkutil::TextureResource res;
        VkDescriptorSet descriptor = VK_NULL_HANDLE;
        uint32_t width = 0, height = 0;
    };
    // One per frame in flight, so a frame never draws into the lightmap the
    // previous one may still be sampling.
    struct Lightmap {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        TextureId texture = 0;  // its m_textures slot (descriptor only; resources live here)
    };
    struct FrameResources {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkFence inFlight = VK_NULL_HANDLE;
        VkBuffer vertexBuffer = VK_NULL_HANDLE;
        VkDeviceMemory vertexMemory = VK_NULL_HANDLE;
        void* vertexMapped = nullptr;
    };

    // What the GPU gets: `pos` in the 3D scene, or (x, 0, y) in 2D views and screen space.
    struct GpuVertex {
        glm::vec3 pos;
        glm::vec2 uv;
        glm::vec4 color;
    };
    static constexpr uint32_t kMaxSprites = 65536;  // lights' shadow fans take a share
    // Room for one more quad; counts it as dropped when there isn't.
    bool quadFits() {
        if (m_vertices.size() + 4 <= kMaxSprites * 4) return true;
        ++m_droppedQuads;
        return false;
    }
    uint32_t m_droppedQuads = 0;
    // kWhite/kCircle/kGlow packed into one texture (createBuiltinTextures):
    // the slot draws use, and each one's rect in it (x, y, w, h in UV).
    TextureId m_builtinAtlas = kWhite;
    glm::vec4 m_builtinUv[3]{};
    float m_waitMs = 0.0f;
    bool m_swapchainDirty = false;  // setVsync changed the present mode
    FrameStats m_lastStats;

    void createRenderPass();
    void createFramebuffers();
    void destroyFramebuffers();
    void createPipelines();
    VkPipeline createPipeline(VkRenderPass pass, BlendMode blend);
    void createLightmaps();
    void destroyLightmaps();
    void pushVertices(const Vertex* v, TextureId texture, BlendMode blend, Space space);  // maps builtins into their atlas
    void appendQuad(const Vertex* v, TextureId texture, BlendMode blend, Space space);
    void pushQuad(const glm::vec2 (&p)[4], const glm::vec4& color, Space space);  // untextured, any convex quad
    void recordBatches(VkCommandBuffer cmd, const std::vector<Batch>& batches, bool lightPass);
    void createFrameResources();
    void createIndexBuffer();
    void createDescriptorPool();
    // A descriptor set binding `view` through `sampler` for the sprite pipeline.
    VkDescriptorSet allocateTextureSet(VkSampler sampler, VkImageView view);
    void freeTextureSet(VkDescriptorSet set);
    void recreateSwapchain();
    void createBuiltinTextures();
    void captureScreenshot();

    Window& m_window;
    std::unique_ptr<VulkanContext> m_context;
    std::unique_ptr<Swapchain> m_swapchain;

    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> m_framebuffers;
    // One per swapchain image (not per frame in flight): a present can still
    // be reading the semaphore after the frame's fence signals.
    std::vector<VkSemaphore> m_renderFinished;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_textureSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline m_pipelineAlpha = VK_NULL_HANDLE;
    VkPipeline m_pipelineAdditive = VK_NULL_HANDLE;
    VkPipeline m_pipelineModulate = VK_NULL_HANDLE;
    VkShaderModule m_vertModule = VK_NULL_HANDLE;
    VkShaderModule m_fragModule = VK_NULL_HANDLE;

    VkRenderPass m_lightPass = VK_NULL_HANDLE;
    VkPipeline m_lightPipelineAlpha = VK_NULL_HANDLE;
    VkPipeline m_lightPipelineAdditive = VK_NULL_HANDLE;
    VkSampler m_lightSampler = VK_NULL_HANDLE;
    std::array<Lightmap, kFramesInFlight> m_lightmaps{};
    VkExtent2D m_lightExtent{1, 1};
    std::vector<Batch> m_lightBatches;
    glm::vec4 m_lightAmbient{0.5f};
    bool m_inLights = false;
    bool m_lightsUsed = false;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    VkBuffer m_indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_indexMemory = VK_NULL_HANDLE;

    std::array<FrameResources, kFramesInFlight> m_frames{};
    uint32_t m_frameIndex = 0;
    uint32_t m_imageIndex = 0;
    bool m_frameActive = false;

    std::vector<Texture> m_textures;
    std::vector<GpuVertex> m_vertices;
    std::vector<Batch> m_batches;
    std::vector<Batch> m_sceneBatches;  // beginScene(): drawn by the FramePass
    std::vector<VkRect2D> m_clips;       // this frame's clip rects; [0] is a placeholder for "none"
    std::vector<uint32_t> m_clipStack;  // indices into m_clips
    std::vector<std::unique_ptr<Font>> m_fonts;

    glm::vec4 m_clearColor{0.05f, 0.05f, 0.07f, 1.0f};
    glm::vec2 m_camCenter{0.0f};
    float m_pixelsPerUnit = 1.0f;
    glm::vec3 worldPoint(const glm::vec2& p) const;  // Space::World -> the 3D scene (ground or upright)
    bool m_is3D = false;
    Camera3D m_camera3D;
    bool m_upright = false;
    glm::vec3 m_uprightAnchor{0.0f}, m_uprightRight{1, 0, 0}, m_uprightUp{0, 1, 0};
    glm::vec2 m_uprightPivot{0.0f};
    bool m_inScene = false;
    bool m_sceneLit = false;
    FramePass* m_framePass = nullptr;
    std::string m_screenshotPath;
    float m_uiScale = 1.0f;
};

}  // namespace eng
