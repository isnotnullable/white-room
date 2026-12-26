// Shockwave: rings of force that race outwards over the ground, with dust at their heels.

uniform float3 Force < type = "color"; label = "Colour"; > = { 0.15, 0.55, 1.0 };
uniform float  Speed < label = "Speed"; min = 0.1; max = 2; > = 0.6;
uniform float  Tilt < label = "Tilt"; min = 0; max = 1.3; > = 1.05;
uniform int    Rings < label = "Rings"; min = 1; max = 5; > = 3;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 g = float2(xy.x, xy.y / max(cos(Tilt), 0.2));
    float r = length(g);
    float turn = atan2(g.y, g.x);
    float2 ring = float2(cos(turn), sin(turn));
    float3 col = float3(0.0, 0.0, 0.0);
    [loop] for (int i = 0; i < Rings; i++) {
        float age = frac(t - i * 0.13);
        float edge = 0.04 + 0.8 * (1.0 - pow(1.0 - age, 2.5));
        float rough = (fbm(ring * 5.0 + i * 3.0 + floor(t - i * 0.13)) - 0.5) * 0.05;
        float d = r - edge - rough;
        float fade = (1.0 - age) * (1.0 - age);
        col += Force * fade * 0.006 / (abs(d) + 0.006) * (i == 0 ? 1.0 : 0.45);
        col += float3(0.9, 0.95, 1.0) * fade * smoothstep(0.008, 0.0, abs(d)) * (i == 0 ? 1.5 : 0.4);
        float behind = saturate(-d / 0.2);
        float dust = fbm(ring * 12.0 + float2(r * 9.0 - t * 2.0, 0.0));
        col += lerp(Force, float3(0.5, 0.4, 0.3), 0.6) * step(d, 0.0) * (1.0 - behind) * dust * dust * fade * 0.7;
    }
    float age = frac(t);
    col += lerp(Force, float3(1.0, 1.0, 1.0), 0.5) * exp(-age * 7.0) * 0.012 / (dot(xy, xy) + 0.008);
    float pillar = exp(-abs(xy.x) * 45.0) * step(0.0, xy.y) * exp(-xy.y * 3.5);
    col += Force * pillar * exp(-age * 4.0) * 1.6;
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
