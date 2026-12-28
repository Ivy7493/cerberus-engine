#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene3d.glsl"

layout(push_constant) uniform Push { mat4 viewProj; float lit; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec3 world;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal;

void main() {
    vec4 c = texture(tex, uv) * color;
    c.a *= 1.0 - farAway(world);
    if (c.a < 0.004) discard;
    c.rgb = toLinear(c.rgb);
    // Flat art has no normals: light it as the ground it stands on, unbanded.
    if (pc.lit > 0.5) c.rgb *= directLight(world, vec3(0, 1, 0)) + frame.ambientSky.rgb;
    outColor = c;
    outNormal = vec4(packNormal(vec3(0, 1, 0)), 0.0, c.a);  // hides outlines of what's behind it
}
