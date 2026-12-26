// Cloth: soft light around the edges from small fibres, and almost no highlight.

uniform float3 SheenColour < type = "color"; label = "Sheen colour"; > = { 0.75, 0.55, 0.6 };
uniform float  Sheen   < label = "Sheen"; min = 0; max = 3; > = 0.7;
uniform float  Spread  < label = "Sheen width"; min = 0.5; max = 8; > = 2.5;
uniform float  Through < label = "Light through"; min = 0; max = 1; > = 0.25;

float4 surface(Surface s) {
    s.metallic = 0.0;
    s.roughness = max(s.roughness, 0.8);
    float edge = pow(1.0 - saturate(dot(s.normal, s.view)), Spread);
    float wrap = saturate((dot(s.normal, LightDirection) + Through) / (1.0 + Through));
    float3 around = environment(s.normal, 1.0);
    float3 c = s.colour * (LightColour * LightStrength * wrap + around * s.occlusion);
    c += SheenColour * edge * Sheen * (LightColour * LightStrength * wrap + around) * s.occlusion;
    return float4(c + s.emissive, s.alpha);
}
