// Lightning gun: arcs that jump from the muzzle to the target and never keep still.

uniform float3 Arc < type = "color"; label = "Arc colour"; > = { 0.12, 0.45, 1.0 };
uniform float  Jag < label = "Jaggedness"; min = 0; max = 2; > = 1;
uniform float  Speed < label = "Speed"; min = 0; max = 3; > = 1;
uniform int    Arcs < label = "Arcs"; min = 1; max = 7; > = 4;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 a = float2(-0.7, -0.05), b = float2(0.62, 0.06);
    float2 along = b - a;
    float len = length(along);
    float2 dir = along / len, across = float2(-dir.y, dir.x);
    float2 p = xy - a;
    float u = dot(p, dir) / len, v = dot(p, across);
    float held = saturate(u * 6.0) * saturate((1.0 - u) * 6.0); // pinned at both ends
    float inside = smoothstep(-0.02, 0.01, u) * smoothstep(1.02, 0.99, u);
    float3 col = float3(0.0, 0.0, 0.0);
    [loop] for (int i = 0; i < Arcs; i++) {
        float beat = floor(t * (14.0 + i * 3.0)) + i * 17.0;
        float bend = (fbm(float2(u * 5.0, beat)) - 0.5) * (i == 0 ? 0.14 : 0.36) + (noise(float2(u * 38.0, beat + 4.0)) - 0.5) * 0.035;
        float d = abs(v - bend * Jag * held);
        float weight = i == 0 ? 1.0 : 0.4;
        col += (Arc * 0.0042 / (d + 0.003) * exp(-d * 9.0) + float3(0.8, 0.9, 1.0) * smoothstep(0.004, 0.0, d)) * weight * inside;
    }
    float flick = 0.75 + 0.5 * noise(float2(t * 25.0, 2.0));
    float2 q = xy - b;
    col += Arc * flick * (0.004 / (dot(p, p) + 0.003) + 0.007 / (dot(q, q) + 0.0025));
    float turn = atan2(q.y, q.x);
    float fork = abs(noise(float2(turn * 6.0, floor(t * 18.0))) - 0.5);
    col += Arc * 0.0009 / (fork * length(q) + 0.002) * smoothstep(0.3, 0.02, length(q)) * flick;
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
