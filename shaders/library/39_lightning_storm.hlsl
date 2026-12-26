// Lightning storm: forked strikes that light up the clouds.

uniform float Rate   < label = "Strikes"; min = 0.1; max = 3; > = 0.8;
uniform float Jag    < label = "Jaggedness"; min = 0; max = 0.5; > = 0.22;
uniform float Forks  < label = "Forks"; min = 0; max = 1; > = 0.8;
uniform float Cloud  < label = "Cloud cover"; min = 0; max = 1; > = 0.7;
uniform float Rain   < label = "Rain"; min = 0; max = 1; > = 0.5;

float4 image(float2 uv, float4 colour) {
    float x = (uv.x - 0.5) * TextureSize.x * TextureSize.w;
    float y = 1.0 - uv.y;
    float t = Time * Rate;
    float run = floor(t), age = frac(t);
    float flash = exp(-age * 4.0) + 0.6 * exp(-abs(age - 0.22) * 25.0);
    float from = (hash21(float2(run, 1.0)) - 0.5) * 1.1;

    float path = from + (fbm(float2(y * 5.0, run * 7.0)) - 0.5) * Jag * 2.0 + (noise(float2(y * 37.0, run)) - 0.5) * Jag * 0.14;
    float d = abs(x - path);
    float bolt = 0.0016 / (d + 0.0015) * smoothstep(0.9, 0.78, y);
    [unroll] for (int i = 0; i < 3; i++) {
        float start = 0.35 + 0.15 * i;
        float way = hash21(float2(run, i + 5.0)) > 0.5 ? 1.0 : -1.0;
        float drop = start - y;
        float branch = from + (fbm(float2(start * 5.0, run * 7.0)) - 0.5) * Jag * 2.0
                     + way * drop * (0.4 + 0.5 * hash21(float2(run, i + 9.0)))
                     + (fbm(float2(y * 19.0, run + i * 3.0)) - 0.5) * Jag * 0.6 * saturate(drop * 8.0);
        float joined = from + (fbm(float2(y * 5.0, run * 7.0)) - 0.5) * Jag * 2.0;
        branch = lerp(joined, branch, smoothstep(0.0, 0.06, drop));
        float len = 0.12 + 0.2 * hash21(float2(run, i + 2.0));
        bolt += Forks * 0.0007 / (abs(x - branch) + 0.0015) * step(0.0, drop) * smoothstep(len, 0.0, drop);
    }

    float2 p = float2(x * 2.2 + Time * 0.05, y * 3.5);
    float cloud = fbm(p + fbm(p * 2.0 - Time * 0.07));
    float cover = smoothstep(0.55 - Cloud * 0.3, 0.9, cloud) * smoothstep(0.35, 0.95, y);
    float2 lit = float2(x - from, (y - 0.82) * 1.6);
    float3 col = lerp(float3(0.006, 0.008, 0.018), float3(0.001, 0.0015, 0.005), y);
    col += cover * (float3(0.025, 0.028, 0.045) + float3(0.55, 0.5, 0.85) * flash * exp(-dot(lit, lit) * 5.0) * cloud);
    col += float3(0.55, 0.6, 1.0) * bolt * flash * (1.0 - cover * 0.8);
    col += float3(0.05, 0.055, 0.09) * flash;
    float2 q = float2((x + y * 0.18) * 140.0, y * 9.0 + Time * 9.0);
    q.y += hash21(float2(floor(q.x), 3.0)) * 7.0;
    col += step(1.0 - Rain * 0.25, hash21(floor(q))) * smoothstep(0.35, 0.0, abs(frac(q.x) - 0.5)) * frac(q.y) * (0.02 + 0.08 * flash);
    float hill = 0.08 + fbm(float2(x * 3.0, 2.0)) * 0.12;
    col = lerp(col, float3(0.001, 0.001, 0.002), smoothstep(hill + 0.003, hill, y));
    return float4(1.0 - exp(-col * 1.5), 1.0);
}
