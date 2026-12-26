// Snowfall: flakes at several depths over your layer. The nearer ones are larger and softer.

uniform float Amount < label = "Snow"; min = 0; max = 1; > = 0.55;
uniform float Speed  < label = "Fall"; min = 0; max = 2; > = 0.5;
uniform float Wind   < label = "Wind"; min = -1.5; max = 1.5; > = 0.3;
uniform float Size   < label = "Flake size"; min = 0.3; max = 2.5; > = 1;
uniform bool  Night  < label = "Own night sky"; > = true;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, 1.0);
    float3 col = colour.rgb;
    if (Night) {
        col = lerp(float3(0.01, 0.018, 0.05), float3(0.09, 0.11, 0.17), uv.y);
        float hill = 0.78 - fbm(float2(xy.x * 2.0 + 3.0, 0.0)) * 0.18;
        col = lerp(col, float3(0.22, 0.27, 0.40) * (0.6 + 0.5 * fbm(xy * 8.0)), smoothstep(hill, hill + 0.004, uv.y));
    }
    [unroll] for (int i = 0; i < 6; i++) {
        float near = (i + 1.0) / 6.0;
        float cells = lerp(34.0, 6.0, near);
        float2 p = xy * cells;
        p.y -= Time * Speed * cells * (0.08 + near * 0.2);
        p.x -= Time * Speed * Wind * cells * (0.05 + near * 0.12);
        p.x += sin(p.y * 0.7 + i * 2.0 + Time * 0.8) * 0.3;
        p += i * 7.3;
        float2 cell = floor(p), f = frac(p) - 0.5;
        float on = step(1.0 - Amount, hash21(cell + 2.0));
        float2 at = (float2(hash21(cell + 4.0), hash21(cell + 6.0)) - 0.5) * 0.55;
        float r = (0.04 + 0.07 * near) * Size * (0.6 + 0.6 * hash21(cell));
        float flake = smoothstep(r, r * (0.6 - near * 0.5), length(f - at)) * smoothstep(0.5, 0.3, max(abs(f.x), abs(f.y)));
        col = lerp(col, float3(0.85, 0.9, 1.0), flake * on * (0.85 - near * 0.3));
    }
    return float4(col, Night ? 1.0 : colour.a);
}
