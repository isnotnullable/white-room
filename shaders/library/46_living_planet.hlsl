// Living planet: seas, land, drifting clouds, city lights at night. Choose the sphere.

uniform float Speed  < label = "Speed"; min = 0; max = 2; > = 0.3;
uniform float Seed   < label = "Seed"; min = 0; max = 40; > = 4;
uniform float Sea    < label = "Sea level"; min = 0.3; max = 0.7; > = 0.52;
uniform float Clouds < label = "Clouds"; min = 0; max = 1; > = 0.55;
uniform float Cities < label = "City lights"; min = 0; max = 3; > = 1;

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
    float3 m = normalize(s.meshNormal);
    float3 p = spin(normalize(s.position), Time * Speed * 0.1);
    float h = fbm3(p * 2.2 + Seed + fbm3(p * 5.0) * 0.8 - 0.4);
    float land = smoothstep(Sea, Sea + 0.008, h);
    float up = saturate((h - Sea) * 6.0);
    float dry = smoothstep(0.45, 0.65, fbm3(p * 3.0 + 20.0));
    float3 ground = lerp(float3(0.03, 0.12, 0.025), float3(0.35, 0.23, 0.09), dry);
    ground = lerp(ground, float3(0.16, 0.12, 0.09), smoothstep(0.3, 0.7, up));
    ground *= 0.7 + 0.6 * fbm3(p * 24.0);
    float3 water = lerp(float3(0.02, 0.17, 0.25), float3(0.003, 0.018, 0.08), saturate((Sea - h) * 25.0));
    float3 col = lerp(water, ground, land);
    float ice = smoothstep(0.78, 0.86, abs(p.y) + (fbm3(p * 9.0) - 0.5) * 0.25 + up * 0.1);
    col = lerp(col, float3(0.75, 0.8, 0.85), ice);
    float3 q = spin(p, Time * Speed * 0.05);
    float cloud = smoothstep(0.82 - Clouds * 0.55, 1.02 - Clouds * 0.4, fbm3(q * 3.3 + fbm3(q * 4.0 + Time * Speed * 0.05) * 1.6 + 50.0));
    float sun = dot(m, LightDirection);
    float day = saturate(sun * 1.1 + 0.05);
    float3 light = LightColour * LightStrength;
    float3 lit = lerp(col, float3(0.85, 0.87, 0.9), cloud) * light * day;
    float3 half_ = normalize(LightDirection + s.view);
    lit += light * pow(saturate(dot(m, half_)), 220.0) * (1.0 - land) * (1.0 - cloud) * (1.0 - ice) * day * 0.3;
    float town = step(0.72, noise3(p * 70.0)) * smoothstep(0.5, 0.68, fbm3(p * 8.0 + 70.0)) * land * (1.0 - ice);
    lit += float3(1.6, 0.9, 0.3) * town * Cities * smoothstep(0.05, -0.2, sun) * (1.0 - cloud * 0.8);
    float facing = saturate(dot(m, s.view));
    lit += float3(0.18, 0.38, 0.95) * pow(1.0 - facing, 2.5) * saturate(sun + 0.35) * 1.1;
    return float4(lit, 1.0);
}
