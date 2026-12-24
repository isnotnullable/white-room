// Dissolve: burns the model away along a noise pattern.
// Paint a layer in the "Texture 1" channel to steer it, or leave it at noise only.

uniform float  Amount    < label = "Amount"; min = 0; max = 1; > = 0.4;
uniform bool   Animate   < label = "Animate"; > = false;
uniform float  Scale     < label = "Pattern size"; min = 1; max = 40; > = 10;
uniform float  EdgeWidth < label = "Edge width"; min = 0; max = 0.2; > = 0.05;
uniform float3 EdgeColour < type = "color"; label = "Edge colour"; > = { 1.0, 0.35, 0.05 };

float4 surface(Surface s) {
    float amount = Animate ? 0.5 - 0.5 * cos(Time) : Amount;
    float pattern = saturate(fbm(s.uv * Scale) + texture1At(s.uv).r);
    float left = pattern - amount * 1.05;
    clip(left);
    s.emissive += EdgeColour * 6.0 * (1.0 - smoothstep(0.0, max(EdgeWidth, 1e-4), left)) * step(0.001, amount);
    return float4(shade(s), 1.0);
}
