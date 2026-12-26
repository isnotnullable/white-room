// Hyperspace: stars stretched into streaks that rush past.

uniform float  Speed   < label = "Speed"; min = 0; max = 3; > = 0.8;
uniform float  Stretch < label = "Stretch"; min = 0.02; max = 1; > = 0.35;
uniform float  Amount  < label = "Stars"; min = 0; max = 1; > = 0.6;
uniform float  Core    < label = "Light ahead"; min = 0; max = 2; > = 1;
uniform float3 Tint    < type = "color"; label = "Colour"; > = { 0.25, 0.5, 1.0 };

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, 1.0);
    float r = max(length(xy), 1e-4);
    float turn = atan2(xy.y, xy.x) / (2.0 * PI) + 0.5;
    float3 col = float3(0.0005, 0.001, 0.004);
    [unroll] for (int layer = 0; layer < 3; layer++) {
        float lanes = 90.0 + layer * 70.0;
        float lane = floor(turn * lanes);
        float one = hash21(float2(lane, layer * 17.0 + 1.0));
        float side = abs(frac(turn * lanes) - 0.5) * 2.0;
        // Depth along the lane: far things crowd in the middle.
        float z = 0.25 / r + Time * Speed * (1.0 + one) + one * 9.0;
        float bit = floor(z), f = frac(z);
        float on = step(1.0 - Amount * 0.7, hash21(float2(lane, bit + layer * 101.0)));
        float streak = smoothstep(0.0, 0.1, f) * smoothstep(0.1 + Stretch * 0.89, 0.1, f);
        float thin = smoothstep(0.9, 0.0, side);
        float3 tint = lerp(Tint, float3(1.0, 1.0, 1.0), hash21(float2(bit, lane)) * 0.8);
        col += tint * on * streak * thin * smoothstep(0.02, 0.45, r) * 1.6;
    }
    float swirl = fbm(float2(cos(turn * 2.0 * PI), sin(turn * 2.0 * PI)) * 4.0 + float2(0.25 / r - Time * Speed, 0.0));
    col += Tint * pow(swirl, 4.0) * 0.25 * smoothstep(0.02, 0.3, r);
    col += Core * lerp(Tint, float3(1.0, 1.0, 1.0), 0.6) * (0.012 / (r + 0.015)) * (1.0 - smoothstep(0.1, 0.6, r));
    return float4(1.0 - exp(-col * 1.4), 1.0);
}
