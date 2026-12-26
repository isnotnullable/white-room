// Star: a boiling surface with dark spots and a glowing edge. Choose the sphere.

uniform float3 Hot    < type = "color"; label = "Hot colour"; > = { 1.0, 0.62, 0.12 };
uniform float3 Cool   < type = "color"; label = "Cool colour"; > = { 0.55, 0.06, 0.0 };
uniform float  Speed  < label = "Speed"; min = 0; max = 2; > = 0.4;
uniform float  Grain  < label = "Grain size"; min = 3; max = 30; > = 12;
uniform float  Spots  < label = "Spots"; min = 0; max = 1; > = 0.5;
uniform float  Power  < label = "Brightness"; min = 0.3; max = 4; > = 1.5;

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
    float3 p = spin(normalize(s.position), Time * Speed * 0.15);
    float t = Time * Speed;
    float3 flow = float3(fbm3(p * 3.0 + t * 0.2), fbm3(p * 3.0 + 7.0), fbm3(p * 3.0 + 13.0 - t * 0.2));
    float grain = fbm3(p * Grain + flow * 4.0 + float3(0.0, t, 0.0));
    float large = fbm3(p * 2.5 + flow * 2.0);
    float heat = saturate(grain * 1.9 - 0.45 + (large - 0.5));
    float3 col = lerp(Cool, Hot, heat) + float3(1.0, 0.85, 0.45) * pow(heat, 4.0);
    float spot = smoothstep(0.66, 0.76, fbm3(p * 3.2 + 31.0 + flow * 0.6)) * Spots;
    col *= 1.0 - spot * 0.85;
    // Darker towards the edge, then a bright ring of thin gas.
    float facing = saturate(dot(normalize(s.meshNormal), s.view));
    col *= 0.35 + 0.65 * sqrt(facing);
    col += Hot * pow(1.0 - facing, 3.0) * (0.6 + 1.6 * fbm3(p * 9.0 - p * t * 0.6));
    return float4(col * Power, 1.0);
}
