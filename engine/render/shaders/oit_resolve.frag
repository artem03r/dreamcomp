// Per-pixel translucent OIT resolve shader (dreamcomp).
// Gathers up to MAX_FRAGMENTS nodes per pixel, sorts back-to-front by (inv_w ASC, draw_order ASC)
// matching PowerVR2 hardware autosort, and folds them over the opaque/punch-through background
// using exact PowerVR2 blend factors.
#version 450

layout(push_constant) uniform Push {
    uint width;
    uint height;
}
push;

struct OitNode {
    uint colour;
    float depth;
    uint flags;
    uint next;
};

layout(set = 0, binding = 0) uniform sampler2D u_bg;
layout(std430, set = 0, binding = 1) readonly buffer OitHead {
    uint head_ptr[];
};
layout(std430, set = 0, binding = 2) readonly buffer OitNodes {
    OitNode nodes[];
};

layout(location = 0) out vec4 o_colour;

vec4 blend_factor(uint instr, vec4 src, vec4 dst, bool is_src) {
    switch (instr) {
        case 0u:
            return vec4(0.0);
        case 1u:
            return vec4(1.0);
        case 2u:
            return is_src ? dst : src;
        case 3u:
            return vec4(1.0) - (is_src ? dst : src);
        case 4u:
            return vec4(src.a);
        case 5u:
            return vec4(1.0 - src.a);
        case 6u:
            return vec4(dst.a);
        default:
            return vec4(1.0 - dst.a);
    }
}

const int MAX_FRAGMENTS = 32;

void main() {
    const ivec2 px = ivec2(gl_FragCoord.xy);
    vec4 dst = texelFetch(u_bg, px, 0);
    if (px.x < 0 || px.y < 0 || uint(px.x) >= push.width || uint(px.y) >= push.height) {
        o_colour = dst;
        return;
    }

    const uint pixel = uint(px.y) * push.width + uint(px.x);
    uint curr = head_ptr[pixel];
    if (curr == 0xFFFFFFFFu) {
        o_colour = dst;
        return;
    }

    uint frag_col[MAX_FRAGMENTS];
    float frag_depth[MAX_FRAGMENTS];
    uint frag_flags[MAX_FRAGMENTS];
    int count = 0;
    while (curr != 0xFFFFFFFFu && count < MAX_FRAGMENTS) {
        const OitNode n = nodes[curr];
        frag_col[count] = n.colour;
        frag_depth[count] = n.depth;
        frag_flags[count] = n.flags;
        ++count;
        curr = n.next;
    }

    // Back-to-front insertion sort: smaller inv_w (farther) first; ties broken by draw_order.
    for (int i = 1; i < count; ++i) {
        const uint kc = frag_col[i];
        const float kd = frag_depth[i];
        const uint kf = frag_flags[i];
        const uint ko = kf >> 8;
        int j = i - 1;
        while (j >= 0) {
            const uint jo = frag_flags[j] >> 8;
            if (frag_depth[j] < kd || (frag_depth[j] == kd && jo <= ko))
                break;
            frag_col[j + 1] = frag_col[j];
            frag_depth[j + 1] = frag_depth[j];
            frag_flags[j + 1] = frag_flags[j];
            --j;
        }
        frag_col[j + 1] = kc;
        frag_depth[j + 1] = kd;
        frag_flags[j + 1] = kf;
    }

    for (int i = 0; i < count; ++i) {
        const vec4 src = unpackUnorm4x8(frag_col[i]);
        const uint src_b = frag_flags[i] & 7u;
        const uint dst_b = (frag_flags[i] >> 3) & 7u;
        const vec4 sf = blend_factor(src_b, src, dst, true);
        const vec4 df = blend_factor(dst_b, src, dst, false);
        dst = clamp(src * sf + dst * df, 0.0, 1.0);
    }

    o_colour = dst;
}
