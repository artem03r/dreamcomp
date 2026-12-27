// SMAA 1x neighborhood blending fragment shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;  // (1/w, 1/h, w, h)
}
push;

layout(set = 0, binding = 0) uniform sampler2D u_color;
layout(set = 0, binding = 1) uniform sampler2D u_blend;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_offset;

layout(location = 0) out vec4 o_colour;

void movc2(bvec2 cond, inout vec2 variable, vec2 value) {
    if (cond.x) variable.x = value.x;
    if (cond.y) variable.y = value.y;
}

void movc4(bvec4 cond, inout vec4 variable, vec4 value) {
    movc2(cond.xy, variable.xy, value.xy);
    movc2(cond.zw, variable.zw, value.zw);
}

void main() {
    vec4 a;
    a.x = texture(u_blend, v_offset.xy).a;  // Right
    a.y = texture(u_blend, v_offset.zw).g;  // Top
    a.wz = texture(u_blend, v_uv).xz;       // Bottom / Left

    if (dot(a, vec4(1.0, 1.0, 1.0, 1.0)) < 1e-5) {
        o_colour = textureLod(u_color, v_uv, 0.0);
        return;
    }

    const bool h = max(a.x, a.z) > max(a.y, a.w);
    vec4 blending_offset = vec4(0.0, a.y, 0.0, a.w);
    vec2 blending_weight = a.yw;
    movc4(bvec4(h), blending_offset, vec4(a.x, 0.0, a.z, 0.0));
    movc2(bvec2(h), blending_weight, a.xz);
    blending_weight /= dot(blending_weight, vec2(1.0, 1.0));

    const vec4 blending_coord = fma(blending_offset,
                                    vec4(push.rt_metrics.xy, -push.rt_metrics.xy), v_uv.xyxy);
    vec4 color = blending_weight.x * textureLod(u_color, blending_coord.xy, 0.0);
    color += blending_weight.y * textureLod(u_color, blending_coord.zw, 0.0);
    o_colour = color;
}
