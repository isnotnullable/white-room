// Image shader: brightness, contrast and tint of the active layer.

uniform float  Brightness < label = "Brightness"; min = 0; max = 3; > = 1;
uniform float  Contrast   < label = "Contrast"; min = 0; max = 3; > = 1;
uniform float  Saturation < label = "Saturation"; min = 0; max = 2; > = 1;
uniform float3 Tint       < type = "color"; label = "Tint"; > = { 1, 1, 1 };

float4 image(float2 uv, float4 colour) {
    float3 c = colour.rgb * Brightness * Tint;
    c = lerp(luminance(c).xxx, c, Saturation);
    c = (c - 0.18) * Contrast + 0.18;
    return float4(c, colour.a);
}
