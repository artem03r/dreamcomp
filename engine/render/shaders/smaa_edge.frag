// SMAA 1x color edge detection fragment shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;
}
push;

layout(set = 0, binding = 0) uniform sampler2D u_color;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_offset0;
layout(location = 2) in vec4 v_offset1;
layout(location = 3) in vec4 v_offset2;

layout(location = 0) out vec2 o_edges;

const float kSmaaThreshold = 0.1;
const float kSmaaLocalContrastAdaptationFactor = 2.0;

void main() {
    const vec2 threshold = vec2(kSmaaThreshold, kSmaaThreshold);
    const vec3 c = texture(u_color, v_uv).rgb;

    vec4 delta;
    vec3 t = abs(c - texture(u_color, v_offset0.xy).rgb);
    delta.x = max(max(t.r, t.g), t.b);

    t = abs(c - texture(u_color, v_offset0.zw).rgb);
    delta.y = max(max(t.r, t.g), t.b);

    vec2 edges = step(threshold, delta.xy);
    if (dot(edges, vec2(1.0, 1.0)) == 0.0)
        discard;

    t = abs(c - texture(u_color, v_offset1.xy).rgb);
    delta.z = max(max(t.r, t.g), t.b);

    t = abs(c - texture(u_color, v_offset1.zw).rgb);
    delta.w = max(max(t.r, t.g), t.b);

    vec2 max_delta = max(delta.xy, delta.zw);

    t = abs(c - texture(u_color, v_offset2.xy).rgb);
    delta.z = max(max(t.r, t.g), t.b);

    t = abs(c - texture(u_color, v_offset2.zw).rgb);
    delta.w = max(max(t.r, t.g), t.b);

    max_delta = max(max_delta.xy, delta.zw);
    const float final_delta = max(max_delta.x, max_delta.y);

    edges.xy *= step(final_delta, kSmaaLocalContrastAdaptationFactor * delta.xy);
    o_edges = edges;
}
