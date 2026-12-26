// Fireworks: rockets climb, burst into sparks, and the sparks fall.

uniform int   Rockets < label = "Rockets"; min = 1; max = 8; > = 5;
uniform int   Sparks  < label = "Sparks each"; min = 10; max = 90; > = 60;
uniform float Size    < label = "Burst size"; min = 0.1; max = 0.6; > = 0.32;
uniform float Speed   < label = "Speed"; min = 0.1; max = 2; > = 0.6;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float3 col = lerp(float3(0.004, 0.004, 0.012), float3(0.0003, 0.0006, 0.003), saturate(xy.y + 0.5));
    [loop] for (int i = 0; i < Rockets; i++) {
        float t = Time * Speed + i * 0.6180339;
        float run = floor(t), age = frac(t);
        float2 seed = float2(run, i * 13.0);
        float2 burst = float2((hash21(seed) - 0.5) * 1.3, hash21(seed + 3.0) * 0.4);
        float3 tint = 0.5 + 0.5 * cos(2.0 * PI * (hash21(seed + 5.0) + float3(0.0, 0.33, 0.67)));
        if (age < 0.25) {
            float k = age / 0.25;
            float2 at = lerp(float2(burst.x * 0.7, -0.55), burst, 1.0 - (1.0 - k) * (1.0 - k));
            float2 d = xy - at;
            col += float3(1.0, 0.7, 0.35) * 0.000012 / (d.x * d.x + d.y * d.y * 0.08 + 0.000004) * step(d.y, 0.01) * exp(min(d.y, 0.0) * 30.0 - d.x * d.x * 900.0);
        } else {
            float k = (age - 0.25) / 0.75;
            float open = 1.0 - pow(1.0 - k, 3.0);
            float fade = (1.0 - k) * (1.0 - k);
            col += tint * fade * 0.02 * exp(-dot(xy - burst, xy - burst) * 40.0) * 1.5;
            if (length(xy - burst) > Size * 1.25 + 0.2) continue;
            [loop] for (int j = 0; j < Sparks; j++) {
                float2 r = float2(hash21(seed + j * 1.7 + 11.0), hash21(seed + j * 2.3 + 23.0));
                float a = r.x * 2.0 * PI, far = Size * sqrt(1.0 - r.y * r.y * 0.85);
                float2 at = burst + float2(cos(a), sin(a)) * far * open - float2(0.0, 0.16 * k * k);
                float2 d = xy - at;
                float blink = 0.7 + 0.3 * sin(Time * 30.0 + j * 4.0);
                col += lerp(tint, float3(1.0, 1.0, 1.0), saturate(1.0 - k * 4.0)) * fade * blink * max(0.000018 / (dot(d, d) + 0.000006) - 0.002, 0.0);
            }
        }
    }
    return float4(1.0 - exp(-col * 1.5), 1.0);
}
