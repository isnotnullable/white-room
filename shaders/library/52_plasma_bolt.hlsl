// Plasma bolt: a ball of charged gas with a tail that tears away behind it.

uniform float3 Hot < type = "color"; label = "Colour"; > = { 0.1, 1.0, 0.35 };
uniform float  Size < label = "Size"; min = 0.3; max = 2; > = 1;
uniform float  Speed < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Tail < label = "Tail length"; min = 0.2; max = 2; > = 1;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 head = float2(0.3, 0.0) + float2(0.0, sin(t * 9.0) * 0.006);
    float2 p = (xy - head) / Size;
    float r = length(p);
    float back = max(-p.x, 0.0) / Tail;
    float torn = fbm(float2(p.x * 9.0 + t * 8.0, p.y * 16.0 + 5.3));
    float wide = 0.085 * (1.0 - saturate(back) * 0.6);
    float off = (p.y + (torn - 0.5) * back * 0.25) / wide;
    float tail = exp(-off * off) * exp(-back * 3.2) * smoothstep(0.06, -0.06, p.x);
    float3 col = Hot * tail * (torn * torn * 4.0);
    float turn = atan2(p.y, p.x);
    float2 ring = float2(cos(turn), sin(turn));
    float ragged = fbm(ring * 2.5 + float2(r * 14.0 - t * 6.0, t * 2.0));
    col += Hot * smoothstep(0.16, 0.05, r + (ragged - 0.5) * 0.12) * (0.5 + ragged * 2.0);
    col += Hot * 0.004 / (r * r + 0.012);
    col += float3(0.9, 1.0, 0.95) * smoothstep(0.06, 0.015, r) * 2.5;
    float arc = abs(fbm(ring * 3.0 + floor(t * 12.0) * 7.1) - 0.5);
    col += Hot * 0.0007 / (arc * 0.25 + abs(r - 0.12) * 0.35 + 0.0012) * smoothstep(0.24, 0.1, r);
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
