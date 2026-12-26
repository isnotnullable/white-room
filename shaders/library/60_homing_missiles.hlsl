// Homing missiles: a volley that curves in on one target, each on a trail of smoke.

uniform int    Count < label = "Missiles"; min = 1; max = 9; > = 6;
uniform float  Speed < label = "Speed"; min = 0.1; max = 2; > = 0.45;
uniform float  Curve < label = "Curve"; min = 0; max = 1.5; > = 1;
uniform float3 Flame < type = "color"; label = "Flame colour"; > = { 1.0, 0.45, 0.08 };
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float run = floor(t), age = frac(t);
    float2 a = float2(-0.74, -0.2), b = float2(0.56, 0.08);
    float3 col = float3(0.0, 0.0, 0.0);
    float smoke = 0.0;
    [loop] for (int i = 0; i < Count; i++) {
        float2 seed = float2(run, i * 5.1);
        float2 bend = float2(0.25 + hash21(seed) * 0.3, (hash21(seed + 3.0) - 0.35) * 1.1 * Curve);
        float2 m = a + bend;
        float head = saturate(age * 1.7 - i * 0.035);
        if (head <= 0.0) continue;
        float2 last = a;
        float near = 10.0, where = 0.0;
        [unroll] for (int k = 1; k <= 24; k++) {
            float s = head * k / 24.0;
            float2 c = lerp(lerp(a, m, s), lerp(m, b, s), s);
            float2 pa = xy - last, ba = c - last;
            float h = saturate(dot(pa, ba) / max(dot(ba, ba), 0.000001));
            float d = length(pa - ba * h);
            if (d < near) { near = d; where = (k - 1 + h) / 24.0; }
            last = c;
        }
        float old = (1.0 - where) * head + max(age * 1.7 - 1.0 - i * 0.035, 0.0);
        float puff = fbm(xy * 34.0 + i * 7.0);
        float wide = 0.006 + old * 0.04;
        smoke = max(smoke, smoothstep(wide, 0.0, near + (puff - 0.5) * wide * 1.4) * exp(-old * 2.2));
        if (head < 1.0) {
            float2 d = xy - last;
            col += Flame * (0.0005 / (dot(d, d) + 0.00012)) * 0.6;
            col += Flame * smoothstep(0.012, 0.0, near) * exp(-(1.0 - where) * head * 30.0) * 3.0;
        }
    }
    col += float3(0.14, 0.14, 0.16) * smoke;
    // The hits, one after another.
    [loop] for (int i = 0; i < Count; i++) {
        float since = age - (1.0 + i * 0.035) / 1.7;
        if (since < 0.0) continue;
        float2 off = float2(hash21(float2(run, i + 40.0)), hash21(float2(run, i + 60.0))) - 0.5;
        float2 d = xy - b - off * 0.14;
        float r = length(d);
        float boil = fbm(d * 30.0 + i);
        col += lerp(Flame, float3(1.0, 0.9, 0.6), saturate(1.0 - r * 14.0)) * smoothstep(0.03 + since * 0.35, 0.0, r + (boil - 0.5) * 0.08) * exp(-since * 9.0) * 3.0;
    }
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
