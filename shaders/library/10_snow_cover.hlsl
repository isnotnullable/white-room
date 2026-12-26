// Snow cover: lies on everything that points up. Change the colour for moss, sand or dust.

uniform float  Amount    < label = "Amount"; min = 0; max = 1; > = 0.45;
uniform float  Edge      < label = "Edge softness"; min = 0.01; max = 0.5; > = 0.12;
uniform float  Bumps     < label = "Follow the normal map"; min = 0; max = 1; > = 0.7;
uniform float  Crevices  < label = "Fill low places first"; min = 0; max = 1; > = 0.35;
uniform float3 CoverColour < type = "color"; label = "Colour"; > = { 0.70, 0.76, 0.84 };
uniform float  CoverRoughness < label = "Roughness"; min = 0; max = 1; > = 0.65;

float4 surface(Surface s) {
    float up = lerp(s.meshNormal.y, s.normal.y, Bumps);
    float ragged = noise(s.uv * 40.0) - 0.5;
    float level = up + (0.5 - s.height) * Crevices + ragged * 0.15;
    float limit = 1.2 - Amount * 1.6;
    float cover = smoothstep(limit - Edge, limit + Edge, level) * step(0.001, Amount);
    s.colour = lerp(s.colour, CoverColour, cover);
    s.roughness = lerp(s.roughness, CoverRoughness, cover);
    s.metallic = lerp(s.metallic, 0.0, cover);
    s.occlusion = lerp(s.occlusion, 1.0, cover * 0.7);
    s.normal = normalize(lerp(s.normal, s.meshNormal, cover * 0.75));    // snow rounds off the bumps
    return float4(shade(s), s.alpha);
}
