// Hologram: a see-through projection with scan lines and glitches. Works on any model.

uniform float3 Tint   < type = "color"; label = "Colour"; > = { 0.05, 0.75, 1.0 };
uniform float  Speed  < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Lines  < label = "Scan lines"; min = 10; max = 200; > = 60;
uniform float  Glitch < label = "Glitches"; min = 0; max = 1; > = 0.4;
uniform float  Grid   < label = "Grid"; min = 0; max = 1; > = 0.6;

// Noise over a volume, so that it has no seam on a ball.
float hash31(float3 p) { p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419)); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise3(float3 p) {
    float3 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = lerp(lerp(hash31(i), hash31(i + float3(1, 0, 0)), f.x), lerp(hash31(i + float3(0, 1, 0)), hash31(i + float3(1, 1, 0)), f.x), f.y);
    float b = lerp(lerp(hash31(i + float3(0, 0, 1)), hash31(i + float3(1, 0, 1)), f.x), lerp(hash31(i + float3(0, 1, 1)), hash31(i + float3(1, 1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}
float fbm3(float3 p) {
    float v = 0.0, a = 0.5;
    [unroll] for (int i = 0; i < 5; i++) { v += a * noise3(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return v / 0.96875;
}
float3 spin(float3 p, float a) { float s = sin(a), c = cos(a); return float3(c * p.x + s * p.z, p.y, c * p.z - s * p.x); }

float4 surface(Surface s) {
    float t = Time * Speed;
    float3 p = s.position;
    float slice = floor(p.y * 14.0);
    float jump = step(1.0 - Glitch * 0.25, hash21(float2(slice, floor(t * 9.0))));
    float x = p.x + jump * (hash21(float2(slice, 3.0)) - 0.5) * 0.4;
    float scan = 0.55 + 0.45 * sin((p.y * Lines - t * 8.0));
    float sweep = exp(-abs(frac(p.y * 0.35 - t * 0.25) - 0.5) * 30.0);
    float3 g = abs(frac(float3(x, p.y, p.z) * 6.0) - 0.5);
    float grid = smoothstep(0.47, 0.5, max(g.x, max(g.y, g.z))) * Grid;
    float facing = saturate(abs(dot(normalize(s.meshNormal), s.view)));
    float rim = pow(1.0 - facing, 2.0);
    float flicker = 0.85 + 0.15 * noise(float2(t * 20.0, 0.0));
    float glow = (0.08 + rim * 1.6 + grid * 0.7) * (0.45 + 0.55 * scan) + sweep * 0.9;
    float3 col = Tint * glow * flicker * (1.0 + jump * 0.8);
    col += float3(1.0, 1.0, 1.0) * pow(rim, 3.0) * 0.6;
    return float4(col + Tint * 0.012, 1.0);
}
