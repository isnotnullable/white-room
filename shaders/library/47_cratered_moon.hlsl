// Cratered moon: craters of several sizes, lit by the scene. Choose the sphere.

uniform float3 Rock   < type = "color"; label = "Rock colour"; > = { 0.30, 0.29, 0.28 };
uniform float  Amount < label = "Craters"; min = 0; max = 1; > = 0.6;
uniform float  Depth  < label = "Depth"; min = 0; max = 3; > = 1;
uniform float  Seas   < label = "Dark plains"; min = 0; max = 1; > = 0.6;
uniform float  Seed   < label = "Seed"; min = 0; max = 40; > = 9;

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

// The height at a place: a bowl and a rim around points scattered in a grid.
float craters(float3 p) {
    float h = 0.0, scale = 2.5;
    [unroll] for (int layer = 0; layer < 3; layer++) {
        float3 q = p * scale + Seed + layer * 11.0;
        float3 i = floor(q), f = frac(q);
        [unroll] for (int k = 0; k < 8; k++) {
            float3 o = float3(k & 1, (k >> 1) & 1, (k >> 2) & 1) + step(0.5, f) - 1.0;
            float3 c = i + o;
            if (hash31(c + 3.0) > Amount) continue;
            float3 at = o + 0.2 + 0.6 * float3(hash31(c), hash31(c + 1.0), hash31(c + 2.0));
            float r = 0.18 + 0.32 * hash31(c + 4.0);
            float d = length(f - at) / r;
            float bowl = min(d * d - 1.0, 0.0) * 0.8;
            float rim = 0.35 * exp(-(d - 1.0) * (d - 1.0) * 14.0);
            h += (bowl + rim) * r / scale;
        }
        scale *= 2.7;
    }
    return h + (fbm3(p * 9.0) - 0.5) * 0.03;
}

float4 surface(Surface s) {
    float3 m = normalize(s.meshNormal);
    float3 p = normalize(s.position);
    float3 a = normalize(cross(p, abs(p.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
    float3 b = cross(p, a);
    float e = 0.004, h = craters(p);
    float3 slope = a * (craters(p + a * e) - h) / e + b * (craters(p + b * e) - h) / e;
    s.normal = normalize(m - slope * Depth);
    float plain = smoothstep(0.48, 0.6, fbm3(p * 1.6 + Seed + 5.0)) * Seas;
    s.colour = Rock * (0.65 + 0.7 * fbm3(p * 5.0 + 30.0)) * (1.0 - plain * 0.55) * (1.0 + h * 2.0);
    s.roughness = 0.95;
    s.metallic = 0.0;
    s.occlusion = 1.0;
    float3 lit = lightOne(s, LightDirection, LightColour * LightStrength) * saturate(dot(m, LightDirection) * 6.0);
    return float4(lit + s.colour * 0.015, 1.0);
}
