// Spiral galaxy: arms wound around a bright core, seen at a slant.

uniform int   Arms  < label = "Arms"; min = 1; max = 6; > = 2;
uniform float Wind  < label = "Winding"; min = 0; max = 12; > = 5;
uniform float Tilt  < label = "Tilt"; min = 0; max = 1.35; > = 0.9;
uniform float Turn  < label = "Turn"; min = -3.14; max = 3.14; > = 0.5;
uniform float Speed < label = "Speed"; min = 0; max = 1; > = 0.08;
uniform float Size  < label = "Size"; min = 0.5; max = 2; > = 1;

float4 image(float2 uv, float4 colour) {
    float2 xy = (uv - 0.5) * float2(TextureSize.x * TextureSize.w, 1.0);
    float c = cos(Turn), s = sin(Turn);
    float2 p = float2(c * xy.x + s * xy.y, c * xy.y - s * xy.x) / Size;
    float2 flat_ = p * float2(2.4, 2.4 / cos(Tilt));
    float r = length(flat_);
    float a = atan2(flat_.y, flat_.x) - Time * Speed;
    float wound = a + log(r + 0.05) * Wind / Arms * 2.0;
    // The clouds turn with the arms; taken on a circle, so that there is no seam.
    float2 q = float2(cos(wound), sin(wound)) * r;
    float clouds = fbm(q * 5.0 + 3.0);
    float arm = pow(0.5 + 0.5 * cos(wound * Arms + (clouds - 0.5) * 2.5), 2.5);
    float disc = exp(-r * 2.2) * smoothstep(1.5, 0.7, r);
    float3 col = float3(0.35, 0.50, 1.0) * arm * disc * (0.6 + 2.5 * clouds * clouds) * 2.2;
    col += float3(0.6, 0.42, 0.35) * disc * 0.5;
    col += float3(1.0, 0.45, 0.55) * pow(saturate(fbm(q * 14.0) * 1.9 - 0.95), 2.0) * arm * disc * 14.0;
    float lane = pow(0.5 + 0.5 * cos(wound * Arms + 1.1 + (fbm(q * 9.0) - 0.5) * 4.0), 4.0);
    col *= 1.0 - 0.6 * lane * smoothstep(0.08, 0.3, r) * smoothstep(0.35, 0.65, fbm(q * 11.0 + 7.0));
    float2 bulge = p * float2(9.0, 9.0 + Tilt * 3.0);
    col += float3(1.0, 0.82, 0.55) * (exp(-dot(bulge, bulge)) * 1.8 + exp(-length(bulge) * 1.6) * 0.5);
    float2 g = q * 140.0;
    col += step(0.975, hash21(floor(g))) * disc * arm * 3.0 * exp(-dot(frac(g) - 0.5, frac(g) - 0.5) * 14.0);
    float2 b = xy * 80.0;
    col += step(0.975, hash21(floor(b) + 5.0)) * exp(-dot(frac(b) - 0.5, frac(b) - 0.5) * 40.0) * 0.7;
    col += float3(0.0004, 0.0007, 0.002);
    return float4(1.0 - exp(-col * 1.4), 1.0);
}
