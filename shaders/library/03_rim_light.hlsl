// Rim light: a coloured glow where the surface turns away from the camera.

uniform float3 RimColour < type = "color"; label = "Rim colour"; > = { 0.25, 0.6, 1.0 };
uniform float  RimPower  < label = "Sharpness"; min = 0.5; max = 8; > = 3;
uniform float  RimStrength < label = "Strength"; min = 0; max = 8; > = 2.5;
uniform float  Pulse     < label = "Pulse speed"; min = 0; max = 4; > = 0;

float4 surface(Surface s) {
    float rim = pow(1.0 - saturate(dot(s.normal, s.view)), RimPower);
    float beat = Pulse > 0.0 ? 0.5 + 0.5 * sin(Time * Pulse * 2.0 * PI) : 1.0;
    s.emissive += RimColour * rim * RimStrength * beat;
    return float4(shade(s), s.alpha);
}
