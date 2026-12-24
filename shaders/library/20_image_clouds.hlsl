// Image shader: clouds of noise that repeat without a seam. Good for height and roughness.

uniform int    Cells   < label = "Size"; min = 1; max = 32; > = 6;
uniform float  Contrast < label = "Contrast"; min = 0.2; max = 5; > = 1.4;
uniform float3 Low     < type = "color"; label = "Dark colour"; > = { 0, 0, 0 };
uniform float3 High    < type = "color"; label = "Light colour"; > = { 1, 1, 1 };

float tiled(float2 p, float cells) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float2 a = fmod(i, cells), b = fmod(i + 1.0, cells);
    return lerp(lerp(hash21(a), hash21(float2(b.x, a.y)), f.x), lerp(hash21(float2(a.x, b.y)), hash21(b), f.x), f.y);
}

float4 image(float2 uv, float4 colour) {
    float v = 0.0, a = 0.5, cells = Cells;
    [unroll] for (int i = 0; i < 6; i++) { v += a * tiled(uv * cells, cells); cells *= 2.0; a *= 0.5; }
    v = saturate((v / 0.984 - 0.5) * Contrast + 0.5);
    return float4(lerp(Low, High, v), 1.0);
}
