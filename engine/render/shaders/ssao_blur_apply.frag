// Full-resolution 4x4 cross-bilateral depth-aware SSAO blur and apply (dreamcomp, GPL-2.0).
// Multiplied onto the opaque colour attachment via fixed-function blending (DST_COLOR, ZERO)
// with R|G|B write mask so colour alpha is preserved; stencil masks out 2D HUD geometry.
#version 450

layout(push_constant) uniform Push {
    vec2 full_size;
    vec2 inv_full_size;
    vec2 inv_half_size;
    float bg_depth;
    float intensity;
    float min_ao;
    float radius_scale;
}
push;

layout(set = 0, binding = 0) uniform sampler2D u_ssao;
layout(set = 0, binding = 1) uniform sampler2D u_depth;

layout(location = 0) out vec4 o_colour;

float depth_to_inv_w(float d) {
    return (exp2(d * 34.0) - 1.0) * 1e-5;
}

float depth_to_lin_z(float d) {
    return 1.0 / max(depth_to_inv_w(d), 1e-7);
}

void main() {
    const vec2 uv = gl_FragCoord.xy * push.inv_full_size;
    const float cd = texture(u_depth, uv).r;
    const float c_inv_w = depth_to_inv_w(cd);
    if (cd <= push.bg_depth + 1e-4 || c_inv_w < 0.00015) {
        o_colour = vec4(1.0);
        return;
    }

    const float c_lin_z = 1.0 / max(c_inv_w, 1e-7);
    const float z_sigma = max(c_lin_z * 0.06, 1e-4);
    const float inv_2z2 = 1.0 / (2.0 * z_sigma * z_sigma);

    float sum = 0.0;
    float wsum = 0.0;
    for (int y = -1; y <= 2; ++y) {
        for (int x = -1; x <= 2; ++x) {
            const vec2 tap = vec2(float(x), float(y)) - 0.5;
            const vec2 suv = clamp(uv + tap * push.inv_half_size, vec2(0.0), vec2(1.0));
            const float sd = texture(u_depth, suv).r;
            if (sd <= push.bg_depth + 1e-4 || depth_to_inv_w(sd) < 0.00015)
                continue;
            const float dz = depth_to_lin_z(sd) - c_lin_z;
            const float w = exp(-(dz * dz) * inv_2z2 - dot(tap, tap) * 0.25);
            sum += texture(u_ssao, suv).r * w;
            wsum += w;
        }
    }

    const float ao = (wsum > 1e-5) ? (sum / wsum) : texture(u_ssao, uv).r;
    o_colour = vec4(ao, ao, ao, 1.0);
}
