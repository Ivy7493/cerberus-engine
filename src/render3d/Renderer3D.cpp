#include "eng/render3d/Renderer3D.h"

#include "eng/core/Log.h"
#include "eng/render/VulkanContext.h"
#include "eng/render/VulkanUtils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace eng {

namespace {

// SPIR-V compiled at build time (glslc -mfmt=c, see build.zig).
const uint32_t kMeshVert[] =
#include "mesh3d.vert.inc"
    ;
const uint32_t kMeshFrag[] =
#include "mesh3d.frag.inc"
    ;
const uint32_t kShadowVert[] =
#include "shadow3d.vert.inc"
    ;
const uint32_t kScene2DVert[] =
#include "scene2d.vert.inc"
    ;
const uint32_t kScene2DFrag[] =
#include "scene2d.frag.inc"
    ;
const uint32_t kFullscreenVert[] =
#include "fullscreen.vert.inc"
    ;
const uint32_t kStyleFrag[] =
#include "style3d.frag.inc"
    ;
const uint32_t kBloomFrag[] =
#include "bloom.frag.inc"
    ;
const uint32_t kOcclusionFrag[] =
#include "occlusion.frag.inc"
    ;

constexpr VkFormat kColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;  // linear light; alpha: how much of it is ambient
constexpr VkFormat kNormalFormat = VK_FORMAT_R8G8B8A8_UNORM;      // octahedral normal, outline, how solid
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat kOcclusionFormat = VK_FORMAT_R16G16B16A16_SFLOAT;  // how shut in, view depth
constexpr VkFormat kStyledFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr uint32_t kShadowSize = 2048;
constexpr uint32_t kBloomRows = 180;     // about: of bloom's largest picture
constexpr float kOcclusionRows = 360.0f;  // about: of the occlusion picture

// Mirrors shaders/scene3d.glsl (std140: vec4s and mat4s only).
struct FrameUniforms {
    glm::mat4 viewProj;
    glm::mat4 shadowViewProj;
    glm::vec4 sunDir, sunColor, ambientSky, ambientGround, fogColor, band, origin, eye, clearTo, toward, rim;
    glm::vec4 lightPos[Renderer3D::kMaxLights];
    glm::vec4 lightColor[Renderer3D::kMaxLights];
};
struct ScenePush {
    glm::mat4 viewProj;
    float lit;
};
struct StylePush {
    glm::vec4 right, up, toward, depth, look, origin, grade, lift;
};

struct BloomPush {
    glm::vec2 size;
    float step, threshold, share;
};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("Renderer3D: failed to create ") + what);
}

glm::vec3 toLinear(glm::vec3 c) {
    auto f = [](float x) { return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); };
    return {f(c.r), f(c.g), f(c.b)};
}

struct PipelineDesc {
    VkRenderPass pass = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    const uint32_t* vert = nullptr;
    size_t vertSize = 0;
    const uint32_t* frag = nullptr;  // null: depth only
    size_t fragSize = 0;
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
    std::vector<VkPipelineColorBlendAttachmentState> blends;
    VkCullModeFlags cull = VK_CULL_MODE_NONE;
    bool depthTest = false, depthWrite = false;
    float biasConstant = 0.0f, biasSlope = 0.0f;
};

VkPipelineColorBlendAttachmentState opaque() {
    VkPipelineColorBlendAttachmentState b{};
    b.colorWriteMask = 0xf;
    return b;
}

