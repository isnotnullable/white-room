// Lava: the emissive channel glows in slow waves, and hot parts lose their bumps.

uniform float Heat    < label = "Heat"; min = 0; max = 12; > = 1.6;
uniform float Speed   < label = "Speed"; min = 0; max = 2; > = 0.35;
uniform float Size    < label = "Wave size"; min = 0.5; max = 10; > = 2.5;
uniform float Flicker < label = "Unevenness"; min = 0; max = 1; > = 0.8;

float4 surface(Surface s) {
    // Taken from the place in the world, so that the waves cross the seams of the model.
    float2 p = (s.position.xy + s.position.z * float2(0.7, -0.4)) * Size;
    float wave = fbm(p + fbm(p * 1.7 - Time * Speed) + Time * Speed * float2(0.3, -0.5));
    float heat = lerp(1.0, saturate(wave * 2.4 - 0.55), Flicker);
    float hot = saturate(luminance(s.emissive) * 3.0);
    s.normal = normalize(lerp(s.normal, s.meshNormal, hot * 0.8));
    s.emissive *= Heat * (0.25 + heat);
    s.emissive.g *= 0.6 + 0.5 * heat;                         // hotter is yellower
    return float4(shade(s), s.alpha);
}
