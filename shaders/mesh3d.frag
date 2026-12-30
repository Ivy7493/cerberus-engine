#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene3d.glsl"

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec3 world;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 color;
layout(location = 4) flat in vec4 emissive;
layout(location = 5) flat in float rim;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outNormal;  // octahedral normal, outline, how solid

void main() {
    vec4 t = texture(tex, uv);
    float solid = color.a * inTheWay(world);
    if (t.a < 0.5 || solid < bayer(gl_FragCoord.xy)) discard;
    vec3 n = normalize(normal);
    vec3 albedo = toLinear(t.rgb * color.rgb);
    vec3 ambient = ambientLight(n), light = banded(directLight(world, n), gl_FragCoord.xy) + ambient;
    vec3 c = albedo * light + toLinear(emissive.rgb) + rimLight(world, n, albedo, rim, gl_FragCoord.xy);
    c = fogged(c, world);
    outColor = vec4(c, ambientShare(albedo * ambient, c, world));
    outNormal = vec4(packNormal(n), emissive.a * (1.0 - farAway(world)), min(solid, 1.0));
}
