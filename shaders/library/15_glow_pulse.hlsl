// Glow pulse: light runs through the emissive channel, for panels, runes and screens.

uniform float3 Tint     < type = "color"; label = "Tint"; > = { 1, 1, 1 };
uniform float  Strength < label = "Strength"; min = 0; max = 12; > = 5;
uniform float  Rest     < label = "Glow between pulses"; min = 0; max = 1; > = 0.25;
uniform float  Speed    < label = "Speed"; min = 0; max = 3; > = 0.5;
uniform float  Width    < label = "Pulse width"; min = 0.05; max = 1; > = 0.35;
uniform float2 Way      < label = "Direction"; min = -2; max = 2; > = { 0.0, 1.0 };

float4 surface(Surface s) {
    float place = frac(dot(s.uv, float2(Way.x, -Way.y)) - Time * Speed);
    float pulse = smoothstep(1.0 - Width, 1.0, place) * smoothstep(1.0, 0.97, place);
    s.emissive *= Tint * Strength * lerp(Rest, 1.0, pulse);
    return float4(shade(s), s.alpha);
}
