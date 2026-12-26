// Muzzle flash: a star of burning gas, sparks and smoke, a new shape at every shot.

uniform float  Speed < label = "Shots a second"; min = 0.5; max = 8; > = 2.5;
uniform float  Size < label = "Size"; min = 0.3; max = 2; > = 1;
uniform float  Smoke < label = "Smoke"; min = 0; max = 1; > = 0.5;
uniform float3 Fire < type = "color"; label = "Fire colour"; > = { 1.0, 0.42, 0.06 };
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float shot = floor(t), age = frac(t);
    float burn = exp(-age * 7.0);
    float2 p = (xy - float2(-0.35, 0.0)) / Size;
    float r = length(p);
    float turn = atan2(p.y, p.x);
    float2 ring = float2(cos(turn), sin(turn));
    float jag = fbm(ring * 3.5 + shot * 13.1);
    float ahead = pow(saturate(ring.x), 5.0);
    float reach = 0.06 + jag * jag * 0.22 + ahead * 0.55 * (0.7 + 0.5 * hash21(float2(shot, 2.0)));
    reach += (pow(saturate(abs(ring.y)), 12.0)) * 0.18;
    float grow = 0.5 + 0.8 * smoothstep(0.0, 0.12, age);
    float body = saturate(1.0 - r / (reach * grow));
    float boil = fbm(p * 22.0 - float2(age * 9.0, 0.0) + shot);
    body = saturate(body * (0.5 + boil));
    float3 col = Fire * body * 3.5 * burn;
    col += float3(1.0, 0.9, 0.6) * pow(body, 3.0) * 9.0 * burn;
    col += Fire * 0.006 / (r * r + 0.02) * burn;
    [unroll] for (int i = 0; i < 22; i++) {
        float2 seed = float2(shot, i * 3.7);
        float a = (hash21(seed) - 0.5) * 1.3, far = (0.2 + hash21(seed + 5.0) * 0.9) * (1.0 - exp(-age * 5.0));
        float2 dir = float2(cos(a), sin(a));
        float2 q = p - dir * far - float2(0.0, -0.12 * age * age);
        float h = clamp(dot(q, dir), -0.05 * (1.0 - age), 0.0);
        float2 e = q - dir * h;
        col += float3(1.0, 0.6, 0.15) * (1.0 - age) * 0.000012 / (dot(e, e) + 0.000006);
    }
    float cloud = fbm(p * 7.0 - float2(age * 2.0, age * 1.5) + shot * 5.0);
    float puff = exp(-dot(p - float2(0.12 + age * 0.3, age * 0.1), p - float2(0.12 + age * 0.3, age * 0.1)) / (0.01 + age * 0.08));
    col += float3(0.12, 0.11, 0.1) * puff * saturate(cloud * 2.0 - 0.6) * Smoke * smoothstep(0.02, 0.25, age) * (1.0 - age);
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
