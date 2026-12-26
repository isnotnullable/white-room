// Flow water: a normal map of ripples that moves along a painted flow map.
// "Texture 1" holds the flow: red is right and green is up, half is still; blue is foam.
// Colour and height are the ground below, and what is higher than the water stays dry. Two copies of the ripples take turns, so that neither stretches for long.

uniform float  Speed   < label = "Speed"; min = 0; max = 2; > = 0.5;
uniform float  Repeat  < label = "Ripple repeat"; min = 1; max = 12; > = 3;
uniform float  Ripple  < label = "Ripple strength"; min = 0; max = 2; > = 0.8;
uniform float  Level   < label = "Water level"; min = 0; max = 1.05; > = 0.8;
uniform float  Depth   < label = "Depth"; min = 0; max = 3; > = 1;
uniform float  Bend    < label = "Bend the ground"; min = 0; max = 0.1; > = 0.03;
uniform float3 WaterColour < type = "color"; label = "Water colour"; > = { 0.03, 0.2, 0.22 };

// The bare ground, with the relief of the height channel.
float3 dry(Surface s) {
    float2 d = TextureSize.zw * 1.5;
    float x = heightAt(s.uv + float2(d.x, 0)) - heightAt(s.uv - float2(d.x, 0));
    float y = heightAt(s.uv + float2(0, d.y)) - heightAt(s.uv - float2(0, d.y));
    s.normal = normalize(s.meshNormal - (s.tangent * x - s.bitangent * y) * 8.0);
    s.roughness = 0.85;
    return shade(s);
}

float4 surface(Surface s) {
    float3 land = dry(s);
    float shore = Level - s.height;
    float4 map = texture1At(s.uv);
    float2 flow = map.r + map.g < 0.01 ? float2(0.3, 0.0) : map.rg * 2.0 - 1.0;    // no layer there: straight on
    flow.y = -flow.y;                                         // image coordinates grow downwards
    float t = Time * Speed;
    float a = frac(t), b = frac(t + 0.5), swap = abs(1.0 - 2.0 * a);
    float2 p = s.uv * round(Repeat);
    float3 one = normalAt(p - flow * (a - 0.5)), two = normalAt(p - flow * (b - 0.5) + 0.37);
    float3 n = lerp(one, two, swap);
    n.xy *= Ripple * (0.35 + length(flow));

    float3 ground = colourAt(s.uv + n.xy * Bend).rgb;
    float deep = saturate((Level - heightAt(s.uv + n.xy * Bend)) * Depth);
    float broken = lerp(noise(p * 9.0 - flow * (a - 0.5) * 9.0), noise(p * 9.0 - flow * (b - 0.5) * 9.0 + 3.3), swap);
    float foam = smoothstep(0.3, 0.8, map.b * (0.2 + broken * 1.3));
    s.colour = lerp(lerp(ground * 0.7, WaterColour, deep), float3(0.85, 0.9, 0.92), foam);
    s.roughness = lerp(0.05, 0.7, foam);
    s.metallic = 0.0;
    s.normal = normalize(s.tangent * n.x + s.bitangent * n.y + s.meshNormal * n.z);
    return float4(lerp(land, shade(s), smoothstep(0.0, 0.04, shore)), 1.0);
}