VkPipeline buildPipeline(VkDevice dev, const PipelineDesc& d) {
    VkShaderModule modules[2]{};
    VkPipelineShaderStageCreateInfo stages[2]{};
    uint32_t stageCount = d.frag ? 2 : 1;
    for (uint32_t i = 0; i < stageCount; ++i) {
        VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        m.codeSize = i ? d.fragSize : d.vertSize;
        m.pCode = i ? d.frag : d.vert;
        check(vkCreateShaderModule(dev, &m, nullptr, &modules[i]), "a shader module");
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules[i];
        stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount = uint32_t(d.bindings.size());
    input.pVertexBindingDescriptions = d.bindings.data();
    input.vertexAttributeDescriptionCount = uint32_t(d.attributes.size());
    input.pVertexAttributeDescriptions = d.attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = d.cull;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    raster.depthBiasEnable = d.biasConstant != 0.0f || d.biasSlope != 0.0f;
    raster.depthBiasConstantFactor = d.biasConstant;
    raster.depthBiasSlopeFactor = d.biasSlope;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = d.depthTest;
    depth.depthWriteEnable = d.depthWrite;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = uint32_t(d.blends.size());
    blend.pAttachments = d.blends.data();
    VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamics;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = stageCount;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = d.layout;
    info.renderPass = d.pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    for (VkShaderModule m : modules)
        if (m) vkDestroyShaderModule(dev, m, nullptr);
    check(r, "a pipeline");
    return pipeline;
}

VkAttachmentDescription attachment(VkFormat format, VkImageLayout finalLayout, bool keep = false) {
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = keep ? finalLayout : VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = finalLayout;
    return a;
}

// Every pass here writes images that a later fragment shader samples, and
// that the previous frame may still be sampling: wait on both sides.
VkRenderPass buildPass(VkDevice dev, const std::vector<VkAttachmentDescription>& attachments, uint32_t colors, bool depth) {
    std::vector<VkAttachmentReference> refs;
    for (uint32_t i = 0; i < colors; ++i) refs.push_back({i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
    VkAttachmentReference depthRef{colors, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = colors;
    subpass.pColorAttachments = refs.data();
    subpass.pDepthStencilAttachment = depth ? &depthRef : nullptr;
    VkPipelineStageFlags stages = 0;
    VkAccessFlags writes = 0, all = 0;
    if (colors) {
        stages |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        writes |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        all |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    }
    if (depth) {
        stages |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        writes |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        all |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    }
    VkSubpassDependency deps[2]{};
    deps[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | stages, stages,
               VK_ACCESS_SHADER_READ_BIT | writes, all, 0};
    deps[1] = {0, VK_SUBPASS_EXTERNAL, stages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, writes, VK_ACCESS_SHADER_READ_BIT, 0};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = uint32_t(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    check(vkCreateRenderPass(dev, &info, nullptr, &pass), "a render pass");
    return pass;
}

VkFramebuffer buildFramebuffer(VkDevice dev, VkRenderPass pass, const std::vector<VkImageView>& views, VkExtent2D e) {
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = pass;
    info.attachmentCount = uint32_t(views.size());
    info.pAttachments = views.data();
    info.width = e.width;
    info.height = e.height;
    info.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    check(vkCreateFramebuffer(dev, &info, nullptr, &fb), "a framebuffer");
    return fb;
}

void beginPass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, VkExtent2D e, const std::vector<VkClearValue>& clears) {
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = pass;
    info.framebuffer = fb;
    info.renderArea.extent = e;
    info.clearValueCount = uint32_t(clears.size());
    info.pClearValues = clears.data();
    vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, float(e.width), float(e.height), 0, 1};
    VkRect2D sc{{0, 0}, e};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

}  // namespace

// ── Setup ────────────────────────────────────────────────────────────────────

Renderer3D::Renderer3D(Renderer2D& renderer2D) : m_r2d(renderer2D), m_context(renderer2D.context()) {
    m_meshes.emplace_back();
    createPasses();
    createLayouts();
    createPipelines();
    createShadowMap();
    createFrames();
    m_r2d.setFramePass(this);
}

Renderer3D::~Renderer3D() {
    VkDevice dev = m_context.device();
    vkDeviceWaitIdle(dev);
    m_r2d.setFramePass(nullptr);
    collectRetired(true);
    for (Mesh& m : m_meshes) destroyBuffers(m);
    destroyTargets();
    vkDestroyFramebuffer(dev, m_shadowFramebuffer, nullptr);
    destroyTarget(m_shadow);
    for (Frame& f : m_frames) {
        vkDestroyBuffer(dev, f.uniforms, nullptr);
        vkFreeMemory(dev, f.uniformMemory, nullptr);
        vkDestroyBuffer(dev, f.instances, nullptr);
        vkFreeMemory(dev, f.instanceMemory, nullptr);
    }
    vkDestroyPipeline(dev, m_meshPipeline, nullptr);
    vkDestroyPipeline(dev, m_shadowPipeline, nullptr);
    vkDestroyPipeline(dev, m_stylePipeline, nullptr);
    vkDestroyPipeline(dev, m_occlusionPipeline, nullptr);
    vkDestroyPipeline(dev, m_bloomPipeline, nullptr);
    vkDestroyPipeline(dev, m_bloomAddPipeline, nullptr);
    for (VkPipeline p : m_scene2DPipelines) vkDestroyPipeline(dev, p, nullptr);
    vkDestroyPipelineLayout(dev, m_sceneLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_stylePipelineLayout, nullptr);
    vkDestroyPipelineLayout(dev, m_bloomLayout, nullptr);
    vkDestroyDescriptorPool(dev, m_pool, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_frameLayout, nullptr);
    vkDestroyDescriptorSetLayout(dev, m_styleLayout, nullptr);
    vkDestroySampler(dev, m_nearest, nullptr);
    vkDestroySampler(dev, m_linear, nullptr);
    vkDestroySampler(dev, m_shadowSampler, nullptr);
    vkDestroyRenderPass(dev, m_shadowPass, nullptr);
    vkDestroyRenderPass(dev, m_scenePass, nullptr);
    vkDestroyRenderPass(dev, m_stylePass, nullptr);
    vkDestroyRenderPass(dev, m_occlusionPass, nullptr);
    vkDestroyRenderPass(dev, m_bloomPass, nullptr);
    vkDestroyRenderPass(dev, m_bloomAddPass, nullptr);
}

void Renderer3D::createPasses() {
    VkDevice dev = m_context.device();
    constexpr VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr VkImageLayout readDepth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    m_shadowPass = buildPass(dev, {attachment(kDepthFormat, readDepth)}, 0, true);
    m_scenePass = buildPass(dev, {attachment(kColorFormat, read), attachment(kNormalFormat, read), attachment(kDepthFormat, readDepth)}, 2, true);
    m_stylePass = buildPass(dev, {attachment(kStyledFormat, read)}, 1, false);
    m_occlusionPass = buildPass(dev, {attachment(kOcclusionFormat, read)}, 1, false);
    m_bloomPass = buildPass(dev, {attachment(kColorFormat, read)}, 1, false);
    m_bloomAddPass = buildPass(dev, {attachment(kColorFormat, read, true)}, 1, false);
}

void Renderer3D::createLayouts() {
    VkDevice dev = m_context.device();
    auto setLayout = [&](const std::vector<VkDescriptorSetLayoutBinding>& bindings) {
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = uint32_t(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout l = VK_NULL_HANDLE;
        check(vkCreateDescriptorSetLayout(dev, &info, nullptr, &l), "a descriptor set layout");
        return l;
    };
    constexpr VkShaderStageFlags both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    constexpr VkDescriptorType image = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    m_frameLayout = setLayout({{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both, nullptr},
                               {1, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}});
    m_styleLayout = setLayout({{0, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                               {1, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                               {2, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                               {3, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                               {4, image, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}});

    auto pipelineLayout = [&](const std::vector<VkDescriptorSetLayout>& sets, VkPushConstantRange push) {
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = uint32_t(sets.size());
        info.pSetLayouts = sets.data();
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &push;
        VkPipelineLayout l = VK_NULL_HANDLE;
        check(vkCreatePipelineLayout(dev, &info, nullptr, &l), "a pipeline layout");
        return l;
    };
    m_sceneLayout = pipelineLayout({m_r2d.textureSetLayout(), m_frameLayout}, {both, 0, sizeof(ScenePush)});
    m_stylePipelineLayout = pipelineLayout({m_styleLayout}, {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(StylePush)});
    m_bloomLayout = pipelineLayout({m_r2d.textureSetLayout()}, {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(BloomPush)});

    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, Renderer2D::kFramesInFlight},
                                    {image, Renderer2D::kFramesInFlight + 5 + kMaxBloomLevels + 1}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = Renderer2D::kFramesInFlight + 1 + kMaxBloomLevels + 1;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(dev, &pool, nullptr, &m_pool), "the descriptor pool");
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = m_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &m_styleLayout;
    check(vkAllocateDescriptorSets(dev, &alloc, &m_styleSet), "the style descriptor set");
    VkDescriptorSetLayout one = m_r2d.textureSetLayout();
    alloc.pSetLayouts = &one;
    check(vkAllocateDescriptorSets(dev, &alloc, &m_bloomSource), "a bloom descriptor set");
    for (BloomLevel& l : m_bloom) check(vkAllocateDescriptorSets(dev, &alloc, &l.set), "a bloom descriptor set");

    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(dev, &s, nullptr, &m_nearest), "a sampler");
    s.magFilter = s.minFilter = VK_FILTER_LINEAR;
    check(vkCreateSampler(dev, &s, nullptr, &m_linear), "a sampler");
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    s.compareEnable = VK_TRUE;
    s.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    check(vkCreateSampler(dev, &s, nullptr, &m_shadowSampler), "the shadow sampler");
}

void Renderer3D::createPipelines() {
    VkDevice dev = m_context.device();

    PipelineDesc mesh;
    mesh.pass = m_scenePass;
    mesh.layout = m_sceneLayout;
    mesh.vert = kMeshVert, mesh.vertSize = sizeof kMeshVert;
    mesh.frag = kMeshFrag, mesh.fragSize = sizeof kMeshFrag;
    mesh.bindings = {{0, sizeof(Vertex3D), VK_VERTEX_INPUT_RATE_VERTEX}, {1, sizeof(Instance), VK_VERTEX_INPUT_RATE_INSTANCE}};
    mesh.attributes = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex3D, pos)},
                       {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex3D, normal)},
                       {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex3D, uv)},
                       {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex3D, color)}};
    for (uint32_t i = 0; i < 4; ++i)
        mesh.attributes.push_back({4 + i, 1, VK_FORMAT_R32G32B32A32_SFLOAT, uint32_t(offsetof(Instance, transform) + i * sizeof(glm::vec4))});
    mesh.attributes.push_back({8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Instance, tint)});
    mesh.attributes.push_back({9, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Instance, emissive)});
    mesh.attributes.push_back({10, 1, VK_FORMAT_R32_SFLOAT, offsetof(Instance, rim)});
    mesh.blends = {opaque(), opaque()};
    mesh.cull = VK_CULL_MODE_BACK_BIT;
    mesh.depthTest = mesh.depthWrite = true;
    m_meshPipeline = buildPipeline(dev, mesh);

    PipelineDesc shadow = mesh;
    shadow.pass = m_shadowPass;
    shadow.vert = kShadowVert, shadow.vertSize = sizeof kShadowVert;
    shadow.frag = nullptr;
    shadow.attributes.erase(shadow.attributes.begin() + 1, shadow.attributes.begin() + 4);  // position and transform only
    shadow.attributes.resize(5);
    shadow.blends.clear();
    shadow.cull = VK_CULL_MODE_NONE;  // open meshes (planes, cloaks) cast too
    shadow.biasConstant = 1.5f;
    shadow.biasSlope = 2.0f;
    m_shadowPipeline = buildPipeline(dev, shadow);

    PipelineDesc flat;
    flat.pass = m_scenePass;
    flat.layout = m_sceneLayout;
    flat.vert = kScene2DVert, flat.vertSize = sizeof kScene2DVert;
    flat.frag = kScene2DFrag, flat.fragSize = sizeof kScene2DFrag;
    using V = Renderer2D::GpuVertex;
    flat.bindings = {{0, sizeof(V), VK_VERTEX_INPUT_RATE_VERTEX}};
    flat.attributes = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(V, pos)},
                       {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(V, uv)},
                       {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(V, color)}};
    flat.depthTest = true;
    flat.biasConstant = -4.0f;  // drawings on the floor win over the floor
    flat.biasSlope = -1.0f;
    VkPipelineColorBlendAttachmentState over = opaque();
    over.blendEnable = VK_TRUE;
    over.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    over.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    over.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    over.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    VkPipelineColorBlendAttachmentState add = over, modulate = over, keep{};
    add.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    modulate.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
    modulate.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    // What's painted over a surface hides its ambient light too, so occlusion doesn't dim a glow or a mark on the ground.
    VkPipelineColorBlendAttachmentState paint = over;
    paint.dstAlphaBlendFactor = add.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    flat.blends = {paint, over};
    m_scene2DPipelines[size_t(BlendMode::Alpha)] = buildPipeline(dev, flat);
    flat.blends = {add, keep};
    m_scene2DPipelines[size_t(BlendMode::Additive)] = buildPipeline(dev, flat);
    flat.blends = {modulate, keep};
    m_scene2DPipelines[size_t(BlendMode::Modulate2x)] = buildPipeline(dev, flat);

    PipelineDesc style;
    style.pass = m_stylePass;
    style.layout = m_stylePipelineLayout;
    style.vert = kFullscreenVert, style.vertSize = sizeof kFullscreenVert;
    style.frag = kStyleFrag, style.fragSize = sizeof kStyleFrag;
    style.blends = {opaque()};
    m_stylePipeline = buildPipeline(dev, style);

    PipelineDesc occlusion = style;
    occlusion.pass = m_occlusionPass;
    occlusion.frag = kOcclusionFrag, occlusion.fragSize = sizeof kOcclusionFrag;
    m_occlusionPipeline = buildPipeline(dev, occlusion);

    PipelineDesc bloom = style;
    bloom.pass = m_bloomPass;
    bloom.layout = m_bloomLayout;
    bloom.frag = kBloomFrag, bloom.fragSize = sizeof kBloomFrag;
    m_bloomPipeline = buildPipeline(dev, bloom);
    bloom.pass = m_bloomAddPass;
    add.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    bloom.blends = {add};
    m_bloomAddPipeline = buildPipeline(dev, bloom);
}

