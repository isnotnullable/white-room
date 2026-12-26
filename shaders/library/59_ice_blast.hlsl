// Ice blast: a cone of frost that ends in a burst of sharp crystals.

uniform float3 Frost < type = "color"; label = "Colour"; > = { 0.25, 0.65, 1.0 };
uniform float  Speed < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Spikes < label = "Crystals"; min = 4; max = 24; > = 13;
uniform float  Size < label = "Burst size"; min = 0.3; max = 2; > = 1;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 p = xy - float2(-0.74, 0.0);
    float u = p.x / 1.05;
    float wide = 0.015 + saturate(u) * 0.13;
    float mist = fbm(float2(p.x * 8.0 - t * 5.0, p.y * 7.0 / (0.3 + u) + 3.4));
    float cone = exp(-p.y * p.y / (wide * wide)) * step(0.0, p.x) * smoothstep(1.05, 0.8, u);
    float3 col = Frost * cone * (mist * mist * 1.8);
    float2 q = (p * 26.0) - float2(t * 22.0, 0.0);
    float2 cell = floor(q), f = frac(q) - 0.5;
    col += float3(0.8, 0.95, 1.0) * step(0.86, hash21(cell)) * smoothstep(0.3, 0.05, abs(f.x) * 0.5 + abs(f.y)) * cone * 1.5;
    float2 b = (xy - float2(0.34, 0.0)) / Size;
    float r = length(b);
    float turn = atan2(b.y, b.x) / (2.0 * PI) + 0.5;
    [unroll] for (int i = 0; i < 2; i++) {
        float count = floor(Spikes) + i * 5.0;
        float at = turn * count + i * 0.37;
        float one = fmod(floor(at), count);
        float len = (0.1 + 0.24 * hash21(float2(one, i + 3.0))) * (0.92 + 0.08 * sin(t * 4.0 + one));
        float side = abs(frac(at) - 0.5) * 2.0;
        float shard = smoothstep(0.0, 0.1, (1.0 - r / len) - side);
        float facet = frac(at) > 0.5 ? 1.0 : 0.45;
        col = lerp(col, lerp(Frost * 0.7, float3(0.85, 0.95, 1.0), saturate(r / len)) * facet * (1.2 - i * 0.3), shard * 0.85);
    }
    col += Frost * 0.006 / (r * r + 0.02);
    col += float3(0.9, 0.97, 1.0) * smoothstep(0.07, 0.0, r);
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
