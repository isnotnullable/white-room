// Nebula: folded clouds of glowing gas, with dark dust in front.

uniform float  Zoom  < label = "Zoom"; min = 0.5; max = 6; > = 2.2;
uniform float  Speed < label = "Speed"; min = 0; max = 1; > = 0.12;
uniform float  Seed  < label = "Seed"; min = 0; max = 50; > = 7;
uniform float  Dust  < label = "Dust"; min = 0; max = 1.5; > = 0.9;
uniform float3 Glow1 < type = "color"; label = "First gas"; > = { 0.55, 0.04, 0.16 };
uniform float3 Glow2 < type = "color"; label = "Second gas"; > = { 0.02, 0.25, 0.45 };

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, 1.0);
    float2 p = xy * Zoom + Seed;
    float t = Time * Speed;
    float2 fold = float2(fbm(p + t * 0.3), fbm(p + 5.2 - t * 0.2));
    float2 fold2 = float2(fbm(p + 4.0 * fold + 1.7), fbm(p + 4.0 * fold + 9.2 + t * 0.15));
    float gas = fbm(p + 3.0 * fold2);
    float3 col = float3(0.003, 0.004, 0.012);
    col += Glow1 * pow(saturate(gas * 1.6 - 0.35), 2.0) * 3.0 * smoothstep(0.2, 0.8, fold.x);
    col += Glow2 * pow(saturate(fold2.y * 1.6 - 0.45), 2.0) * 3.5;
    float core = pow(saturate(gas * fold2.x * 2.6 - 0.45), 3.0);
    col += float3(1.0, 0.75, 0.5) * core * 2.5;
    float dust = smoothstep(0.45, 0.75, fbm(p * 1.8 + 2.5 * fold2.yx + 20.0));
    col *= 1.0 - saturate(dust * Dust) * 0.85;
    float2 s = xy * 90.0;
    float2 cell = floor(s), f = frac(s) - 0.5;
    float one = hash21(cell + Seed);
    float star = step(0.93, one) * exp(-dot(f, f) * 40.0) * (0.3 + pow(hash21(cell + 3.0), 4.0) * 3.0);
    col += star * (1.0 - dust * 0.8);
    return float4(1.0 - exp(-col * 1.5), 1.0);
}
