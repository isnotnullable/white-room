// Triplanar: puts the texture on from three sides, for models without good UVs.

uniform float Repeat < label = "Repeat"; min = 0.1; max = 8; > = 0.5;
uniform float Blend  < label = "Edge sharpness"; min = 1; max = 16; > = 6;

float4 surface(Surface s) {
    float3 w = pow(abs(s.meshNormal), Blend);
    w /= w.x + w.y + w.z;
    float2 x = float2(-s.position.z * sign(s.meshNormal.x), -s.position.y) * Repeat + 0.5;
    float2 y = float2(s.position.x, s.position.z * sign(s.meshNormal.y)) * Repeat + 0.5;
    float2 z = float2(s.position.x * sign(s.meshNormal.z), -s.position.y) * Repeat + 0.5;
    s.colour = colourAt(x).rgb * w.x + colourAt(y).rgb * w.y + colourAt(z).rgb * w.z;
    s.roughness = roughnessAt(x) * w.x + roughnessAt(y) * w.y + roughnessAt(z) * w.z;
    s.metallic = metallicAt(x) * w.x + metallicAt(y) * w.y + metallicAt(z) * w.z;
    s.occlusion = occlusionAt(x) * w.x + occlusionAt(y) * w.y + occlusionAt(z) * w.z;
    s.normal = s.meshNormal;
    return float4(shade(s), 1.0);
}