void Renderer3D::createShadowMap() {
    vkutil::createImage(m_context, kShadowSize, kShadowSize, kDepthFormat, VK_IMAGE_TILING_OPTIMAL,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_shadow.image, m_shadow.memory);
    m_shadow.view = vkutil::createImageView(m_context, m_shadow.image, kDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
    m_shadowFramebuffer = buildFramebuffer(m_context.device(), m_shadowPass, {m_shadow.view}, {kShadowSize, kShadowSize});
}

void Renderer3D::createFrames() {
    VkDevice dev = m_context.device();
    constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (Frame& f : m_frames) {
        VkDeviceSize instanceBytes = sizeof(Instance) * kMaxInstances;
        vkutil::createBuffer(m_context, sizeof(FrameUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, host, f.uniforms, f.uniformMemory);
        vkutil::createBuffer(m_context, instanceBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host, f.instances, f.instanceMemory);
        vkMapMemory(dev, f.uniformMemory, 0, VK_WHOLE_SIZE, 0, &f.uniformMapped);
        vkMapMemory(dev, f.instanceMemory, 0, VK_WHOLE_SIZE, 0, &f.instanceMapped);

        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = m_pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &m_frameLayout;
        check(vkAllocateDescriptorSets(dev, &alloc, &f.set), "a frame descriptor set");
        VkDescriptorBufferInfo buffer{f.uniforms, 0, sizeof(FrameUniforms)};
        VkDescriptorImageInfo image{m_shadowSampler, m_shadow.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = f.set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
        }
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].pBufferInfo = &buffer;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].pImageInfo = &image;
        vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);
    }
}

