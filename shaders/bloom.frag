#version 450
// Bloom, one step of it: what's bright in the scene, halved over and over, then
// added up again from the smallest (see Renderer3D::recordBloom).
layout(set = 0, binding = 0) uniform sampler2D source;
layout(push_constant) uniform Push {
    vec2 size;        // the target's, in pixels
    float step_;      // 0 = pick out what's bright, 1 = halve, 2 = double
    float threshold;  // (picking) brighter than this
    float share;      // (doubling) how much of the wider glow is added
} pc;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 uv = gl_FragCoord.xy / pc.size, t = 1.0 / vec2(textureSize(source, 0));
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    if (pc.step_ < 1.5) {
        // Enough points, two texels apart, to miss nothing however much smaller the target is.
        int n = clamp(int(ceil(1.0 / (t.y * pc.size.y * 2.0) - 0.01)) + (pc.step_ < 0.5 ? 0 : 1), 2, 8);
        for (int i = 0; i < n * n; ++i) {
            vec3 c = texture(source, uv + (vec2(i % n, i / n) * 2.0 - float(n - 1)) * t).rgb;
            float w = 1.0;
            if (pc.step_ < 0.5) {
                c = min(c, vec3(8.0));
                float peak = max(c.r, max(c.g, c.b)), knee = clamp(peak - pc.threshold + 0.1, 0.0, 0.2);
                c *= max(knee * knee * 2.5, peak - pc.threshold) / max(peak, 1e-4);
                w = 1.0 / (1.0 + peak);  // one hot pixel doesn't flicker the whole glow
            }
            sum += c * w;
            weights += w;
        }
        outColor = vec4(sum / weights, 1.0);
        return;
    }
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float w = float((2 - abs(x)) * (2 - abs(y)));
            sum += texture(source, uv + vec2(x, y) * t).rgb * w;
            weights += w;
        }
    outColor = vec4(sum / weights, pc.share);
}
