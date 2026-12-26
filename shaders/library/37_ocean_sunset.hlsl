// Ocean sunset: a sun near the horizon and its glitter on moving water.

uniform float Sun    < label = "Sun height"; min = -0.05; max = 0.5; > = 0.09;
uniform float Waves  < label = "Waves"; min = 0; max = 2; > = 1;
uniform float Speed  < label = "Speed"; min = 0; max = 2; > = 0.6;
uniform float Clouds < label = "Clouds"; min = 0; max = 1; > = 0.55;

float3 sky(float3 d) {
    float3 sun = normalize(float3(0.0, Sun, 1.0));
    float up = saturate(d.y);
    float3 col = lerp(float3(0.95, 0.32, 0.08), float3(0.20, 0.10, 0.28), smoothstep(0.0, 0.22, up));
    col = lerp(col, float3(0.02, 0.05, 0.16), smoothstep(0.15, 0.6, up));
    float near = max(dot(d, sun), 0.0);
    col += float3(1.0, 0.45, 0.12) * (pow(near, 40.0) * 0.6 + pow(near, 500.0));
    col += float3(8.0, 4.5, 1.8) * smoothstep(0.99925, 0.99945, near);
    float2 p = d.xz / (up + 0.08);
    float c = smoothstep(1.0 - Clouds * 0.75, 1.15 - Clouds * 0.45, fbm(p * float2(0.5, 1.4) + float2(Time * Speed * 0.03, 0.0)));
    float3 lit = lerp(float3(0.10, 0.04, 0.09), float3(1.3, 0.42, 0.18), pow(near, 6.0));
    col = lerp(col, lit, c * smoothstep(0.0, 0.08, d.y) * 0.85);
    return col;
}

float height(float2 p) {
    float t = Time * Speed;
    float h = sin(p.y * 0.9 + t * 1.3 + fbm(p * 0.2) * 4.0) * 0.12;
    h += noise(p * float2(0.9, 1.7) + float2(t * 0.6, t)) * 0.16;
    h += noise(p * float2(2.6, 4.1) - float2(t, -t * 0.7)) * 0.05;
    return h * Waves;
}

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - float2(0.5, 0.56)) * float2(TextureSize.x * TextureSize.w, -1.0);
    float3 d = normalize(float3(xy, 1.25));
    float3 col;
    if (d.y >= 0.0) col = sky(d);
    else {
        float far = 1.6 / -d.y;
        float2 p = d.xz * far;
        float e = 0.03 + far * 0.003;
        float h = height(p);
        float flat_ = 1.0 / (1.0 + far * 0.04);
        float3 n = normalize(float3((h - height(p + float2(e, 0.0))) * flat_, e, (h - height(p + float2(0.0, e))) * flat_));
        float3 r = reflect(d, n);
        r.y = abs(r.y);
        float fresnel = 0.02 + 0.98 * pow(1.0 - saturate(dot(n, -d)), 5.0);
        col = lerp(float3(0.008, 0.022, 0.035), sky(r), saturate(fresnel));
        col = lerp(col, sky(normalize(float3(d.x, 0.004, d.z))), smoothstep(60.0, 400.0, far));
    }
    return float4(1.0 - exp(-col * 1.25), 1.0);
}
