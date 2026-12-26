// Energy blade: a sword of light swung in an arc, leaving a smear behind its edge.

uniform float3 Blade < type = "color"; label = "Colour"; > = { 0.55, 0.1, 1.0 };
uniform float  Speed < label = "Swings"; min = 0.1; max = 3; > = 0.8;
uniform float  Arc < label = "Swing angle"; min = 0.5; max = 4; > = 2.4;
uniform float  Length < label = "Length"; min = 0.3; max = 0.9; > = 0.62;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float2 p = xy - float2(-0.18, -0.3);
    float r = length(p);
    float turn = atan2(p.y, p.x);
    float k = frac(t);
    float swing = smoothstep(0.05, 0.65, k);
    float first = 1.5708 + Arc * 0.5;
    float now = first - Arc * swing;
    float2 tip = float2(cos(now), sin(now));
    float h = clamp(dot(p, tip), 0.12, Length);
    float d = length(p - tip * h);
    float hum = 0.85 + 0.3 * noise(float2(h * 30.0 - Time * 20.0, Time * 9.0));
    float3 col = Blade * 0.012 * hum / (d + 0.008);
    col += float3(0.95, 0.9, 1.0) * smoothstep(0.012, 0.004, d) * 2.0;
    // The smear covers the angles the blade has just passed.
    float passed = turn - now;
    float travelled = first - now;
    if (passed > 0.0 && passed < travelled) {
        float fresh = exp(-passed * 2.2) * (1.0 - smoothstep(0.65, 0.95, k));
        float edge = smoothstep(Length * 0.35, Length, r) * smoothstep(Length + 0.012, Length - 0.008, r);
        float streak = 0.4 + 1.2 * noise(float2(r * 90.0, turn * 3.0));
        col += Blade * fresh * edge * streak * 1.6;
    }
    float grip = length(p - tip * clamp(dot(p, tip), 0.0, 0.11));
    col = lerp(col, float3(0.05, 0.05, 0.06) + Blade * 0.05, smoothstep(0.022, 0.018, grip));
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
