// Comet: a glowing head with a straight blue tail of gas and a curved one of dust.

uniform float Angle  < label = "Direction"; min = -3.14; max = 3.14; > = 0.5;
uniform float Length < label = "Tail length"; min = 0.3; max = 2; > = 1.1;
uniform float Curve  < label = "Dust curve"; min = -1; max = 1; > = 0.45;
uniform float Speed  < label = "Speed"; min = 0; max = 3; > = 1;
uniform float Glow   < label = "Brightness"; min = 0.2; max = 3; > = 1;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float c = cos(Angle), s = sin(Angle);
    float2 head = float2(c, s) * 0.28;
    float2 d = xy - head;
    float along = -(d.x * c + d.y * s), side = d.y * c - d.x * s;
    float t = Time * Speed;
    float back = max(along, 0.0) / Length;
    float fade = smoothstep(-0.02, 0.05, along) * exp(-back * 2.2);

    float width = 0.012 + back * 0.05;
    float streak = fbm(float2(along * 7.0 - t * 2.5, side / width * 1.4));
    float gas = exp(-side * side / (width * width)) * fade * (0.25 + streak * streak * 2.5);

    float bent = side - Curve * back * back * 0.45;
    float wide = 0.02 + back * 0.16;
    float grain = fbm(float2(along * 9.0 - t * 1.2, bent / wide * 3.0 + 7.0));
    float dust = exp(-bent * bent / (wide * wide)) * fade * (0.3 + grain * 1.2);

    float r = length(d);
    float3 col = float3(0.25, 0.55, 1.0) * gas * 1.3 + float3(1.0, 0.78, 0.5) * dust * 0.8;
    col += float3(0.7, 0.95, 0.9) * (exp(-r * 38.0) * 3.0 + 0.0005 / (r * r + 0.0003));
    float2 p = xy * 70.0;
    float2 cell = floor(p), f = frac(p) - 0.5;
    col += step(0.95, hash21(cell)) * exp(-dot(f, f) * 45.0) * (0.2 + hash21(cell + 8.0));
    col = col * Glow + float3(0.0005, 0.001, 0.004);
    return float4(1.0 - exp(-col), 1.0);
}
