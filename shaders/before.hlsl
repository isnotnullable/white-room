// The part of every shader that comes before the user's text.
// Units: colours are linear light, directions are unit vectors in world space.

#ifdef IE_STAGE_VERTEX
#define IE_UNIFORM_SPACE space1
#else
#define IE_UNIFORM_SPACE space3
#endif

cbuffer IeFrame : register(b0, IE_UNIFORM_SPACE) {
    float4x4 ViewProjection;
    float3 CameraPosition; float Time;             // seconds
    float3 LightDirection; float LightStrength;    // points towards the light
    float3 LightColour;    float EnvironmentStrength;
    float4 IeOptions;      // height strength, texture repeat, exposure, environment turn
    float4 IeMode;         // debug view, has height, cut-out, source is colour
    float4 TextureSize;    // width, height, 1/width, 1/height
    float4 IeRegion;       // image shaders: offset and scale of the piece being drawn
};

static const float PI = 3.14159265;

float3 srgbToLinear(float3 c) { return lerp(c / 12.92, pow(abs(c + 0.055) / 1.055, 2.4), step(0.04045, c)); }
float3 linearToSrgb(float3 c) { c = saturate(c); return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c)); }
float  luminance(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// Value noise and its sum over several sizes, 0..1.
float hash21(float2 p) { p = frac((p + 0.317) * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), f.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), f.x), f.y);
}
float fbm(float2 p) {
    float v = 0.0, a = 0.5;
    [unroll] for (int i = 0; i < 5; i++) { v += a * noise(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return v / 0.96875;
}

#define IE_TEXTURE(name, n) Texture2D name##Texture : register(t##n, space2); SamplerState name##Sampler : register(s##n, space2)
IE_TEXTURE(Colour, 0);
IE_TEXTURE(Normal, 1);
IE_TEXTURE(Roughness, 2);
IE_TEXTURE(Metallic, 3);
IE_TEXTURE(Occlusion, 4);
IE_TEXTURE(Height, 5);
IE_TEXTURE(Emissive, 6);
IE_TEXTURE(Texture1, 7);
IE_TEXTURE(Texture2, 8);
IE_TEXTURE(Texture3, 9);
IE_TEXTURE(Texture4, 10);

// The channels of the document at any place. colourAt has transparency in .a.
float4 colourAt(float2 uv)    { return ColourTexture.Sample(ColourSampler, uv); }
float  roughnessAt(float2 uv) { return RoughnessTexture.Sample(RoughnessSampler, uv).r; }
float  metallicAt(float2 uv)  { return MetallicTexture.Sample(MetallicSampler, uv).r; }
float  occlusionAt(float2 uv) { return OcclusionTexture.Sample(OcclusionSampler, uv).r; }
float3 emissiveAt(float2 uv)  { return EmissiveTexture.Sample(EmissiveSampler, uv).rgb; }
float4 texture1At(float2 uv)  { return Texture1Texture.Sample(Texture1Sampler, uv); }
float4 texture2At(float2 uv)  { return Texture2Texture.Sample(Texture2Sampler, uv); }
float4 texture3At(float2 uv)  { return Texture3Texture.Sample(Texture3Sampler, uv); }
float4 texture4At(float2 uv)  { return Texture4Texture.Sample(Texture4Sampler, uv); }
// This one also works inside loops.
float  heightAt(float2 uv)    { return HeightTexture.SampleLevel(HeightSampler, uv, 0).r; }

// The normal map, combined with the relief of the height channel.
float3 normalAt(float2 uv) {
    float3 n = NormalTexture.Sample(NormalSampler, uv).rgb * (255.0 / 127.0) - (128.0 / 127.0);
    n.z = max(n.z, 0.02);
    [branch] if (IeOptions.x > 0.0 && IeMode.y > 0.5) {
        float2 d = TextureSize.zw;
        float dx = heightAt(uv + float2(d.x, 0)) - heightAt(uv - float2(d.x, 0));
        float dy = heightAt(uv + float2(0, d.y)) - heightAt(uv - float2(0, d.y));
        n = float3(n.xy / n.z + float2(-dx, dy) * 0.5 * IeOptions.x, 1.0);
    }
    return normalize(n);
}

// A studio: soft sky and floor with two light panels. Rough surfaces see it blurred.
float3 environment(float3 dir, float roughness) {
    float s = sin(IeOptions.w), c = cos(IeOptions.w);
    dir = float3(c * dir.x + s * dir.z, dir.y, c * dir.z - s * dir.x);
    float blur = 0.03 + roughness * roughness * 0.9;
    float3 sky = lerp(float3(0.42, 0.46, 0.52), float3(0.62, 0.68, 0.78), saturate(dir.y));
    float3 floorColour = lerp(float3(0.30, 0.29, 0.28), float3(0.10, 0.10, 0.10), saturate(-dir.y));
    float3 col = lerp(floorColour, sky, smoothstep(-blur, blur, dir.y));
    float2 a = float2(dot(dir, normalize(float3(-0.7, 0.55, 0.45))), dot(dir, normalize(float3(0.85, 0.25, -0.35))));
    float2 size = float2(0.90, 0.94);
    float2 panel = smoothstep(size - blur, size + blur * 0.25, a) / (1.0 + blur * 3.0);
    col += panel.x * float3(3.4, 3.2, 3.0) + panel.y * float3(1.6, 1.9, 2.4);
    return col * EnvironmentStrength;
}

struct Surface {
    float3 position;     // world space
    float3 normal;       // with the normal map applied
    float3 meshNormal;   // of the model itself
    float3 tangent;      // where u grows
    float3 bitangent;    // up in the image
    float3 view;         // towards the camera
    float2 uv;
    float4 screen;       // pixel position
    float3 colour;
    float  alpha;
    float  roughness;
    float  metallic;
    float  occlusion;
    float  height;
    float3 emissive;
};

// Read all channels again at another place, for parallax and distortion.
Surface resample(Surface s, float2 uv) {
    float4 c = colourAt(uv);
    float3 n = normalAt(uv);
    s.uv = uv;
    s.colour = lerp(float3(0.6, 0.6, 0.6), c.rgb, c.a);
    s.alpha = c.a;
    s.roughness = roughnessAt(uv);
    s.metallic = metallicAt(uv);
    s.occlusion = occlusionAt(uv);
    s.height = heightAt(uv);
    s.emissive = emissiveAt(uv);
    s.normal = normalize(s.tangent * n.x + s.bitangent * n.y + s.meshNormal * n.z);
    return s;
}

// Metallic-roughness shading of one light: Lambert, GGX, Smith and Schlick.
float3 lightOne(Surface s, float3 toLight, float3 light) {
    float3 h = normalize(toLight + s.view);
    float nl = saturate(dot(s.normal, toLight)), nv = max(dot(s.normal, s.view), 1e-3);
    float nh = saturate(dot(s.normal, h)), vh = saturate(dot(s.view, h));
    float a = max(s.roughness * s.roughness, 2e-3), a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float spread = a2 / (PI * d * d);
    float shadow = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-5);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), s.colour, s.metallic);
    float3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    float3 diffuse = (1.0 - f) * (1.0 - s.metallic) * s.colour / PI;
    return (diffuse + spread * shadow * f) * light * nl * PI;
}

// Light from all around, with Karis' fit for the environment reflection.
float3 lightEnvironment(Surface s) {
    float nv = max(dot(s.normal, s.view), 1e-3);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), s.colour, s.metallic);
    float4 r = s.roughness * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    float k = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * k + r.zw;
    float3 mirror = environment(reflect(-s.view, s.normal), s.roughness) * (f0 * ab.x + ab.y);
    float3 diffuse = environment(s.normal, 1.0) * s.colour * (1.0 - s.metallic);
    return (diffuse + mirror) * s.occlusion;
}

// The standard material. Most surface shaders change `s` and return this.
float3 shade(Surface s) {
    return lightOne(s, LightDirection, LightColour * LightStrength) + lightEnvironment(s) + s.emissive;
}
