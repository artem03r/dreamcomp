// Per-pixel translucent OIT accumulate shader (dreamcomp).
// Matches geometry.frag shading and fog, rejects fragments behind the opaque/punch-through depth
// buffer (sampled via u_depth), and atomically links surviving fragments into the per-pixel list.
#version 450

layout(push_constant) uniform Push {
    vec2 scale;
    vec2 offset;
    int mode;         // bit 0-1 shading, 2 textured, 3 ignore tex alpha, 4 offset, 5 alpha test,
                      // 6 use alpha, 7-8 fog ctrl, 9 user tile clip mode 3, 10 depth mode ALWAYS
    float alpha_ref;
    vec4 fog_vert;
    vec4 fog_ram;
    vec4 clip;
    uint oit_flags;      // bits 0-2 src_blend, 3-5 dst_blend, 6 src_select, 7 dst_select, 8-31 order
    uint oit_width;
    uint oit_max_nodes;
    uint oit_height;
}
push;

layout(set = 0, binding = 0) uniform sampler2D tex;

struct OitNode {
    uint colour;
    float depth;
    uint flags;
    uint next;
};

layout(std430, set = 1, binding = 0) buffer OitHead {
    uint head_ptr[];
};
layout(std430, set = 1, binding = 1) buffer OitCounter {
    uint node_counter;
};
layout(std430, set = 1, binding = 2) buffer OitNodes {
    OitNode nodes[];
};
layout(set = 1, binding = 3) uniform sampler2D u_depth;

layout(location = 0) in vec4 v_base;
layout(location = 1) in vec4 v_offset;
layout(location = 2) in vec3 v_uv;
layout(location = 3) in float v_fog;

void main() {
    if ((push.mode & 512) != 0 && gl_FragCoord.x >= push.clip.x && gl_FragCoord.x < push.clip.z &&
        gl_FragCoord.y >= push.clip.y && gl_FragCoord.y < push.clip.w)
        discard;

    const ivec2 px = ivec2(gl_FragCoord.xy);
    if (px.x < 0 || px.y < 0 || uint(px.x) >= push.oit_width || uint(px.y) >= push.oit_height)
        discard;

    const float inv_w = v_uv.z;
    const float w = 100000.0 * inv_w;
    const float frag_depth = log2(1.0 + max(w, -0.999999)) / 34.0;
    const float opaque_depth = texelFetch(u_depth, px, 0).r;
    // Match GREATER_EQUAL with a tiny tolerance for D24_UNORM quantization on coplanar layers.
    if ((push.mode & 1024) == 0 && frag_depth + 1e-6 < opaque_depth)
        discard;

    vec4 base = v_base / inv_w;
    vec4 offset_colour = v_offset / inv_w;
    if ((push.mode & 64) == 0)
        base.a = 1.0;
    vec4 colour = base;
    const int fog = (push.mode >> 7) & 3;
    if (fog == 3)
        colour = vec4(push.fog_ram.rgb, v_fog);

    if ((push.mode & 4) != 0) {
        vec4 texel = texture(tex, v_uv.xy / inv_w);
        if ((push.mode & 8) != 0)
            texel.a = 1.0;
        const int shading = push.mode & 3;
        if (shading == 0) {
            colour = vec4(texel.rgb, texel.a);
        } else if (shading == 1) {
            colour = vec4(texel.rgb * base.rgb, texel.a);
        } else if (shading == 2) {
            colour = vec4(mix(base.rgb, texel.rgb, texel.a), base.a);
        } else {
            colour = vec4(texel.rgb * base.rgb, texel.a * base.a);
        }
    }
    if ((push.mode & 16) != 0)
        colour.rgb += offset_colour.rgb;

    if (fog == 0)
        colour.rgb = mix(colour.rgb, push.fog_ram.rgb, clamp(v_fog, 0.0, 1.0));
    else if (fog == 1 && (push.mode & 16) != 0)
        colour.rgb = mix(colour.rgb, push.fog_vert.rgb, clamp(offset_colour.a, 0.0, 1.0));

    colour = clamp(colour, 0.0, 1.0);

    const uint idx = atomicAdd(node_counter, 1u);
    if (idx < push.oit_max_nodes) {
        const uint pixel = uint(px.y) * push.oit_width + uint(px.x);
        const uint prev = atomicExchange(head_ptr[pixel], idx);
        nodes[idx].colour = packUnorm4x8(colour);
        nodes[idx].depth = inv_w;
        nodes[idx].flags = push.oit_flags;
        nodes[idx].next = prev;
    }
}
