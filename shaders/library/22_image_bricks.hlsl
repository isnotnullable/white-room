// Image shader: a brick pattern. Apply it to a height layer, then make normals from it.

uniform int   Columns < label = "Columns"; min = 1; max = 32; > = 6;
uniform int   Rows    < label = "Rows"; min = 1; max = 64; > = 12;
uniform float Joint   < label = "Joint width"; min = 0; max = 0.3; > = 0.08;
uniform float Bevel   < label = "Bevel"; min = 0.001; max = 0.3; > = 0.06;
uniform float Uneven  < label = "Unevenness"; min = 0; max = 1; > = 0.25;

float4 image(float2 uv, float4 colour) {
    float2 p = uv * float2(Columns, Rows);
    float row = floor(p.y);
    p.x += frac(row * 0.5);
    float2 cell = float2(fmod(floor(p.x), Columns), row), f = frac(p);
    float aspect = (float)Rows / Columns;
    float2 edge = min(f, 1.0 - f) * float2(aspect, 1.0);
    float v = smoothstep(Joint * 0.5, Joint * 0.5 + Bevel, min(edge.x, edge.y));
    v *= 1.0 - Uneven * hash21(cell + 3.7);
    return float4(v.xxx, 1.0);
}
