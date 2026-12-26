// Plasma orb: threads of electricity wandering inside glass. Choose the sphere.

uniform float3 Arc    < type = "color"; label = "Arc colour"; > = { 0.55, 0.15, 1.0 };
uniform float  Speed  < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Threads < label = "Threads"; min = 1; max = 8; > = 3;
uniform float  Power  < label = "Brightness"; min = 0.2; max = 4; > = 1.3;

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
    float3 n = normalize(s.meshNormal);
    float3 ray = -s.view;
    float t = Time * Speed;
    // Walk through the ball and collect the light of the threads on the way.
    float radius = max(length(s.position), 0.001);
    float3 p = s.position / radius;
    float span = max(-2.0 * dot(p, ray), 0.0);
    float3 col = float3(0.0, 0.0, 0.0);
    [loop] for (int i = 0; i < 32; i++) {
        float3 q = p + ray * span * (i + 0.5) / 32.0;
        float r = length(q);
        float3 d = q / max(r, 0.001);
        float3 wander = float3(noise3(q * 3.0 + t), noise3(q * 3.0 + 9.0 - t), noise3(q * 3.0 + 17.0 + t * 0.7)) - 0.5;
        float3 w = normalize(d + wander * 0.7 * smoothstep(0.0, 0.5, r));
        float a = noise3(w * Threads + float3(0.0, t * 0.4, 0.0));
        float b = noise3(w * Threads + 23.0 - t * 0.3);
        float thread = 0.0016 / (abs(a - 0.5) * abs(a - 0.5) + abs(b - 0.5) * abs(b - 0.5) + 0.0016);
        col += Arc * pow(thread, 1.5) * smoothstep(1.0, 0.85, r) * span / 32.0 * 3.0;
        col += lerp(Arc, float3(1.0, 1.0, 1.0), 0.6) * exp(-r * 11.0) * span / 32.0 * 8.0;
    }
    float rim = pow(1.0 - saturate(dot(n, s.view)), 3.0);
    col = col * Power + Arc * rim * 0.5;
    col += environment(reflect(ray, n), 0.02) * (0.02 + rim * 0.12);
    return float4(col, 1.0);
}
