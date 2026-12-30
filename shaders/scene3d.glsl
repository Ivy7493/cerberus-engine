// Shared by the 3D scene's shaders: the frame's uniforms and lighting.
// Mirrors FrameUniforms in Renderer3D.cpp.
const int MAX_LIGHTS = 64;

layout(set = 1, binding = 0) uniform Frame {
    mat4 viewProj;
    mat4 shadowViewProj;
    vec4 sunDir;         // xyz toward the sun
    vec4 sunColor;       // linear, intensity applied; w = shadow strength
    vec4 ambientSky;     // linear; w = distance fog start
    vec4 ambientGround;  // linear; w = distance fog end (0 = off)
    vec4 fogColor;       // linear; w = depth (0 = off)
    vec4 band;           // bands, softness, dither, fog top
    vec4 origin;         // xy = dither pattern origin (scene pixels), z = lights, w = 1 / shadow map size
    vec4 eye;            // xyz = where the camera stands, w = 1 if there's ambient occlusion
    vec4 clearTo;        // xyz = what must stay in sight, w = how wide around it (0 = off)
    vec4 toward;         // xyz = toward the viewer, if orthographic (w = 1)
    vec4 rim;            // linear, intensity applied; w = how far in from the edge it reaches
    vec4 lightPos[MAX_LIGHTS];    // w = radius
    vec4 lightColor[MAX_LIGHTS];  // linear, intensity applied
} frame;
layout(set = 1, binding = 1) uniform sampler2DShadow shadowMap;

vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }

// 4x4 ordered dither, 0..1, fixed to the world rather than the screen.
float bayer(vec2 pixel) {
    ivec2 p = ivec2(floor(pixel - frame.origin.xy)) & 3;
    int x = p.x ^ p.y;
    int v = ((x & 1) << 3) | ((p.y & 1) << 2) | (x & 2) | ((p.y & 2) >> 1);
    return (float(v) + 0.5) / 16.0;
}

float sunShadow(vec3 world, vec3 n) {
    if (frame.sunColor.w <= 0.0) return 1.0;
    vec3 p = (frame.shadowViewProj * vec4(world + n * 0.04, 1.0)).xyz;
    vec2 uv = p.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || p.z > 1.0) return 1.0;
    float t = frame.origin.w, lit = 0.0;
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) lit += texture(shadowMap, vec3(uv + (vec2(x, y) - 0.5) * t, p.z));
    return mix(1.0, lit * 0.25, frame.sunColor.w);
}

// Direct light, before banding.
vec3 directLight(vec3 world, vec3 n) {
    vec3 sum = frame.sunColor.rgb * max(dot(n, frame.sunDir.xyz), 0.0);
    if (dot(sum, vec3(1.0)) > 0.0) sum *= sunShadow(world, n);
    int count = int(frame.origin.z);
    for (int i = 0; i < count; ++i) {
        vec3 d = frame.lightPos[i].xyz - world;
        float r = frame.lightPos[i].w, q = dot(d, d) / (r * r);
        if (q >= 1.0) continue;
        float fall = (1.0 - q) * (1.0 - q);
        // Wrapped a little, so a torch still reaches faces turned half away.
        float facing = max(dot(n, d * inversesqrt(max(dot(d, d), 1e-4))) * 0.8 + 0.2, 0.0);
        sum += frame.lightColor[i].rgb * (fall * facing);
    }
    return sum;
}

vec3 banded(vec3 light, vec2 pixel) {
    float n = frame.band.x;
    float lum = max(light.r, max(light.g, light.b));
    if (n < 1.0 || lum <= 1e-4) return light;
    // Steps even to the eye, not in linear light.
    float x = sqrt(lum) * n + 0.5 + (bayer(pixel) - 0.5) * frame.band.z;
    float f = floor(x), step_ = f + smoothstep(1.0 - max(frame.band.y, 1e-3), 1.0, x - f);
    float level = step_ / n;
    return light * (level * level / lum);
}

// Light catching a surface's edge as seen from here, most of it from above.
vec3 rimLight(vec3 world, vec3 n, vec3 albedo, float strength, vec2 pixel) {
    if (strength <= 0.0 || frame.rim.w <= 0.0) return vec3(0.0);
    vec3 toEye = frame.toward.w > 0.5 ? frame.toward.xyz : normalize(frame.eye.xyz - world);
    float x = clamp((1.0 - max(dot(n, toEye), 0.0) - (1.0 - frame.rim.w)) / frame.rim.w, 0.0, 1.0);
    if (frame.band.x >= 1.0) x = clamp(floor(x * 2.0 + 0.5 + (bayer(pixel) - 0.5) * frame.band.z) * 0.5, 0.0, 1.0);  // two flat steps
    else x *= x;
    return frame.rim.rgb * mix(albedo, vec3(1.0), 0.25) * (x * strength * (n.y * 0.4 + 0.6));
}

vec3 ambientLight(vec3 n) { return mix(frame.ambientGround.rgb, frame.ambientSky.rgb, n.y * 0.5 + 0.5); }

// 0..1 lost in the distance.
float farAway(vec3 world) {
    if (frame.ambientGround.w <= 0.0) return 0.0;
    return smoothstep(frame.ambientSky.w, frame.ambientGround.w, distance(world, frame.eye.xyz));
}
vec3 fogged(vec3 color, vec3 world) {
    if (frame.fogColor.w > 0.0) color = mix(color, frame.fogColor.rgb, smoothstep(0.0, 1.0, (frame.band.w - world.y) / frame.fogColor.w));
    return mix(color, frame.fogColor.rgb, farAway(world));
}

// How much of a pixel's light is ambient: what occlusion may take from it.
float ambientShare(vec3 ambient, vec3 all, vec3 world) {
    if (frame.eye.w <= 0.0) return 0.0;
    const vec3 eyes = vec3(0.2126, 0.7152, 0.0722);
    float clear = 1.0 - farAway(world);
    if (frame.fogColor.w > 0.0) clear *= 1.0 - smoothstep(0.0, 1.0, (frame.band.w - world.y) / frame.fogColor.w);
    return clamp(dot(ambient, eyes) * clear / max(dot(all, eyes), 1e-5), 0.0, 1.0);
}

// 0..1 of a surface kept: what stands between the eye and `clearTo`, or right
// against the lens, dissolves.
float inTheWay(vec3 world) {
    if (frame.clearTo.w <= 0.0) return 1.0;
    vec3 line = frame.clearTo.xyz - frame.eye.xyz, p = world - frame.eye.xyz;
    float len = max(length(line), 1e-3), t = dot(p, line) / len;
    float lens = smoothstep(0.6, 1.3, length(p));
    if (t > len) return lens;
    float wide = frame.clearTo.w * max(t / len, 0.15), off = length(p - line * (t / len));
    return min(lens, max(smoothstep(0.65, 1.0, off / wide), smoothstep(len - 1.1, len - 0.7, t)));
}

// Unit vector -> 0..1 squared (octahedral), leaving two channels for the rest.
vec2 packNormal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 o = n.y >= 0.0 ? n.xz : (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return o * 0.5 + 0.5;
}
