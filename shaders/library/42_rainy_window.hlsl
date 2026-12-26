// Rainy window: drops and trickles that bend your layer, or city lights when the layer is one colour.

uniform float Drops  < label = "Drops"; min = 0; max = 1; > = 0.6;
uniform float Speed  < label = "Trickle speed"; min = 0; max = 2; > = 0.5;
uniform float Bend   < label = "Bending"; min = 0; max = 0.3; > = 0.12;
uniform float Mist   < label = "Mist"; min = 0; max = 1; > = 0.5;
uniform bool  City   < label = "Own city lights"; > = true;

// What is behind the glass, blurred by `soft`.
float3 behind(float2 uv, float soft) {
    if (!City) {
        float3 sum = float3(0.0, 0.0, 0.0);
        [unroll] for (int i = 0; i < 12; i++) {
            float a = i * 2.39996;
            float2 o = float2(cos(a), sin(a)) * sqrt((i + 0.5) / 12.0) * soft * 0.04;
            float3 c = ColourTexture.SampleLevel(ColourSampler, uv + o, 0).rgb;
            sum += IeMode.w > 0.5 ? srgbToLinear(c) : c;
        }
        return sum / 12.0;
    }
    float2 xy = uv * float2(TextureSize.x * TextureSize.w, 1.0);
    float3 col = lerp(float3(0.015, 0.02, 0.05), float3(0.10, 0.06, 0.05), uv.y);
    [unroll] for (int i = 0; i < 3; i++) {
        float2 p = xy * (5.0 + i * 3.0) + i * 4.7;
        float2 cell = floor(p), f = frac(p) - 0.5;
        float2 at = (float2(hash21(cell + 1.0), hash21(cell + 2.0)) - 0.5) * 0.45;
        float r = 0.14 + 0.2 * hash21(cell + 3.0);
        float light = smoothstep(r, r * (1.0 - 0.1 - 0.7 * soft), length(f - at)) * step(0.6, hash21(cell + 4.0));
        float3 tint = 0.5 + 0.5 * cos(2.0 * PI * (hash21(cell + 5.0) * 0.45 + float3(0.0, 0.33, 0.67)));
        col += tint * light * 0.35 * smoothstep(0.05, 0.6, uv.y);
    }
    return col;
}

float4 image(float2 uv, float4 colour) {
    float aspect = TextureSize.x * TextureSize.w;
    float2 xy = uv * float2(aspect, 1.0);
    float2 lean = float2(0.0, 0.0);
    float wet = 0.0, trail = 0.0;
    // Still drops.
    [unroll] for (int i = 0; i < 2; i++) {
        float2 p = xy * (8.0 + i * 13.0) + i * 3.3;
        float2 cell = floor(p), f = frac(p) - 0.5;
        float2 d = f - (float2(hash21(cell + 1.0), hash21(cell + 2.0)) - 0.5) * 0.5;
        float r = (0.08 + 0.2 * hash21(cell + 3.0)) * step(1.0 - Drops * (0.5 + 0.3 * i), hash21(cell + 4.0));
        float in_ = r > 0.0 ? 1.0 - smoothstep(r * 0.75, r, length(d * float2(1.0, 0.9))) : 0.0;
        lean = lerp(lean, d / max(r, 0.01), in_);
        wet = max(wet, in_);
    }
    // Drops that run down, in columns.
    float column = floor(xy.x * 9.0);
    float t = Time * Speed * (0.25 + 0.35 * hash21(float2(column, 1.0))) + hash21(float2(column, 2.0)) * 5.0;
    float head = frac(t + 0.12 * sin(t * 9.0)) * 1.3 - 0.15;
    float wiggle = (noise(float2(uv.y * 14.0, column)) - 0.5) * 0.45;
    float2 d = float2((frac(xy.x * 9.0) - 0.5 - wiggle) / 9.0, uv.y - head);
    float on = step(1.0 - Drops, hash21(float2(column, floor(t))));
    float big = smoothstep(0.024, 0.017, length(d * float2(1.0, 0.75))) * on;
    lean = lerp(lean, d / 0.022, big);
    wet = max(wet, big);
    trail = smoothstep(0.012, 0.0, abs(d.x)) * step(uv.y, head) * smoothstep(head - 0.45, head, uv.y) * on;

    float soft = Mist * (1.0 - trail * 0.8);
    float3 fog = behind(uv, soft) + Mist * (1.0 - trail) * float3(0.012, 0.016, 0.022);
    float3 clear_ = behind(uv - lean * Bend * float2(1.0 / aspect, 1.0), 0.05);
    float rim = smoothstep(0.55, 1.0, length(lean)) * wet;
    float shine = smoothstep(0.45, 0.0, length(lean - float2(-0.35, -0.45))) * wet;
    float3 col = lerp(fog, clear_ * 1.15, wet);
    col = col * (1.0 - rim * 0.45) + shine * 0.25;
    return float4(col, City ? 1.0 : colour.a);
}
