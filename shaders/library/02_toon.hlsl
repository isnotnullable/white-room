// Toon: light in a few flat steps, a highlight spot and a dark outline.

uniform int    Steps     < label = "Light steps"; min = 1; max = 6; > = 3;
uniform float  Highlight < label = "Highlight size"; min = 0; max = 0.2; > = 0.04;
uniform float  Outline   < label = "Outline width"; min = 0; max = 1; > = 0.2;
uniform float3 ShadowTint < type = "color"; label = "Shadow tint"; > = { 0.25, 0.22, 0.45 };

float4 surface(Surface s) {
    float light = dot(s.normal, LightDirection) * 0.5 + 0.5;
    float band = floor(light * Steps + 0.5) / Steps;
    float3 c = s.colour * lerp(ShadowTint, LightColour, band);
    float spot = dot(s.normal, normalize(LightDirection + s.view));
    c += step(1.0 - Highlight * (1.0 - s.roughness), spot) * 0.8;
    c *= step(Outline, dot(s.meshNormal, s.view) + 0.0001);
    return float4(c + s.emissive, s.alpha);
}
