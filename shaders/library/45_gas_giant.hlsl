// Gas giant: bands of cloud that swirl, and one great storm. Choose the sphere.

uniform float  Speed  < label = "Speed"; min = 0; max = 2; > = 0.5;
uniform float  Bands  < label = "Bands"; min = 2; max = 20; > = 9;
uniform float  Churn  < label = "Turbulence"; min = 0; max = 1; > = 0.45;
uniform float  Storm  < label = "Storm size"; min = 0; max = 0.6; > = 0.24;
uniform float3 Light1 < type = "color"; label = "Light bands"; > = { 0.72, 0.58, 0.40 };
uniform float3 Dark1  < type = "color"; label = "Dark bands"; > = { 0.30, 0.13, 0.06 };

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
    float3 n = normalize(s.position);
    float3 p = spin(n, Time * Speed * 0.12);
    float3 eye = normalize(float3(0.55, -0.32, 0.77));
    float3 off = p - eye;
    off.y *= 1.8;
    float near = length(off) / max(Storm, 0.001);
    if (near < 1.6) p = spin(p, (1.6 - near) * (1.6 - near) * sin(Time * Speed * 0.3 + 1.5) * 1.2);
    float warp = fbm3(p * float3(2.5, 7.0, 2.5) + fbm3(p * 6.0) * 2.0) - 0.5;
    float lat = p.y + warp * Churn * 0.35;
    float band = noise(float2(lat * Bands, 3.0)) * 0.7 + noise(float2(lat * Bands * 3.1, 9.0)) * 0.3;
    float3 col = lerp(Dark1, Light1, smoothstep(0.25, 0.75, band));
    col *= 0.8 + 0.4 * fbm3(p * float3(5.0, 26.0, 5.0) + warp * 3.0);
    float storm = smoothstep(1.1, 0.5, near);
    float rings = fbm3(off * 14.0 + near * 6.0);
    col = lerp(col, float3(0.55, 0.14, 0.05) * (0.6 + rings), storm);
    col = lerp(col, float3(0.25, 0.30, 0.36), smoothstep(0.6, 0.95, abs(n.y)));
    float3 m = normalize(s.meshNormal);
    float day = saturate(dot(m, LightDirection) * 0.9 + 0.1);
    float facing = saturate(dot(m, s.view));
    float3 lit = col * LightColour * LightStrength * day * (0.45 + 0.55 * facing);
    lit += float3(0.45, 0.55, 0.8) * pow(1.0 - facing, 3.0) * day * 0.8;
    return float4(lit + col * 0.012, 1.0);
}
