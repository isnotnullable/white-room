// Detail normal: a second, small normal map that repeats, for grain that stays sharp up close.
// Put the small normal map in the "Texture 1" channel.

uniform float Repeat   < label = "Detail repeat"; min = 1; max = 32; > = 6;
uniform float Detail   < label = "Detail strength"; min = 0; max = 3; > = 1;
uniform float Large    < label = "Large strength"; min = 0; max = 3; > = 1;

float4 surface(Surface s) {
    float3 a = normalAt(s.uv);
    float3 t = texture1At(s.uv * round(Repeat)).rgb;
    float3 b = t.b < 0.01 ? float3(0, 0, 1) : t * (255.0 / 127.0) - (128.0 / 127.0);   // no layer there: flat
    // Slopes add up; the height of both shrinks the result back to a direction.
    float3 n = float3(a.xy * Large + b.xy * Detail, max(a.z * b.z, 0.05));
    s.normal = normalize(s.tangent * n.x + s.bitangent * n.y + s.meshNormal * n.z);
    return float4(shade(s), s.alpha);
}
