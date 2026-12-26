// Explosion: a fireball that swells, cools into smoke and throws out burning pieces.

uniform float  Speed < label = "Speed"; min = 0.1; max = 2; > = 0.5;
uniform float  Size < label = "Size"; min = 0.3; max = 1.6; > = 1;
uniform float  Debris < label = "Pieces"; min = 0; max = 1; > = 0.7;
uniform float  Smoke < label = "Smoke"; min = 0; max = 1.5; > = 1;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float run = floor(t), age = frac(t);
    float2 p = xy / Size;
    float r = length(p);
    float grow = 0.06 + 0.34 * (1.0 - exp(-age * 6.0)) + age * 0.08;
    float2 flow = p * (1.0 - age * 0.35) * 7.0 + run * 9.0;
    float warp = fbm(flow + fbm(flow * 1.7 - age * 2.0) * 1.8);
    float ball = saturate((grow - r + (warp - 0.5) * 0.3) / 0.09);
    float heat = saturate((1.0 - r / grow) * 0.9 + (warp - 0.5) * 2.2 + 0.65 - age * 1.6);
    float3 fire = lerp(float3(0.25, 0.015, 0.0), float3(1.4, 0.28, 0.01), smoothstep(0.1, 0.5, heat));
    fire = lerp(fire, float3(2.6, 1.6, 0.35), smoothstep(0.55, 0.9, heat));
    float3 soot = float3(0.035, 0.028, 0.025) * (0.5 + warp * 1.6) * Smoke;
    float3 body = lerp(soot, fire, smoothstep(0.02, 0.3, heat));
    float3 col = body * ball * (1.0 - smoothstep(0.65, 1.0, age));
    col += float3(1.0, 0.45, 0.1) * 0.01 / (r * r + 0.03) * exp(-age * 5.0);
    col += float3(1.0, 0.95, 0.85) * exp(-age * 30.0) * 1.5 * exp(-r * 3.0);
    [loop] for (int i = 0; i < 36; i++) {
        if (i >= (int)(Debris * 36.0)) break;
        float2 seed = float2(run, i * 7.3);
        float a = hash21(seed) * 2.0 * PI, fast = 0.25 + hash21(seed + 2.0) * 0.6;
        float2 dir = float2(cos(a), sin(a));
        float2 q = p - dir * fast * (1.0 - exp(-age * 3.5)) - float2(0.0, -0.25 * age * age);
        float h = clamp(dot(q, dir), -0.09 * (1.0 - age), 0.0);
        float2 e = q - dir * h;
        col += float3(1.3, 0.5, 0.08) * (1.0 - age) * (1.0 - age) * 0.000016 / (dot(e, e) + 0.000008);
    }
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
