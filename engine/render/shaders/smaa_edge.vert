// SMAA 1x edge detection vertex shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
// Vulkan/DX top-left UV origin (Y-down): no vertical flip.
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;  // (1/w, 1/h, w, h)
}
push;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_offset0;
layout(location = 2) out vec4 v_offset1;
layout(location = 3) out vec4 v_offset2;

void main() {
    vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    v_uv = pos;
    v_offset0 = fma(push.rt_metrics.xyxy, vec4(-1.0, 0.0, 0.0, -1.0), pos.xyxy);
    v_offset1 = fma(push.rt_metrics.xyxy, vec4( 1.0, 0.0, 0.0,  1.0), pos.xyxy);
    v_offset2 = fma(push.rt_metrics.xyxy, vec4(-2.0, 0.0, 0.0, -2.0), pos.xyxy);
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
