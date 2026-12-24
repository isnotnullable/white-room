// Standard material: every channel of the document, lit like a game engine does.
// Change values in `s` before calling shade(s) to make your own effects.

uniform float RoughnessScale < label = "Roughness"; min = 0; max = 2; > = 1;
uniform float MetallicScale  < label = "Metallic"; min = 0; max = 2; > = 1;
uniform float Glow           < label = "Emissive strength"; min = 0; max = 10; > = 1;

float4 surface(Surface s) {
    s.roughness = saturate(s.roughness * RoughnessScale);
    s.metallic = saturate(s.metallic * MetallicScale);
    s.emissive *= Glow;
    return float4(shade(s), s.alpha);
}
