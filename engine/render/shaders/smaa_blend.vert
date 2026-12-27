// SMAA 1x neighborhood blending vertex shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;  // (1/w, 1/h, w, h)
}
push;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_offset;

void main() {
    vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    v_uv = pos;
    v_offset = fma(push.rt_metrics.xyxy, vec4(1.0, 0.0, 0.0, 1.0), pos.xyxy);
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
