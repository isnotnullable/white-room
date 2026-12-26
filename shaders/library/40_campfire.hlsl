// Campfire: flames that rise and break apart, sparks, and crossed logs.

uniform float Height < label = "Flame height"; min = 0.3; max = 1.5; > = 0.9;
uniform float Width  < label = "Width"; min = 0.3; max = 2; > = 1;
uniform float Speed  < label = "Speed"; min = 0; max = 3; > = 1.2;
uniform float Sparks < label = "Sparks"; min = 0; max = 1; > = 0.6;

float log_(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    return length(pa - ba * saturate(dot(pa, ba) / dot(ba, ba)));
}

float4 image(float2 uv, float4 colour) {
    float x = (uv.x - 0.5) * TextureSize.x * TextureSize.w;
    float y = 1.0 - uv.y - 0.16;
    float t = Time * Speed;
    float2 p = float2(x * 5.0, y * 3.2 - t * 2.2);
    float swirl = fbm(p * 1.6 + float2(0.0, -t));
    float n = fbm(p + swirl * 1.4);
    float up = y / Height;
    float bend = (fbm(float2(y * 3.0 - t * 1.7, 3.0)) - 0.5) * 0.22 * saturate(up * 2.0);
    float shape = 1.0 - abs(x + bend) / (0.24 * Width * saturate(1.0 - up * 0.85) + 0.001);
    float body = shape + (n - 0.55) * (0.8 + up * 2.6) - saturate(up) * 0.35;
    body *= smoothstep(-0.05, 0.06, y) * smoothstep(1.2, 0.7, up);
    float3 col = float3(0.001, 0.001, 0.004);
    col += float3(1.0, 0.32, 0.05) * exp(-length(float2(x, y - 0.15)) * 3.2) * (0.05 + 0.025 * noise(float2(t * 5.0, 1.0)));
    col = lerp(col, float3(0.85, 0.07, 0.0), smoothstep(0.0, 0.25, body));
    col = lerp(col, float3(1.5, 0.45, 0.02), smoothstep(0.2, 0.55, body));
    col = lerp(col, float3(2.6, 1.6, 0.35), smoothstep(0.5, 0.95, body) * saturate(1.3 - up * 1.6));
    [unroll] for (int i = 0; i < 2; i++) {
        float2 q = float2(x * (24.0 + i * 13.0), y * (16.0 + i * 9.0) - t * (6.0 + i * 3.0));
        q.x += sin(q.y * 0.6 + i * 2.0) * 0.8;
        float2 cell = floor(q), f = frac(q) - 0.5;
        float on = step(1.0 - Sparks * 0.14, hash21(cell + i * 40.0));
        float where = exp(-x * x / (0.03 * Width * (1.0 + up))) * smoothstep(1.6, 0.3, up) * step(0.05, y);
        col += float3(2.5, 0.9, 0.15) * on * where * exp(-dot(f, f) * 26.0);
    }
    float2 at = float2(x, y);
    float d = min(log_(at, float2(-0.3, -0.07), float2(0.24, 0.03)), log_(at, float2(0.3, -0.07), float2(-0.24, 0.03)));
    float wood = smoothstep(0.047, 0.042, d);
    float bark = fbm(at * float2(30.0, 60.0));
    float embers = pow(saturate(fbm(at * 28.0 + t * 0.15) * 1.8 - 0.7), 2.0) * exp(-x * x * 18.0);
    col = lerp(col, float3(0.025, 0.012, 0.006) * (0.3 + bark * 2.0) + float3(2.5, 0.4, 0.02) * embers, wood);
    return float4(1.0 - exp(-col * 1.3), 1.0);
}