void Renderer3D::destroyTarget(Target& t) {
    VkDevice dev = m_context.device();
    if (t.view) vkDestroyImageView(dev, t.view, nullptr);
    if (t.image) vkDestroyImage(dev, t.image, nullptr);
    if (t.memory) vkFreeMemory(dev, t.memory, nullptr);
    t = {};
}

void Renderer3D::destroyTargets() {
    VkDevice dev = m_context.device();
    if (m_sceneFramebuffer) vkDestroyFramebuffer(dev, m_sceneFramebuffer, nullptr);
    if (m_styleFramebuffer) vkDestroyFramebuffer(dev, m_styleFramebuffer, nullptr);
    if (m_occlusionFramebuffer) vkDestroyFramebuffer(dev, m_occlusionFramebuffer, nullptr);
    m_sceneFramebuffer = m_styleFramebuffer = m_occlusionFramebuffer = VK_NULL_HANDLE;
    for (Target* t : {&m_color, &m_normal, &m_depth, &m_styled, &m_occlusion}) destroyTarget(*t);
    for (BloomLevel& l : m_bloom) {
        if (l.framebuffer) vkDestroyFramebuffer(dev, l.framebuffer, nullptr);
        l.framebuffer = VK_NULL_HANDLE;
        destroyTarget(l.target);
    }
    m_bloomLevels = 0;
}

