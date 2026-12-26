// Laser beam: a hot core in a wide glow, with rings of energy that run along it.

uniform float3 Beam < type = "color"; label = "Colour"; > = { 1.0, 0.04, 0.02 };
uniform float  Width < label = "Width"; min = 0.2; max = 3; > = 1;
uniform float  Speed < label = "Speed"; min = 0; max = 3; > = 1;
uniform float  Rings < label = "Rings"; min = 0; max = 1; > = 0.5;
uniform float  Sparks < label = "Sparks"; min = 0; max = 1; > = 0.7;
uniform bool   Cutout < label = "Transparent background"; > = false;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, -1.0);
    float t = Time * Speed;
    float start = -0.72, end = 0.6;
    float x = clamp(xy.x, start, end);
    float wobble = (noise(float2(xy.x * 18.0 - t * 14.0, t * 3.0)) - 0.5) * 0.006;
    float d = length(float2(xy.x - x, xy.y + wobble));
    float flow = fbm(float2(xy.x * 9.0 - t * 9.0, xy.y * 40.0));
    float ring = pow(0.5 + 0.5 * sin(xy.x * 55.0 - t * 30.0), 8.0) * exp(-abs(xy.y) / (0.035 * Width)) * step(start, xy.x) * step(xy.x, end);
    float3 col = Beam * (0.016 * Width / (d + 0.008 * Width)) * (0.5 + flow) * exp(-d * 6.0 / Width);
    col += Beam * ring * Rings * 0.9;
    col += float3(1.0, 0.9, 0.85) * smoothstep(0.011 * Width, 0.003 * Width, d) * 2.0;
    // The flare where it leaves and the burst where it lands.
    float2 a = xy - float2(start, 0.0), b = xy - float2(end, 0.0);
    col += lerp(Beam, float3(1.0, 1.0, 1.0), 0.4) * 0.004 / (dot(a, a) + 0.002);
    float turn = atan2(b.y, b.x);
    float spikes = pow(noise(float2(turn * 9.0, floor(t * 16.0))), 4.0);
    col += lerp(Beam, float3(1.0, 0.85, 0.5), 0.5) * (0.005 / (dot(b, b) + 0.0016) + spikes * Sparks * 0.07 / (length(b) + 0.02) * smoothstep(0.35, 0.05, length(b)));
    col = 1.0 - exp(-max(col - 0.008, 0.0) * 1.4); // the faintest glow is cut, so black stays black
    if (!Cutout) return float4(col, 1.0);
    // Light on a clear background, ready to lay over other pictures.
    float cover = saturate(max(col.r, max(col.g, col.b)));
    return float4(col / max(cover, 0.001), cover);
}
