// Rail gun: a thin line left in the air, with a spiral around it that drifts apart and fades.

uniform float3 Trail < type = "color"; label = "Trail colour"; > = { 0.08, 0.5, 1.0 };
uniform float  Speed < label = "Speed"; min = 0.1; max = 2; > = 0.6;
uniform float  Coils < label = "Coils"; min = 5; max = 60; > = 26;
uniform float  Radius < label = "Spiral size"; min = 0.01; max = 0.15; > = 0.055;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float age = frac(t);
    float flash = exp(-age * 9.0);
    float fade = exp(-age * 2.4);
    float x = xy.x;
    float run = smoothstep(-0.78, -0.72, x);
    float drift = (fbm(float2(x * 7.0, floor(t))) - 0.5) * age * 0.12;
    float y = xy.y - drift;
    float phase = x * Coils * 2.0;
    float grow = Radius * (0.5 + age * 1.6);
    float soft = 0.0035 + age * 0.012;
    float front = smoothstep(soft, 0.0, abs(y - sin(phase) * grow));
    float depth = 0.65 + 0.35 * cos(phase);
    float3 col = Trail * run * fade * front * depth * 1.8;
    col += Trail * run * fade * 0.0016 / (abs(y - sin(phase) * grow) + 0.01);
    col += float3(0.85, 0.93, 1.0) * run * fade * smoothstep(0.006, 0.001, abs(y)) * 1.5;
    col += Trail * run * flash * 0.02 / (abs(y) + 0.015);
    float2 m = xy - float2(-0.74, 0.0);
    col += lerp(Trail, float3(1.0, 1.0, 1.0), 0.6) * flash * 0.01 / (dot(m, m) + 0.002);
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