// Called between frames' recordings (begin()), so waiting for the device is enough.
void Renderer3D::createTargets(uint32_t width, uint32_t height) {
    VkDevice dev = m_context.device();
    vkDeviceWaitIdle(dev);
    destroyTargets();
    m_extent = {width, height};
    auto make = [&](Target& t, VkFormat format, bool depth, VkExtent2D e) {
        vkutil::createImage(m_context, e.width, e.height, format, VK_IMAGE_TILING_OPTIMAL,
                            (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, t.image, t.memory);
        t.view = vkutil::createImageView(m_context, t.image, format, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
    };
    make(m_color, kColorFormat, false, m_extent);
    make(m_normal, kNormalFormat, false, m_extent);
    make(m_depth, kDepthFormat, true, m_extent);
    make(m_styled, kStyledFormat, false, m_extent);
    m_sceneFramebuffer = buildFramebuffer(dev, m_scenePass, {m_color.view, m_normal.view, m_depth.view}, m_extent);
    m_styleFramebuffer = buildFramebuffer(dev, m_stylePass, {m_styled.view}, m_extent);

    auto point = [&](VkDescriptorSet set, uint32_t binding, const std::vector<VkDescriptorImageInfo>& images) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding;
        write.descriptorCount = uint32_t(images.size());  // consecutive bindings
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = images.data();
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    };
    // Bloom's, from kBloomRows down to some 20, whatever the scene's resolution:
    // it reaches as far across the screen in every style, and costs the same.
    if (m_wantBloom) {
        point(m_bloomSource, 0, {{m_linear, m_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        VkExtent2D e = m_extent;
        while (m_bloomLevels < kMaxBloomLevels && (m_bloomLevels == 0 || e.height > 32)) {
            const uint32_t by = m_bloomLevels ? 2u : std::max(2u, (e.height + kBloomRows / 2) / kBloomRows);
            e = {(e.width + by - 1) / by, (e.height + by - 1) / by};
            BloomLevel& l = m_bloom[size_t(m_bloomLevels++)];
            l.extent = e;
            make(l.target, kColorFormat, false, e);
            l.framebuffer = buildFramebuffer(dev, m_bloomPass, {l.target.view}, e);  // (both passes: they're compatible)
            point(l.set, 0, {{m_linear, l.target.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
        }
    }
    if (m_wantOcclusion) {
        m_occlusionScale = std::max(1, int(std::lround(float(height) / kOcclusionRows)));  // (soft and broad, so the same few rows do for every style)
        m_occlusionExtent = {(width + uint32_t(m_occlusionScale) - 1) / uint32_t(m_occlusionScale), (height + uint32_t(m_occlusionScale) - 1) / uint32_t(m_occlusionScale)};
        make(m_occlusion, kOcclusionFormat, false, m_occlusionExtent);
        m_occlusionFramebuffer = buildFramebuffer(dev, m_occlusionPass, {m_occlusion.view}, m_occlusionExtent);
    }
    // What isn't on is never read, but something has to be bound.
    VkImageView none = m_r2d.m_textures[Renderer2D::kWhite].res.view;
    point(m_styleSet, 0, {{m_nearest, m_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {m_nearest, m_normal.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {m_nearest, m_depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                          {m_linear, m_bloomLevels ? m_bloom[0].target.view : none, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                          {m_nearest, m_wantOcclusion ? m_occlusion.view : none, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}});
    m_output = m_r2d.setExternalTexture(m_output, m_styled.view, m_nearest, width, height);
}

// ── Meshes ───────────────────────────────────────────────────────────────────

MeshId Renderer3D::createMesh(const MeshData& data) {
    if (data.empty()) return 0;
    VkDevice dev = m_context.device();
    VkDeviceSize vertexBytes = data.vertices.size() * sizeof(Vertex3D), indexBytes = data.indices.size() * sizeof(uint32_t);
    Mesh m;
    m.indexOffset = vertexBytes;
    m.indexCount = uint32_t(data.indices.size());
    VkBuffer staging;
    VkDeviceMemory stagingMemory;
    vkutil::createBuffer(m_context, vertexBytes + indexBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging, stagingMemory);
    void* mapped = nullptr;
    vkMapMemory(dev, stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped);
    std::memcpy(mapped, data.vertices.data(), vertexBytes);
    std::memcpy(static_cast<char*>(mapped) + vertexBytes, data.indices.data(), indexBytes);
    vkUnmapMemory(dev, stagingMemory);
    vkutil::createBuffer(m_context, vertexBytes + indexBytes,
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m.buffer, m.memory);
    vkutil::copyBuffer(m_context, m_r2d.commandPool(), staging, m.buffer, vertexBytes + indexBytes);
    vkDestroyBuffer(dev, staging, nullptr);
    vkFreeMemory(dev, stagingMemory, nullptr);
    if (!m_freeMeshes.empty()) {
        MeshId id = m_freeMeshes.back();
        m_freeMeshes.pop_back();
        m_meshes[id] = m;
        return id;
    }
    m_meshes.push_back(m);
    return MeshId(m_meshes.size() - 1);
}

void Renderer3D::destroyMesh(MeshId id) {
    if (id == 0 || id >= m_meshes.size() || !m_meshes[id].buffer) return;
    std::erase_if(m_items, [&](const Item& i) { return i.mesh == id; });
    m_retired.push_back({m_meshes[id], Renderer2D::kFramesInFlight + 1});
    m_meshes[id] = {};
    m_freeMeshes.push_back(id);
}

void Renderer3D::destroyBuffers(Mesh& m) {
    if (m.buffer) vkDestroyBuffer(m_context.device(), m.buffer, nullptr);
    if (m.memory) vkFreeMemory(m_context.device(), m.memory, nullptr);
    m = {};
}

void Renderer3D::collectRetired(bool all) {
    std::erase_if(m_retired, [&](Retired& r) {
        if (!all && --r.framesLeft > 0) return false;
        destroyBuffers(r.mesh);
        return true;
    });
}

// ── The frame ────────────────────────────────────────────────────────────────

void Renderer3D::begin(const Camera3D& camera, const Environment3D& environment, const Style3D& style) {
    collectRetired(false);
    m_active = true;
    m_camera = m_drawCamera = camera;
    m_environment = environment;
    m_style = style;
    m_items.clear();
    m_lights.clear();
    m_dropped = 0;
    m_r2d.setCamera(camera);

    glm::vec2 screen = m_r2d.screenSize();
    m_pixel = style.pixelRows > 0 ? std::max(1, int(std::lround(screen.y / float(style.pixelRows)))) : 1;
    // A few pixels to spare around the screen, for the sub-pixel shift below.
    int margin = m_pixel > 1 ? 4 : 0;
    auto w = uint32_t(int(std::ceil(screen.x / float(m_pixel))) + margin), h = uint32_t(int(std::ceil(screen.y / float(m_pixel))) + margin);
    // (Made once, then kept: turning them on and off costs nothing more.)
    const bool bloom = style.bloom > 0.0f && !m_wantBloom, occlusion = style.occlusion > 0.0f && !m_wantOcclusion;
    m_wantBloom |= bloom, m_wantOcclusion |= occlusion;
    if (w != m_extent.width || h != m_extent.height || bloom || occlusion) createTargets(w, h);
    m_viewport = glm::vec2(w, h) * float(m_pixel);

    m_ditherOrigin = {0.0f, 0.0f};
    if (m_pixel > 1 && camera.orthographic()) {
        // Draw from the nearest point on the world's own pixel grid: the same
        // surface always lands on the same pixels, so nothing crawls as the
        // camera glides; the picture is then shifted by the difference.
        float step = float(m_pixel) / camera.pixelsPerUnit;
        glm::vec3 r = camera.right(), u = camera.up(), f = camera.forward();
        glm::vec2 cell{std::round(glm::dot(camera.target, r) / step), std::round(glm::dot(camera.target, u) / step)};
        m_drawCamera.target = r * (cell.x * step) + u * (cell.y * step) + f * glm::dot(camera.target, f);
        m_ditherOrigin = {-cell.x, cell.y};
        m_ditherOrigin -= 4.0f * glm::floor(m_ditherOrigin / 4.0f);  // the pattern repeats every 4; keep it small
    } else if (!camera.orthographic()) {
        // (its pixels aren't world-fixed; match the spare margin's wider view)
        m_drawCamera.fovY = 2.0f * std::atan(std::tan(camera.fovY * 0.5f) * m_viewport.y / screen.y);
    }

    // The picture goes into the 2D stream now, though it's rendered (ahead of
    // the 2D passes) from everything drawn until endFrame.
    Sprite s;
    s.texture = m_output;
    s.space = Space::Screen;
    s.pos = screen * 0.5f;
    if (m_pixel > 1 && camera.orthographic()) {
        glm::vec3 d = m_drawCamera.target - m_camera.target;
        s.pos += glm::round(glm::vec2(glm::dot(d, camera.right()), -glm::dot(d, camera.up())) * camera.pixelsPerUnit);
    }
    s.size = m_viewport;
    m_r2d.draw(s);
}

void Renderer3D::draw(MeshId mesh, const glm::mat4& transform, const DrawParams3D& p) {
    if (!m_active || mesh == 0 || mesh >= m_meshes.size() || !m_meshes[mesh].buffer) return;
    if (m_items.size() >= kMaxInstances) {
        ++m_dropped;
        return;
    }
    glm::vec3 emissive = p.emissive;
    if (m_style.bloom > 0.0f && m_style.glowBoost != 1.0f && p.glow > 0.0f) {  // only what shines, not what's a little self-lit
        float k = glm::smoothstep(0.55f, 0.95f, std::max({emissive.r, emissive.g, emissive.b})) * p.glow;
        emissive *= std::pow(1.0f + (m_style.glowBoost - 1.0f) * k, 1.0f / 2.4f);  // (it's sRGB still)
    }
    m_items.push_back({mesh, p.texture, p.castShadow && p.tint.a > 0.5f, {transform, p.tint, glm::vec4(emissive, p.outline), p.rim}});
}

void Renderer3D::addLight(const PointLight3D& light) {
    if (m_active && light.radius > 0.0f && light.intensity > 0.0f) m_lights.push_back(light);
}

void Renderer3D::end() { m_r2d.endScene(); }

void Renderer3D::record(VkCommandBuffer cmd, uint32_t frameIndex) {
    if (!m_active) return;
    m_active = false;
    Frame& frame = m_frames[frameIndex];
    m_stats = {};

    // Same mesh and texture together: one instanced draw each. Shadow casters
    // first within a group, so the shadow pass draws a prefix of it.
    std::stable_sort(m_items.begin(), m_items.end(), [](const Item& a, const Item& b) {
        if (a.mesh != b.mesh) return a.mesh < b.mesh;
        if (a.texture != b.texture) return a.texture < b.texture;
        return a.castShadow > b.castShadow;
    });
    struct Group {
        MeshId mesh;
        TextureId texture;
        uint32_t first, count, casters;
    };
    std::vector<Group> groups;
    auto* instances = static_cast<Instance*>(frame.instanceMapped);
    for (uint32_t i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items[i];
        instances[i] = it.instance;
        if (groups.empty() || groups.back().mesh != it.mesh || groups.back().texture != it.texture)
            groups.push_back({it.mesh, it.texture, i, 0, 0});
        ++groups.back().count;
        if (it.castShadow) ++groups.back().casters;
        m_stats.triangles += m_meshes[it.mesh].indexCount / 3;
    }

    // The sun's view: an orthographic box around the camera's target, moved in
    // whole shadow texels so its edges hold still as the camera moves.
    const Environment3D& env = m_environment;
    glm::vec3 sun = glm::length(env.sunDirection) > 1e-4f ? glm::normalize(env.sunDirection) : glm::vec3(0, 1, 0);
    float radius = std::max(1.0f, env.shadowRadius), texel = radius * 2.0f / float(kShadowSize);
    glm::mat4 sunView = glm::lookAtRH(glm::vec3(0.0f), -sun, std::abs(sun.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0));
    glm::vec3 c = glm::vec3(sunView * glm::vec4(m_camera.target, 1.0f));
    c.x = std::floor(c.x / texel) * texel;
    c.y = std::floor(c.y / texel) * texel;
    glm::mat4 sunProj = glm::orthoRH_ZO(c.x - radius, c.x + radius, c.y - radius, c.y + radius, -c.z - radius * 2.0f, -c.z + radius * 2.0f);

    bool shadows = env.shadowStrength > 0.0f && env.sunIntensity > 0.0f;
    if (m_lights.size() > size_t(kMaxLights)) {  // the nearest matter most
        auto far2 = [&](const PointLight3D& l) { return glm::dot(l.pos - m_camera.target, l.pos - m_camera.target); };
        std::nth_element(m_lights.begin(), m_lights.begin() + kMaxLights, m_lights.end(),
                         [&](const auto& a, const auto& b) { return far2(a) < far2(b); });
        m_lights.resize(size_t(kMaxLights));
    }
    FrameUniforms u{};
    u.viewProj = m_drawCamera.viewProj(m_viewport);
    u.shadowViewProj = sunProj * sunView;
    u.sunDir = glm::vec4(sun, 0.0f);
    u.sunColor = glm::vec4(toLinear(env.sunColor) * env.sunIntensity, shadows ? env.shadowStrength : 0.0f);
    u.ambientSky = glm::vec4(toLinear(env.ambientSky), env.farFogStart);
    u.ambientGround = glm::vec4(toLinear(env.ambientGround), env.farFogEnd);
    u.eye = glm::vec4(m_drawCamera.eye(), m_style.occlusion > 0.0f ? 1.0f : 0.0f);
    u.clearTo = glm::vec4(env.clearTo, env.clearRadius);
    u.toward = glm::vec4(-m_drawCamera.forward(), m_drawCamera.orthographic() ? 1.0f : 0.0f);
    u.rim = glm::vec4(toLinear(env.rimColor) * env.rimIntensity, env.rimIntensity > 0.0f ? std::clamp(env.rimWidth, 0.0f, 1.0f) : 0.0f);
    u.fogColor = glm::vec4(toLinear(env.background), env.fogDepth);
    u.band = {float(m_style.lightBands), m_style.bandSoftness, m_style.bandDither, env.fogTop};
    u.origin = {m_ditherOrigin, float(m_lights.size()), 1.0f / float(kShadowSize)};
    for (size_t i = 0; i < m_lights.size(); ++i) {
        u.lightPos[i] = glm::vec4(m_lights[i].pos, m_lights[i].radius);
        u.lightColor[i] = glm::vec4(toLinear(m_lights[i].color) * m_lights[i].intensity, 0.0f);
    }
    std::memcpy(frame.uniformMapped, &u, sizeof u);

    constexpr VkShaderStageFlags both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    auto drawGroup = [&](const Group& g, uint32_t count) {
        const Mesh& m = m_meshes[g.mesh];
        VkBuffer buffers[2] = {m.buffer, frame.instances};
        VkDeviceSize offsets[2] = {0, 0};
        vkCmdBindVertexBuffers(cmd, 0, 2, buffers, offsets);
        vkCmdBindIndexBuffer(cmd, m.buffer, m.indexOffset, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.indexCount, count, 0, 0, g.first);
        ++m_stats.drawCalls;
    };

    // The pass runs even with shadows off: it leaves the map in the layout the scene samples.
    beginPass(cmd, m_shadowPass, m_shadowFramebuffer, {kShadowSize, kShadowSize}, {{.depthStencil = {1.0f, 0}}});
    if (shadows) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
        ScenePush push{u.shadowViewProj, 0.0f};
        vkCmdPushConstants(cmd, m_sceneLayout, both, 0, sizeof push, &push);
        for (const Group& g : groups)
            if (g.casters) drawGroup(g, g.casters);
    }
    vkCmdEndRenderPass(cmd);

    glm::vec3 bg = toLinear(env.background);
    beginPass(cmd, m_scenePass, m_sceneFramebuffer, m_extent,
              {{.color = {{bg.r, bg.g, bg.b, 1.0f}}}, {.color = {{0.5f, 0.5f, 0.0f, 0.0f}}}, {.depthStencil = {1.0f, 0}}});
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_sceneLayout, 1, 1, &frame.set, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_meshPipeline);
    for (const Group& g : groups) {
        TextureId tex = g.texture < m_r2d.m_textures.size() ? g.texture : Renderer2D::kWhite;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_sceneLayout, 0, 1, &m_r2d.m_textures[tex].descriptor, 0, nullptr);
        drawGroup(g, g.count);
    }
    recordScene2D(cmd, frameIndex);
    vkCmdEndRenderPass(cmd);

    if (m_style.bloom > 0.0f) recordBloom(cmd);

    const Camera3D& cam = m_drawCamera;
    StylePush sp{};
    sp.right = glm::vec4(cam.right(), std::clamp(m_style.occlusion, 0.0f, 1.0f));
    sp.up = glm::vec4(cam.up(), 0.0f);
    sp.toward = glm::vec4(-cam.forward(), 0.0f);
    float unit = cam.orthographic() ? float(m_pixel) / cam.pixelsPerUnit : 2.0f * std::tan(cam.fovY * 0.5f) / float(m_extent.height);
    sp.depth = {cam.orthographic() ? cam.farPlane : cam.nearPlane, cam.farPlane, cam.orthographic() ? 1.0f : 0.0f, unit};
    auto fullscreen = [&](VkRenderPass pass, VkFramebuffer to, VkExtent2D extent, VkPipeline pipeline) {
        beginPass(cmd, pass, to, extent, {{.color = {{0, 0, 0, 1}}}});
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_stylePipelineLayout, 0, 1, &m_styleSet, 0, nullptr);
        vkCmdPushConstants(cmd, m_stylePipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof sp, &sp);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    };
    if (m_style.occlusion > 0.0f) {
        sp.look = {std::max(m_style.occlusionRadius, 0.01f), float(m_occlusionScale), 0.0f, 0.0f};
        fullscreen(m_occlusionPass, m_occlusionFramebuffer, m_occlusionExtent, m_occlusionPipeline);
    }
    sp.look = {m_style.outline, m_style.crease, float(m_style.colorLevels), m_style.saturation};
    // At full resolution a one-pixel line would vanish; keep it ~1/500 of the height.
    sp.origin = {m_ditherOrigin, std::max(1.0f, std::round(float(m_extent.height) / 540.0f)), 0.0f};
    sp.grade = {m_style.tint, m_style.contrast};
    sp.lift = {m_style.lift, std::max(m_style.bloom, 0.0f)};
    fullscreen(m_stylePass, m_styleFramebuffer, m_extent, m_stylePipeline);

    m_stats.instances = uint32_t(m_items.size());
    m_stats.lights = uint32_t(m_lights.size());
    m_stats.droppedInstances = m_dropped;
    m_stats.resolution = {int(m_extent.width), int(m_extent.height)};
}

// Down the levels, picking out what's bright on the first step, then back up,
// each level given its share of the wider glow below it. m_bloom[0] is the result.
void Renderer3D::recordBloom(VkCommandBuffer cmd) {
    auto step = [&](VkRenderPass pass, VkPipeline pipeline, VkDescriptorSet from, const BloomLevel& to, float kind) {
        beginPass(cmd, pass, to.framebuffer, to.extent, {{.color = {{0, 0, 0, 0}}}});
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bloomLayout, 0, 1, &from, 0, nullptr);
        BloomPush push{{to.extent.width, to.extent.height}, kind, m_style.bloomThreshold, std::clamp(m_style.bloomSpread, 0.0f, 1.0f)};
        vkCmdPushConstants(cmd, m_bloomLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    };
    for (int i = 0; i < m_bloomLevels; ++i)
        step(m_bloomPass, m_bloomPipeline, i ? m_bloom[size_t(i - 1)].set : m_bloomSource, m_bloom[size_t(i)], i ? 1.0f : 0.0f);
    for (int i = m_bloomLevels - 2; i >= 0; --i) step(m_bloomAddPass, m_bloomAddPipeline, m_bloom[size_t(i + 1)].set, m_bloom[size_t(i)], 2.0f);
}

// Renderer2D's beginScene() batches, inside the scene pass.
void Renderer3D::recordScene2D(VkCommandBuffer cmd, uint32_t frameIndex) {
    if (m_r2d.m_sceneBatches.empty()) return;
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m_r2d.m_frames[frameIndex].vertexBuffer, &offset);
    vkCmdBindIndexBuffer(cmd, m_r2d.m_indexBuffer, 0, VK_INDEX_TYPE_UINT32);
    ScenePush push{m_drawCamera.viewProj(m_viewport), 0.0f};
    for (const Renderer2D::Batch& b : m_r2d.m_sceneBatches) {
        push.lit = b.lit ? 1.0f : 0.0f;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_scene2DPipelines[size_t(b.blend)]);
        vkCmdPushConstants(cmd, m_sceneLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_sceneLayout, 0, 1, &m_r2d.m_textures[b.texture].descriptor, 0, nullptr);
        vkCmdDrawIndexed(cmd, b.indexCount, 1, b.firstIndex, 0, 0);
        ++m_stats.drawCalls;
    }
}

}  // namespace eng
