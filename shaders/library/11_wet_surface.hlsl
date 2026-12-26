// Wet surface: water collects in the low places of the height channel, with rings from rain.

uniform float Water   < label = "Water level"; min = 0; max = 1; > = 0.42;
uniform float Wetness < label = "Wetness"; min = 0; max = 1; > = 0.8;
uniform float Rain    < label = "Rain"; min = 0; max = 1; > = 0.6;
uniform float Mirror  < label = "Reflection"; min = 0; max = 1; > = 0.2;
uniform float Drops   < label = "Drops across"; min = 2; max = 40; > = 10;

// The slope of the rings around one drop in each cell.
float2 rings(float2 p, float shift) {
    float2 cell = floor(p), f = frac(p) - 0.5;
    float start = hash21(cell + shift), beat = Time * 0.9 + start;
    float age = frac(beat);
    float2 centre = (float2(hash21(cell + floor(beat) * 7.0 + shift), hash21(cell + floor(beat) * 13.0 + shift + 5.0)) - 0.5) * 0.5;
    float2 d = f - centre;
    float r = length(d) + 1e-4, wave = r - age * 0.45;
    return d / r * sin(wave * 48.0) * exp(-wave * wave * 160.0) * (1.0 - age) * smoothstep(0.5, 0.35, max(abs(f.x), abs(f.y)));
}

float4 surface(Surface s) {
    float pool = smoothstep(Water + 0.03, Water - 0.06, s.height);
    float damp = Wetness * (1.0 - s.metallic);
    s.colour *= lerp(1.0, 0.45, damp * 0.8);                  // wet stone is darker and shinier
    s.roughness = lerp(s.roughness, s.roughness * 0.45, damp);
    float2 slope = (rings(s.uv * Drops, 0.0) + rings(s.uv * Drops * 1.37 + 0.5, 31.0)) * Rain;
    float3 water = normalize(s.meshNormal + (s.tangent * slope.x - s.bitangent * slope.y) * 1.6);
    s.normal = normalize(lerp(s.normal, water, pool));
    s.roughness = lerp(s.roughness, 0.04, pool);
    s.occlusion = lerp(s.occlusion, 1.0, pool);
    s.colour *= lerp(1.0, 0.6, pool);
    float3 sky = environment(reflect(-s.view, s.normal), 0.04) * pool * Mirror;      // more than real water, to see the rings
    return float4(shade(s) + sky, s.alpha);
}
