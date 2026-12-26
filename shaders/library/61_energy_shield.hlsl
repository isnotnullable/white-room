// Energy shield: a bubble of hexagons that ripples where it is hit. Choose the sphere.

uniform float3 Shield < type = "color"; label = "Colour"; > = { 0.08, 0.5, 1.0 };
uniform float  Speed  < label = "Hits a second"; min = 0; max = 3; > = 0.8;
uniform float  Cells  < label = "Hexagons"; min = 3; max = 20; > = 9;
uniform float  Power  < label = "Brightness"; min = 0.2; max = 4; > = 1.3;

// Distance to the edge of the nearest hexagon, 0 on the edge.
float hexEdge(float2 p) {
    float2 size = float2(1.0, 1.7320508);
    float2 a = frac(p / size) * size - size * 0.5;
    float2 b = frac((p - size * 0.5) / size) * size - size * 0.5;
    float2 q = abs(dot(a, a) < dot(b, b) ? a : b);
    return 0.5 - max(q.x, q.x * 0.5 + q.y * 0.8660254);
}

float4 surface(Surface s) {
    float3 n = normalize(s.meshNormal);
    float3 p = normalize(s.position);
    float t = Time * Speed;
    // Hexagons laid from three sides and mixed where the sides meet.
    float3 w = pow(abs(p), 8.0);
    w /= w.x + w.y + w.z;
    float3 lines = float3(hexEdge(p.zy * Cells), hexEdge(p.xz * Cells), hexEdge(p.xy * Cells));
    float line_ = dot(w, smoothstep(0.07, 0.0, lines));
    float hit = 0.0, spot = 0.0;
    [unroll] for (int i = 0; i < 3; i++) {
        float k = t + i / 3.0;
        float run = floor(k), age = frac(k);
        float3 at = normalize(float3(hash21(float2(run, i)), hash21(float2(run, i + 7.0)), hash21(float2(run, i + 13.0))) - 0.5
                              + s.view * 0.45);
        float d = acos(clamp(dot(p, at), -1.0, 1.0));
        float wave = d - age * 2.4;
        hit += exp(-wave * wave * 40.0) * (1.0 - age) * (1.0 - age);
        spot += exp(-d * d * 30.0) * exp(-age * 9.0);
    }
    float rim = pow(1.0 - saturate(dot(n, s.view)), 2.5);
    float hum = noise(p.xy * 5.0 + float2(0.0, Time * 0.8)) * noise(p.yz * 4.0 - Time * 0.6);
    float3 col = Shield * (0.02 + rim * 1.4 + line_ * (0.12 + rim * 0.6 + hit * 2.5 + hum * 0.5) + hit * 0.35);
    col += lerp(Shield, float3(1.0, 1.0, 1.0), 0.7) * spot * 2.5;
    return float4(col * Power, 1.0);
}
