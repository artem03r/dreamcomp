// Half-resolution screen-space ambient occlusion (dreamcomp, GPL-2.0).
// Reconstructs view-space positions directly from the PowerVR2 logarithmic 1/w depth buffer
// written by geometry.frag and evaluates a 12-tap IGN-rotated hemisphere kernel.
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

layout(set = 0, binding = 0) uniform sampler2D u_depth;

layout(location = 0) out float o_ao;

const float kTanHalfFov = 0.57735;
const float kInvWMin = 0.00015;
const float kHorizonBias = 0.16;
const float kNormalBias = 0.0014;

float depth_to_inv_w(float d) {
    return (exp2(d * 34.0) - 1.0) * 1e-5;
}

float depth_to_lin_z(float d) {
    float inv_w = depth_to_inv_w(d);
    return 1.0 / max(inv_w, 1e-7);
}

vec2 snap_to_full_texel(vec2 uv) {
    return (floor(clamp(uv, vec2(0.0), vec2(0.999999)) * push.full_size) + 0.5) * push.inv_full_size;
}

vec3 reconstruct_pos(vec2 uv, float lin_z) {
    float aspect = push.full_size.x / max(push.full_size.y, 1.0);
    vec2 ndc = uv * 2.0 - 1.0;
    return vec3(ndc.x * aspect * kTanHalfFov * lin_z, ndc.y * kTanHalfFov * lin_z, lin_z);
}

// Well-distributed hemisphere directions (lengths ~0.28..0.88) clear of 1-2 px depth quantization.
const vec3 kKernel[12] = vec3[12](
    vec3( 0.14,  0.09, 0.23),
    vec3(-0.18,  0.12, 0.25),
    vec3( 0.16, -0.21, 0.27),
    vec3(-0.12, -0.26, 0.29),
    vec3( 0.30,  0.16, 0.31),
    vec3(-0.31,  0.22, 0.33),
    vec3( 0.14, -0.37, 0.36),
    vec3(-0.39, -0.18, 0.40),
    vec3( 0.46,  0.24, 0.44),
    vec3(-0.42,  0.35, 0.49),
    vec3( 0.22, -0.52, 0.54),
    vec3(-0.54, -0.28, 0.60)
);

void main() {
    // Snap to the exact full-res depth texel center so reconstructed positions and finite
    // differences stay strictly coplanar on oblique flat surfaces (no 0.5 px nearest-snap tilt).
    const vec2 uv = snap_to_full_texel(gl_FragCoord.xy * push.inv_half_size);
    const float d = texture(u_depth, uv).r;
    const float inv_w = depth_to_inv_w(d);
    if (d <= push.bg_depth + 1e-4 || inv_w < kInvWMin) {
        o_ao = 1.0;
        return;
    }

    const float lin_z = 1.0 / max(inv_w, 1e-7);
    const vec3 p = reconstruct_pos(uv, lin_z);

    // Edge-preserving normal reconstruction: pick the side with smaller |dz| along each axis
    // so silhouette edges never create dark halos.
    const vec2 uv_r = snap_to_full_texel(uv + vec2(push.inv_full_size.x, 0.0));
    const vec2 uv_l = snap_to_full_texel(uv - vec2(push.inv_full_size.x, 0.0));
    const vec2 uv_d = snap_to_full_texel(uv + vec2(0.0, push.inv_full_size.y));
    const vec2 uv_u = snap_to_full_texel(uv - vec2(0.0, push.inv_full_size.y));

    const vec3 pr = reconstruct_pos(uv_r, depth_to_lin_z(texture(u_depth, uv_r).r));
    const vec3 pl = reconstruct_pos(uv_l, depth_to_lin_z(texture(u_depth, uv_l).r));
    const vec3 pd = reconstruct_pos(uv_d, depth_to_lin_z(texture(u_depth, uv_d).r));
    const vec3 pu = reconstruct_pos(uv_u, depth_to_lin_z(texture(u_depth, uv_u).r));

    const vec3 dpdx = (abs(pr.z - p.z) < abs(p.z - pl.z)) ? (pr - p) : (p - pl);
    const vec3 dpdy = (abs(pd.z - p.z) < abs(p.z - pu.z)) ? (pd - p) : (p - pu);
    vec3 n = cross(dpdx, dpdy);
    const float nlen2 = dot(n, n);
    if (nlen2 < 1e-12) {
        o_ao = 1.0;
        return;
    }
    n *= inversesqrt(nlen2);
    if (dot(n, -p) < 0.0)
        n = -n;

    // Small surface-normal offset prevents grazing flat surfaces from self-occluding due to
    // logarithmic depth quantization.
    const vec3 p_origin = p + n * (kNormalBias * lin_z);

    // World-scale-invariant sampling radius clamped to a comfortable screen-space band.
    const float r_px = clamp(0.0165 * push.full_size.y * push.radius_scale, 8.0, 48.0);
    const float r_world = (r_px / max(push.full_size.y, 1.0)) * 2.0 * kTanHalfFov * lin_z;
    const float range_denom = max(r_world * 1.25, 1e-5);
    const float aspect = push.full_size.x / max(push.full_size.y, 1.0);

    // Interleaved Gradient Noise (IGN) per-pixel rotation.
    const float ign =
        fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    const float angle = ign * 6.28318530718;
    const vec3 rvec = vec3(cos(angle), sin(angle), 0.0);
    vec3 tangent = rvec - n * dot(rvec, n);
    const float tlen = length(tangent);
    if (tlen < 1e-5) {
        const vec3 ref = abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
        tangent = normalize(cross(n, ref));
    } else {
        tangent /= tlen;
    }
    const vec3 bitangent = cross(n, tangent);
    const mat3 tbn = mat3(tangent, bitangent, n);

    float occ = 0.0;
    for (int i = 0; i < 12; ++i) {
        const vec3 sample_pos = p + (tbn * kKernel[i]) * r_world;
        if (sample_pos.z <= 1e-5)
            continue;
        const vec2 sample_ndc = vec2(sample_pos.x / (sample_pos.z * aspect * kTanHalfFov),
                                     sample_pos.y / (sample_pos.z * kTanHalfFov));
        const vec2 raw_uv = sample_ndc * 0.5 + 0.5;
        if (raw_uv.x < 0.0 || raw_uv.x > 1.0 || raw_uv.y < 0.0 || raw_uv.y > 1.0)
            continue;
        const vec2 sample_uv = snap_to_full_texel(raw_uv);
        if (all(equal(sample_uv, uv)))
            continue;

        const float sd = texture(u_depth, sample_uv).r;
        const float s_inv_w = depth_to_inv_w(sd);
        if (sd <= push.bg_depth + 1e-4 || s_inv_w < kInvWMin)
            continue;

        const vec3 sp = reconstruct_pos(sample_uv, 1.0 / max(s_inv_w, 1e-7));
        const vec3 dp = sp - p_origin;
        const float dist = length(dp);
        if (dist < 1e-5)
            continue;
        const float nd = dot(n, dp / dist);
        if (nd <= kHorizonBias)
            continue;
        const float angle_w = smoothstep(kHorizonBias, 0.58, nd);
        const float range_w = 1.0 - smoothstep(0.0, 1.0, dist / range_denom);
        occ += angle_w * range_w;
    }

    o_ao = clamp(1.0 - (occ / 12.0) * push.intensity, push.min_ao, 1.0);
}
