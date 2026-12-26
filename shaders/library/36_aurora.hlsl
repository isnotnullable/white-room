// Aurora: curtains of light above dark hills and a starry sky.

uniform float  Speed    < label = "Speed"; min = 0; max = 2; > = 0.35;
uniform float  Strength < label = "Brightness"; min = 0; max = 3; > = 1.2;
uniform float  Height   < label = "Curtain height"; min = 0.1; max = 0.8; > = 0.38;
uniform float3 Low      < type = "color"; label = "Lower colour"; > = { 0.05, 0.9, 0.35 };
uniform float3 High     < type = "color"; label = "Upper colour"; > = { 0.35, 0.08, 0.6 };

float4 image(float2 uv, float4 colour) {
    float x = (uv.x - 0.5) * TextureSize.x * TextureSize.w;
    float y = 1.0 - uv.y;
    float t = Time * Speed;
    float3 col = lerp(float3(0.003, 0.008, 0.018), float3(0.0004, 0.0008, 0.004), y);
    float2 s = float2(x, y) * 110.0;
    float2 cell = floor(s), f = frac(s) - 0.5;
    col += step(0.95, hash21(cell)) * exp(-dot(f, f) * 40.0) * (0.15 + 0.7 * hash21(cell + 2.0)) * smoothstep(0.2, 0.5, y);
    [unroll] for (int i = 0; i < 3; i++) {
        float k = float(i);
        float wave = x * (1.3 + k * 0.5) + k * 4.0;
        float base = 0.32 + k * 0.13 + (fbm(float2(wave + t * 0.4, k * 3.0 + t * 0.15)) - 0.5) * 0.45;
        float above = y - base;
        float ray = fbm(float2(x * 22.0 + fbm(float2(wave * 2.0, t)) * 9.0, k + t * 0.6));
        float body = smoothstep(-0.015, 0.02, above) * exp(-max(above, 0.0) / (Height * (0.3 + ray * 0.9)));
        float patch_ = smoothstep(0.3, 0.7, fbm(float2(wave * 0.8 - t * 0.5, k * 7.0)));
        float3 tint = lerp(Low, High, saturate(above / Height * 1.3));
        col += tint * body * patch_ * (0.2 + ray * ray * 1.6) * Strength * (0.75 - k * 0.15);
    }
    float hill = 0.10 + fbm(float2(x * 2.2 + 5.0, 1.0)) * 0.22;
    float trees = (1.0 - abs(frac(x * 45.0) - 0.5) * 2.0) * hash21(float2(floor(x * 45.0), 4.0)) * 0.035;
    float ground = smoothstep(hill + trees + 0.003, hill + trees, y);
    col = lerp(col, float3(0.0003, 0.001, 0.0015) + Low * 0.0012 * Strength, ground);
    return float4(1.0 - exp(-col * 1.4), 1.0);
}
