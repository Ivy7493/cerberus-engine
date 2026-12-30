#version 450
// The lit scene -> the picture: outlines, creases, grading, palette, sRGB.
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 0, binding = 1) uniform sampler2D sceneNormal;
layout(set = 0, binding = 2) uniform sampler2D sceneDepth;
layout(set = 0, binding = 3) uniform sampler2D bloom;
layout(set = 0, binding = 4) uniform sampler2D occlusion;  // how shut in, view depth
layout(push_constant) uniform Push {
    vec4 right;   // world-space camera axes; w = occlusion
    vec4 up;
    vec4 toward;  // toward the viewer
    vec4 depth;   // orthographic: range, 0. perspective: near, far. z = 1 if orthographic, w = scene pixel in world units (perspective: per unit of depth)
    vec4 look;    // outline, crease, color levels, saturation
    vec4 origin;  // xy = dither origin, z = outline width in scene pixels
    vec4 grade;   // tint, contrast
    vec4 lift;    // what black becomes; w = bloom
} pc;
layout(location = 0) out vec4 outColor;

float viewDepth(ivec2 p) {
    float d = texelFetch(sceneDepth, clamp(p, ivec2(0), textureSize(sceneDepth, 0) - 1), 0).r;
    return pc.depth.z > 0.5 ? d * pc.depth.x : pc.depth.x * pc.depth.y / (pc.depth.y - d * (pc.depth.y - pc.depth.x));
}
vec3 unpackNormal(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
float bayer(ivec2 q) {
    ivec2 p = ivec2(floor(vec2(q) - pc.origin.xy)) & 3;
    int x = p.x ^ p.y;
    int v = ((x & 1) << 3) | ((p.y & 1) << 2) | (x & 2) | ((p.y & 2) >> 1);
    return (float(v) + 0.5) / 16.0;
}

// The occlusion picture may be coarser: mix the four nearest, leaving out what
// lies at another depth.
float shutIn(ivec2 p, float z) {
    ivec2 size = textureSize(occlusion, 0);
    vec2 at = (vec2(p) + 0.5) / vec2(textureSize(sceneDepth, 0)) * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(at));
    vec2 f = at - vec2(base);
    float sum = 0.0, weights = 1e-4;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        vec2 s = texelFetch(occlusion, clamp(base + o, ivec2(0), size - 1), 0).rg;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * max(1.0 - abs(s.g - z) / (0.05 * z + 0.1), 0.0);
        sum += s.r * w;
        weights += w;
    }
    return sum / weights;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 lit = texelFetch(sceneColor, p, 0);  // a = how much of it is ambient light
    vec3 c = lit.rgb;
    if (pc.right.w > 0.0 && lit.a > 0.0) c *= 1.0 - shutIn(p, viewDepth(p)) * lit.a * pc.right.w;
    vec4 g = texelFetch(sceneNormal, p, 0);

    if (g.b > 0.0 && (pc.look.x > 0.0 || pc.look.y > 0.0)) {
        float z = viewDepth(p);
        vec3 n = unpackNormal(g.rg);
        // The surface's own slope in view space: how much further a neighbour
        // on the same plane would be. Only a gap beyond that is an edge.
        vec3 v = vec3(dot(n, pc.right.xyz), dot(n, pc.up.xyz), max(dot(n, pc.toward.xyz), 0.12));
        int w = max(1, int(pc.origin.z));
        float unit = pc.depth.w * (pc.depth.z > 0.5 ? 1.0 : z) * float(w);
        const ivec2 dirs[4] = ivec2[](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));  // y down
        float edge = 0.0, crease = 0.0;
        for (int i = 0; i < 4; ++i) {
            ivec2 q = p + dirs[i] * w;
            float dz = viewDepth(q) - z;
            float expected = (v.x * float(dirs[i].x) - v.y * float(dirs[i].y)) / v.z * unit;
            float gap = dz - expected;
            edge = max(edge, smoothstep(0.12, 0.3, gap - unit * 1.5));
            if (abs(gap) < 0.12 + unit * 1.5) {
                vec4 h = texelFetch(sceneNormal, clamp(q, ivec2(0), textureSize(sceneNormal, 0) - 1), 0);
                vec3 m = unpackNormal(h.rg);
                // One side of the fold only (the face turned more to the light above), so lines stay one pixel thin.
                float side = dot(n - m, vec3(0.3, 1.0, 0.45));
                if (h.b > 0.0 && side > 0.01) crease = max(crease, smoothstep(0.25, 0.7, 1.0 - dot(n, m)));
            }
        }
        c *= 1.0 - edge * pc.look.x * g.b;
        c *= 1.0 + crease * (1.0 - edge) * pc.look.y * 2.0 * g.b;
    }

    // Light spilling off what's bright: over the outlines, under the palette.
    if (pc.lift.w > 0.0) {
        // It's a much smaller picture: four points round each pixel hide its grid.
        vec2 uv = gl_FragCoord.xy / vec2(textureSize(sceneColor, 0)), t = 0.5 / vec2(textureSize(bloom, 0));
        vec3 sum = texture(bloom, uv + t).rgb + texture(bloom, uv - t).rgb;
        sum += texture(bloom, uv + vec2(t.x, -t.y)).rgb + texture(bloom, uv + vec2(-t.x, t.y)).rgb;
        c += sum * 0.25 * pc.lift.w;
    }

    // A soft shoulder instead of clipping where lights pile up.
    float peak = max(c.r, max(c.g, c.b));
    if (peak > 0.8) c *= (0.8 + 0.2 * (1.0 - exp(-(peak - 0.8) * 2.0))) / peak;
    c = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, pc.look.w);
    c = clamp(c, 0.0, 1.0);
    c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
    // Grading, on the picture as it's seen. The contrast turns about a dark
    // grey, so more of it doesn't sink a dim scene.
    if (pc.grade != vec4(1.0) || pc.lift.rgb != vec3(0.0)) {
        c = (c * pc.grade.rgb - 0.35) * pc.grade.a + 0.35;
        c = clamp(pc.lift.rgb + c * (1.0 - pc.lift.rgb), 0.0, 1.0);
    }
    if (pc.look.z >= 2.0) {
        float n = pc.look.z - 1.0;
        c = floor(c * n + bayer(p)) / n;
    }
    outColor = vec4(c, 1.0);
}
