// Flamethrower: a jet of burning fuel that widens, rolls and turns to smoke.

uniform float  Speed < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Spread < label = "Spread"; min = 0.3; max = 2; > = 1;
uniform float  Reach < label = "Reach"; min = 0.4; max = 1.5; > = 1;
uniform float  Lift < label = "Rise"; min = -1; max = 1; > = 0.35;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 p = xy - float2(-0.72, -0.04);
    float u = p.x / (1.3 * Reach);
    float mid = Lift * u * u * 0.22;
    float2 flow = float2(p.x * 5.5 - t * 6.0, (p.y - mid) * 9.0 / (0.35 + u));
    float roll = fbm(flow * 0.7 + float2(0.0, t * 1.3));
    float n = fbm(flow + roll * 2.2);
    float wide = (0.012 + saturate(u) * 0.2) * Spread;
    float side = abs(p.y - mid + (roll - 0.5) * wide * 1.6) / wide;
    float body = saturate(1.0 - side + (n - 0.55) * (0.6 + u * 3.0));
    body *= step(0.0, p.x) * smoothstep(1.15, 0.75, u);
    float heat = saturate(body * (1.35 - u));
    float3 col = lerp(float3(0.0, 0.0, 0.0), float3(0.7, 0.05, 0.0), smoothstep(0.0, 0.2, body));
    col = lerp(col, float3(1.6, 0.4, 0.01), smoothstep(0.1, 0.4, heat));
    col = lerp(col, float3(2.8, 1.7, 0.4), smoothstep(0.4, 0.75, heat));
    // The pale blue flame at the nozzle.
    col += float3(0.1, 0.35, 1.4) * exp(-u * 16.0) * saturate(1.0 - side * 1.4) * step(0.0, p.x);
    col = lerp(col, float3(0.04, 0.032, 0.03) * (0.4 + n * 2.0), smoothstep(0.6, 1.0, u) * body);
    col += float3(1.0, 0.35, 0.05) * exp(-length(float2((u - 0.45) * 1.6, p.y - mid)) * 6.0) * 0.12;
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
