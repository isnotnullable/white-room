// Parallax: the height channel gives flat surfaces real depth when the camera moves.

uniform float Depth < label = "Depth"; min = 0; max = 0.2; > = 0.05;
uniform int   Quality < label = "Steps"; min = 4; max = 64; > = 32;

float4 surface(Surface s) {
    float3 v = float3(dot(s.view, s.tangent), dot(s.view, s.bitangent), dot(s.view, s.meshNormal));
    // Image coordinates grow downwards, the bitangent points up.
    float2 slide = float2(-v.x, v.y) / max(v.z, 0.15) * Depth;
    float layer = 1.0 / Quality, depth = 0.0;
    float2 uv = s.uv;
    float below = 1.0 - heightAt(uv), before = below;
    [loop] for (int i = 0; i < Quality && depth < below; i++) {
        before = below - depth;
        depth += layer;
        uv += slide * layer;
        below = 1.0 - heightAt(uv);
    }
    float after = depth - below;
    uv -= slide * layer * saturate(after / max(after + before, 1e-5));
    s = resample(s, uv);
    return float4(shade(s), s.alpha);
}
