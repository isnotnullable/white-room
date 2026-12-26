// Black hole: light bends around it, so the far side of the disc shows above and below.
// Lengths are in Schwarzschild radii.

uniform float Distance < label = "Distance"; min = 8; max = 30; > = 16;
uniform float Tilt     < label = "Tilt"; min = -1.2; max = 1.2; > = 0.16;
uniform float Speed    < label = "Speed"; min = 0; max = 2; > = 0.5;
uniform float Disc     < label = "Disc brightness"; min = 0; max = 3; > = 1;
uniform float Outer    < label = "Disc size"; min = 4; max = 16; > = 10;
uniform float Beaming  < label = "Beaming"; min = 0; max = 1; > = 0.6;

float3 sky(float3 d) {
    float3 col = float3(0.0, 0.0, 0.0);
    // Two sizes of stars, on a grid of angles.
    float2 a = float2(atan2(d.z, d.x), asin(clamp(d.y, -1.0, 1.0)));
    [unroll] for (int i = 0; i < 2; i++) {
        float2 p = a * (i == 0 ? 38.0 : 90.0);
        float2 cell = floor(p), f = frac(p) - 0.5;
        float2 at = float2(hash21(cell + 3.1), hash21(cell + 7.7)) - 0.5;
        float one = hash21(cell + 11.3);
        float star = step(0.86, one) * smoothstep(0.12, 0.0, length(f - at * 0.6));
        col += star * lerp(float3(1.0, 0.7, 0.5), float3(0.6, 0.75, 1.0), hash21(cell)) * (i == 0 ? 2.0 : 0.6);
    }
    // A faint band of gas, so that the bending shows.
    float band = exp(-d.y * d.y * 14.0);
    col += band * fbm(float2(a.x * 3.0, d.y * 9.0)) * fbm(d.xz * 4.0) * float3(0.10, 0.07, 0.16);
    return col;
}

float4 discAt(float3 p, float3 ray) {
    float r = length(p.xz);
    float inner = 3.0;
    if (r < inner || r > Outer) return float4(0.0, 0.0, 0.0, 0.0);
    float turn = Time * Speed * 6.0 / (r * sqrt(r));
    float2 q = float2(cos(turn) * p.x - sin(turn) * p.z, sin(turn) * p.x + cos(turn) * p.z);
    float gas = fbm(float2(r * 2.6, fbm(q * 0.7) * 3.0)) * 0.7 + fbm(q * 1.6) * 0.5;
    float fade = smoothstep(inner, inner + 0.5, r) * smoothstep(Outer, Outer * 0.6, r);
    float heat = pow(inner / r, 1.4);
    float3 col = lerp(float3(0.9, 0.18, 0.02), float3(1.0, 0.75, 0.42), heat);
    col = lerp(col, float3(0.95, 0.97, 1.0), heat * heat * heat);
    // The side that comes towards us is brighter and bluer.
    float3 motion = normalize(float3(-p.z, 0.0, p.x)) * sqrt(0.5 / max(r - 1.0, 0.5));
    float shift = 1.0 / max(1.0 + dot(motion, ray), 0.3);
    float boost = lerp(1.0, shift * shift * shift, Beaming);
    col *= lerp(float3(1.0, 1.0, 1.0), float3(0.85, 1.0, 1.25), saturate((shift - 1.0) * Beaming));
    float alpha = saturate(fade * (gas * 1.5 - 0.15));
    return float4(col * boost * Disc * (0.4 + 3.0 * heat) * gas, alpha);
}

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float3 eye = float3(0.0, sin(Tilt), -cos(Tilt)) * Distance;
    float3 ahead = -normalize(eye);
    float3 right = normalize(cross(float3(0.0, 1.0, 0.0), ahead));
    float3 up = cross(ahead, right);
    float3 v = normalize(ahead + (xy.x * right + xy.y * up) * 1.1);
    float3 p = eye;
    float3 h = cross(p, v);
    float h2 = dot(h, h);
    float3 col = float3(0.0, 0.0, 0.0);
    float through = 1.0;
    bool fell = false;
    [loop] for (int i = 0; i < 220; i++) {
        float r2 = dot(p, p), r = sqrt(r2);
        if (r < 1.0) { fell = true; break; }
        if (r > Distance * 1.6 && dot(p, v) > 0.0) break;
        float dt = clamp(0.09 * (r - 0.6), 0.03, 2.0);
        v += -1.5 * h2 * p / (r2 * r2 * r) * dt;
        float3 next = p + v * dt;
        if (next.y * p.y < 0.0) {
            float3 hit = lerp(p, next, p.y / (p.y - next.y));
            float4 d = discAt(hit, normalize(v));
            col += through * d.rgb * d.a;
            through *= 1.0 - d.a;
        }
        p = next;
    }
    if (!fell) col += through * sky(normalize(v));
    return float4(1.0 - exp(-col * 1.3), 1.0);
}
