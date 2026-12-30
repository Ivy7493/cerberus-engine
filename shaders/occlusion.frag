#version 450
// Ambient occlusion: how shut in each point of the scene is by what's near it.
// Same descriptor set as style3d.frag. Writes (0..1 shut in, view depth).
layout(set = 0, binding = 1) uniform sampler2D sceneNormal;
layout(set = 0, binding = 2) uniform sampler2D sceneDepth;
layout(push_constant) uniform Push {
    vec4 right;   // as in style3d.frag
    vec4 up;
    vec4 toward;
    vec4 depth;
    vec4 look;    // x = radius (world units), y = scene pixels to one of ours
} pc;
layout(location = 0) out vec4 outColor;

float viewDepth(ivec2 p) {
    float d = texelFetch(sceneDepth, p, 0).r;
    return pc.depth.z > 0.5 ? d * pc.depth.x : pc.depth.x * pc.depth.y / (pc.depth.y - d * (pc.depth.y - pc.depth.x));
}
vec3 unpackNormal(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

void main() {
    ivec2 size = textureSize(sceneDepth, 0);
    int coarse = int(pc.look.y);
    ivec2 p = min(ivec2(gl_FragCoord.xy) * coarse + coarse / 2, size - 1);
    float z = viewDepth(p);
    vec4 g = texelFetch(sceneNormal, p, 0);
    outColor = vec4(0.0, z, 0.0, 1.0);
    if (g.a <= 0.5) return;  // the background, or see-through
    bool flat_ = pc.depth.z > 0.5;  // orthographic
    float unit = pc.depth.w * (flat_ ? 1.0 : z);  // a scene pixel here, in world units
    float reach = min(pc.look.x / unit, float(size.y) * 0.12);
    if (reach < float(coarse)) return;  // too far off to tell
    vec3 n = unpackNormal(g.rg);
    n = vec3(dot(n, pc.right.xyz), dot(n, pc.up.xyz), dot(n, pc.toward.xyz));
    vec2 mid = vec2(size) * 0.5;
    // The same points round every pixel: no noise to smooth away, and nothing that crawls.
    const int COUNT = 14;
    float shut = 0.0, r2 = pc.look.x * pc.look.x;
    for (int i = 0; i < COUNT; ++i) {
        float k = (float(i) + 0.5) / float(COUNT), a = float(i) * 2.39996;
        ivec2 q = p + ivec2(round(vec2(cos(a), sin(a)) * reach * sqrt(k)));
        if (q == p || any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
        float solid = smoothstep(0.75, 1.0, texelFetch(sceneNormal, q, 0).a);  // what's dissolving shuts nothing in: its holes would show
        if (solid <= 0.0) continue;
        float zq = viewDepth(q);
        vec3 v = vec3((vec2(q) - mid) * pc.depth.w * vec2(1.0, -1.0), -zq);
        vec3 o = vec3((vec2(p) - mid) * pc.depth.w * vec2(1.0, -1.0), -z);
        if (!flat_) v.xy *= zq, o.xy *= z;
        v -= o;
        float vv = dot(v, v), fall = max(1.0 - vv / r2, 0.0);
        shut += solid * fall * max(dot(v, n) - unit * float(coarse) * 1.5 - 0.02, 0.0) / sqrt(vv + 1e-4);
    }
    outColor.r = clamp(shut * 8.0 / float(COUNT), 0.0, 1.0) * smoothstep(0.75, 1.0, g.a) * smoothstep(1.0, 3.0, reach / float(coarse));
}
