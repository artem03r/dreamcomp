// SMAA 1x blending weight calculation vertex shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;  // (1/w, 1/h, w, h)
}
push;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_pixcoord;
layout(location = 2) out vec4 v_offset0;
layout(location = 3) out vec4 v_offset1;
layout(location = 4) out vec4 v_offset2;

const float kSmaaMaxSearchSteps = 16.0;

void main() {
    vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    v_uv = pos;
    v_pixcoord = pos * push.rt_metrics.zw;
    v_offset0 = fma(push.rt_metrics.xyxy, vec4(-0.25, -0.125,  1.25, -0.125), pos.xyxy);
    v_offset1 = fma(push.rt_metrics.xyxy, vec4(-0.125, -0.25, -0.125,  1.25), pos.xyxy);
    v_offset2 = fma(push.rt_metrics.xxyy,
                    vec4(-2.0, 2.0, -2.0, 2.0) * kSmaaMaxSearchSteps,
                    vec4(v_offset0.xz, v_offset1.yw));
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
