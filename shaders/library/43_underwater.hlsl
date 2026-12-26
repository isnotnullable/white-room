// Underwater: shafts of light, nets of light on the sand, and rising bubbles.

uniform float  Speed   < label = "Speed"; min = 0; max = 2; > = 0.6;
uniform float  Rays    < label = "Light shafts"; min = 0; max = 2; > = 1;
uniform float  Net     < label = "Light on the sand"; min = 0; max = 2; > = 1;
uniform float  Bubbles < label = "Bubbles"; min = 0; max = 1; > = 0.4;
uniform float3 Water   < type = "color"; label = "Water colour"; > = { 0.01, 0.22, 0.32 };

// The bright lines that waves focus on the floor: the edges between drifting cells.
float net(float2 p, float t) {
    float2 i = floor(p), f = frac(p);
    float one = 8.0, two = 8.0;
    [unroll] for (int y = -1; y <= 1; y++)
        [unroll] for (int x = -1; x <= 1; x++) {
            float2 o = float2(x, y);
            float2 h = float2(hash21(i + o), hash21(i + o + 19.0));
            float2 at = o + 0.5 + 0.4 * sin(t + h * 6.283) - f;
            float d = dot(at, at);
            if (d < one) { two = one; one = d; }
            else if (d < two) two = d;
        }
    return pow(saturate(1.0 - (sqrt(two) - sqrt(one)) * 2.2), 5.0);
}

float4 image(float2 uv, float4 colour) {
    float x = (uv.x - 0.5) * TextureSize.x * TextureSize.w;
    float t = Time * Speed;
    float3 col = lerp(Water * 2.6 + 0.04, Water * 0.12, smoothstep(0.0, 0.85, uv.y));
    float a = (x - 0.15) / (uv.y + 0.55);
    float shaft = noise(float2(a * 11.0 + t * 0.4, 1.0)) * noise(float2(a * 23.0 - t * 0.7, 5.0));
    col += float3(0.35, 0.75, 0.7) * pow(shaft, 1.6) * Rays * smoothstep(1.0, 0.1, uv.y) * 1.1;
    float floor_ = 0.72 + fbm(float2(x * 3.0, 0.0)) * 0.08;
    if (uv.y > floor_) {
        float deep = (uv.y - floor_) / (1.0 - floor_);
        float z = 1.0 / (deep * 0.8 + 0.18);
        float2 p = float2(x * z, z) * 3.0;
        float3 sand = float3(0.35, 0.27, 0.13) * (0.55 + 0.7 * fbm(p * 4.0));
        sand += float3(0.7, 0.9, 0.8) * net(p + fbm(p * 0.7 + t * 0.2) * 0.8, t) * Net * 0.45;
        col = lerp(col, lerp(sand * (Water * 2.0 + 0.45), col, saturate(z * 0.16 - 0.1)), smoothstep(floor_, floor_ + 0.02, uv.y));
    }
    [unroll] for (int i = 0; i < 2; i++) {
        float2 p = float2(x, uv.y) * (13.0 + i * 11.0);
        p.y += t * (1.6 + i);
        p.x += sin(p.y * 1.3 + i) * 0.25 + i * 5.0;
        float2 cell = floor(p), f = frac(p) - 0.5;
        float2 d = f - (float2(hash21(cell + 1.0), hash21(cell + 2.0)) - 0.5) * 0.4;
        float r = 0.07 + 0.13 * hash21(cell + 3.0);
        float on = step(1.0 - Bubbles * 0.3, hash21(cell + 4.0));
        float ring = smoothstep(0.03, 0.0, abs(length(d) - r)) * 0.6 + smoothstep(r * 0.35, 0.0, length(d + r * 0.4));
        col += float3(0.6, 0.85, 0.9) * ring * on * 0.6;
    }
    return float4(1.0 - exp(-col * 1.4), 1.0);
}
