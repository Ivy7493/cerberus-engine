#version 450
// Renderer2D's Space::World quads between beginScene() and endScene().
layout(push_constant) uniform Push { mat4 viewProj; float lit; } pc;
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;
layout(location = 0) out vec3 world;
layout(location = 1) out vec2 uv;
layout(location = 2) out vec4 color;
void main() {
    world = inPos;
    uv = inUv;
    color = inColor;
    gl_Position = pc.viewProj * vec4(inPos, 1.0);
}
