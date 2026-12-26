// Normal map: how a flat surface gets its bumps, with the bare model beside it.
// The red and green of a normal map lean the surface, so the light falls on it differently.

uniform float Strength  < label = "Strength"; min = 0; max = 3; > = 1;
uniform float Compare   < label = "Without the map up to"; min = 0; max = 1; > = 0;
uniform bool  FlipGreen < label = "Green points down (DirectX)"; > = false;

float4 surface(Surface s) {
    float3 n = normalAt(s.uv);                 // x to the right, y up in the image, z out of the surface
    n.xy *= Strength;
    if (FlipGreen) n.y = -n.y;
    float across = frac(s.uv.x);
    if (across < Compare) { n = float3(0, 0, 1); s.occlusion = 1.0; }
    s.normal = normalize(s.tangent * n.x + s.bitangent * n.y + s.meshNormal * n.z);
    float3 c = shade(s);
    if (Compare > 0.0 && Compare < 1.0) c = lerp(float3(1.0, 0.45, 0.05), c, smoothstep(0.002, 0.005, abs(across - Compare)));
    return float4(c, s.alpha);
}
