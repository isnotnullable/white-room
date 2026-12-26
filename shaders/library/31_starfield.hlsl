// Starfield: layers of twinkling stars that drift at different speeds.

uniform float Density < label = "Stars"; min = 0; max = 1; > = 0.45;
uniform float Speed   < label = "Drift"; min = 0; max = 2; > = 0.3;
uniform float Twinkle < label = "Twinkle"; min = 0; max = 1; > = 0.6;
uniform float Spikes  < label = "Spikes"; min = 0; max = 1; > = 0.5;
uniform float Milky   < label = "Milky way"; min = 0; max = 2; > = 1;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, 1.0);
    float3 col = float3(0.0005, 0.001, 0.003);
    float across = xy.y + xy.x * 0.45;
    float band = exp(-across * across * 18.0);
    float dust = fbm(xy * 7.0 + fbm(xy * 13.0));
    col += Milky * band * (pow(fbm(xy * 3.0 + 4.0), 2.0) * float3(0.10, 0.075, 0.13) + 0.006) * smoothstep(0.75, 0.35, dust);
    [unroll] for (int layer = 0; layer < 4; layer++) {
        float near = (layer + 1.0) / 4.0;
        float2 p = xy * (60.0 - layer * 13.0) + float2(Time * Speed * near * near * 2.0, layer * 31.7);
        float2 cell = floor(p), f = frac(p) - 0.5;
        float2 at = (float2(hash21(cell + 1.3), hash21(cell + 5.9)) - 0.5) * 0.6;
        float one = hash21(cell + 9.1);
        if (one > 1.0 - Density * (0.35 + band * 0.4)) {
            float2 d = f - at;
            float size = pow(hash21(cell + 2.2), 6.0);
            float glow = (0.0012 + size * 0.004) / (dot(d, d) + 0.0015);
            float cross_ = size * Spikes * (exp(-abs(d.x) * 90.0 - abs(d.y) * 9.0) + exp(-abs(d.y) * 90.0 - abs(d.x) * 9.0));
            float blink = 1.0 - Twinkle * 0.7 * (0.5 + 0.5 * sin(Time * (1.0 + 4.0 * hash21(cell)) + one * 40.0));
            float3 tint = lerp(float3(1.0, 0.62, 0.38), float3(0.55, 0.72, 1.0), hash21(cell + 4.4));
            tint = lerp(tint, float3(1.0, 1.0, 1.0), 0.45);
            col += tint * (glow * 0.35 + cross_ * 2.0) * blink * near * smoothstep(0.5, 0.2, length(f));
        }
    }
    return float4(1.0 - exp(-col * 1.6), 1.0);
}
