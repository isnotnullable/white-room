// The part of every shader that comes after the user's text.
struct IeVarying {
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float4 tangent  : TEXCOORD2;
    float2 uv       : TEXCOORD3;
};

#ifdef IE_STAGE_VERTEX

#ifdef IE_KIND_IMAGE
IeVarying main(uint id : SV_VertexID) {
    IeVarying o = (IeVarying)0;
    float2 p = float2((id << 1) & 2, id & 2);
    o.position = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    o.uv = IeRegion.xy + p * IeRegion.zw;
    return o;
}
#else
IeVarying main(float3 position : TEXCOORD0, float3 normal : TEXCOORD1, float4 tangent : TEXCOORD2, float2 uv : TEXCOORD3) {
    IeVarying o;
#ifdef IE_HAS_VERTEX
    vertex(position, normal, uv);
#endif
    o.position = mul(ViewProjection, float4(position, 1.0));
    o.world = position;
    o.normal = normal;
    o.tangent = tangent;
    o.uv = uv * IeOptions.y;
    return o;
}
#endif

#else

#ifdef IE_KIND_IMAGE
float4 main(IeVarying i) : SV_Target0 {
    float4 c = ColourTexture.SampleLevel(ColourSampler, i.uv, 0);
    if (IeMode.w > 0.5) c.rgb = srgbToLinear(c.rgb);
    c = image(i.uv, c);
    return float4(IeMode.w > 0.5 ? linearToSrgb(c.rgb) : saturate(c.rgb), saturate(c.a));
}
#else

// Khronos PBR Neutral tone mapper: keeps colours as painted up to the highlights.
float3 ieToneMap(float3 c) {
    float x = min(c.r, min(c.g, c.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    c -= offset;
    float peak = max(c.r, max(c.g, c.b));
    float d = 1.0 - 0.76;
    float newPeak = 1.0 - d * d / (max(peak, 0.76) + d - 0.76);
    float3 bright = c * (newPeak / max(peak, 1e-4));
    float g = 1.0 - 1.0 / (0.15 * (peak - newPeak) + 1.0);
    return peak < 0.76 ? c : lerp(bright, newPeak.xxx, g);
}

float4 main(IeVarying i, bool front : SV_IsFrontFace) : SV_Target0 {
    Surface s = (Surface)0;
    float side = front ? 1.0 : -1.0;
    s.position = i.world;
    s.view = normalize(CameraPosition - i.world);
    s.screen = i.position;
    // Not normalised before use, as normal maps are baked for the plain interpolated basis.
    s.meshNormal = i.normal * side;
    s.tangent = i.tangent.xyz;
    s.bitangent = cross(i.normal, i.tangent.xyz) * i.tangent.w;
    s = resample(s, i.uv);
    s.meshNormal = normalize(s.meshNormal);
    s.tangent = normalize(s.tangent + 1e-6);
    s.bitangent = normalize(s.bitangent + 1e-6);

    int mode = (int)round(IeMode.x);
    if (mode == 0) {
        float4 c = surface(s);
        if (IeMode.z > 0.5) clip(c.a - 0.5);
        return float4(linearToSrgb(ieToneMap(max(c.rgb, 0.0) * IeOptions.z)), 1.0);
    }
    float3 v = float3(1, 0, 1);
    if (mode == 1) v = linearToSrgb(s.colour);
    if (mode == 2) v = NormalTexture.Sample(NormalSampler, i.uv).rgb;
    if (mode == 3) v = s.normal * 0.5 + 0.5;
    if (mode == 4) v = s.roughness.xxx;
    if (mode == 5) v = s.metallic.xxx;
    if (mode == 6) v = s.occlusion.xxx;
    if (mode == 7) v = s.height.xxx;
    if (mode == 8) v = linearToSrgb(s.emissive);
    if (mode == 9) {
        float2 cell = floor(i.uv * 16.0);
        float check = frac((cell.x + cell.y) * 0.5) * 2.0;
        v = lerp(float3(frac(i.uv), 0.25), float3(1, 1, 1), 0.25) * (0.7 + 0.3 * check);
    }
    if (mode == 10) v = linearToSrgb(s.normal.y * 0.35 + 0.55).xxx * (0.6 + 0.4 * saturate(dot(s.normal, s.view)));
    return float4(v, 1.0);
}
#endif
#endif
