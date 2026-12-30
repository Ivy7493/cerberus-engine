#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene3d.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;
layout(location = 4) in mat4 inTransform;  // per instance, 4..7
layout(location = 8) in vec4 inTint;
layout(location = 9) in vec4 inEmissive;  // a = outline
layout(location = 10) in float inRim;

layout(location = 0) out vec3 world;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec2 uv;
layout(location = 3) out vec4 color;
layout(location = 4) flat out vec4 emissive;
layout(location = 5) flat out float rim;

void main() {
    vec4 p = inTransform * vec4(inPos, 1.0);
    world = p.xyz;
    mat3 m = mat3(inTransform);  // (rotation and per-axis scale; no shear)
    normal = m * (inNormal / max(vec3(dot(m[0], m[0]), dot(m[1], m[1]), dot(m[2], m[2])), 1e-8));
    uv = inUv;
    color = inColor * inTint;
    emissive = inEmissive;
    rim = inRim;
    gl_Position = frame.viewProj * p;
}
