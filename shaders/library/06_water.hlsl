// Water: moving waves bend the surface and the reflections. Moves the vertices too.

uniform float3 Deep    < type = "color"; label = "Water colour"; > = { 0.01, 0.12, 0.16 };
uniform float  Ripple  < label = "Ripple size"; min = 1; max = 60; > = 18;
uniform float  Bend    < label = "Ripple strength"; min = 0; max = 2; > = 0.6;
uniform float  Speed   < label = "Speed"; min = 0; max = 3; > = 0.6;
uniform float  Swell   < label = "Swell"; min = 0; max = 0.1; > = 0.02;

void vertex(inout float3 position, inout float3 normal, inout float2 uv) {
    position += normal * Swell * sin(position.x * 5.0 + Time * Speed * 3.0) * cos(position.z * 4.0 + Time * Speed * 2.0);
}

float waves(float2 p) { return fbm(p + Time * Speed * float2(0.7, 0.3)) + fbm(p * 1.3 - Time * Speed * float2(0.4, 0.6)); }

float4 surface(Surface s) {
    float2 p = s.uv * Ripple;
    float h = waves(p);
    float2 slope = float2(waves(p + float2(0.05, 0)) - h, waves(p + float2(0, 0.05)) - h) / 0.05;
    s.normal = normalize(s.normal - (s.tangent * slope.x - s.bitangent * slope.y) * Bend * 0.3);
    s.colour = lerp(Deep, s.colour, 0.15);
    s.roughness = 0.06;
    s.metallic = 0.0;
    return float4(shade(s), 1.0);
}
