// SMAA 1x blending weight calculation fragment shader (adapted from MIT iryoku/smaa/SMAA.hlsl).
#version 450

layout(push_constant) uniform Push {
    vec4 rt_metrics;  // (1/w, 1/h, w, h)
}
push;

layout(set = 0, binding = 0) uniform sampler2D u_edges;
layout(set = 0, binding = 1) uniform sampler2D u_area;
layout(set = 0, binding = 2) uniform sampler2D u_search;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_pixcoord;
layout(location = 2) in vec4 v_offset0;
layout(location = 3) in vec4 v_offset1;
layout(location = 4) in vec4 v_offset2;

layout(location = 0) out vec4 o_weights;

const int kMaxSearchStepsDiag = 8;
const float kCornerRounding = 25.0;
const float kCornerRoundingNorm = kCornerRounding / 100.0;
const float kAreaTexMaxDistance = 16.0;
const float kAreaTexMaxDistanceDiag = 20.0;
const vec2 kAreaTexPixelSize = 1.0 / vec2(160.0, 560.0);
const float kAreaTexSubtexSize = 1.0 / 7.0;
const vec2 kSearchTexSize = vec2(66.0, 33.0);
const vec2 kSearchTexPackedSize = vec2(64.0, 16.0);

void movc2(bvec2 cond, inout vec2 variable, vec2 value) {
    if (cond.x) variable.x = value.x;
    if (cond.y) variable.y = value.y;
}

vec2 decode_diag_bilinear2(vec2 e) {
    e.r = e.r * abs(5.0 * e.r - 5.0 * 0.75);
    return round(e);
}

vec4 decode_diag_bilinear4(vec4 e) {
    e.rb = e.rb * abs(5.0 * e.rb - 5.0 * 0.75);
    return round(e);
}

vec2 search_diag1(vec2 texcoord, vec2 dir, out vec2 e) {
    vec4 coord = vec4(texcoord, -1.0, 1.0);
    const vec3 t = vec3(push.rt_metrics.xy, 1.0);
    e = vec2(0.0);
    while (coord.z < float(kMaxSearchStepsDiag - 1) && coord.w > 0.9) {
        coord.xyz = fma(t, vec3(dir, 1.0), coord.xyz);
        e = textureLod(u_edges, coord.xy, 0.0).rg;
        coord.w = dot(e, vec2(0.5, 0.5));
    }
    return coord.zw;
}

vec2 search_diag2(vec2 texcoord, vec2 dir, out vec2 e) {
    vec4 coord = vec4(texcoord, -1.0, 1.0);
    coord.x += 0.25 * push.rt_metrics.x;
    const vec3 t = vec3(push.rt_metrics.xy, 1.0);
    e = vec2(0.0);
    while (coord.z < float(kMaxSearchStepsDiag - 1) && coord.w > 0.9) {
        coord.xyz = fma(t, vec3(dir, 1.0), coord.xyz);
        e = decode_diag_bilinear2(textureLod(u_edges, coord.xy, 0.0).rg);
        coord.w = dot(e, vec2(0.5, 0.5));
    }
    return coord.zw;
}

vec2 area_diag(vec2 dist, vec2 e, float offset) {
    vec2 texcoord = fma(vec2(kAreaTexMaxDistanceDiag, kAreaTexMaxDistanceDiag), e, dist);
    texcoord = fma(kAreaTexPixelSize, texcoord, 0.5 * kAreaTexPixelSize);
    texcoord.x += 0.5;
    texcoord.y += kAreaTexSubtexSize * offset;
    return textureLod(u_area, texcoord, 0.0).rg;
}

vec2 calculate_diag_weights(vec2 texcoord, vec2 e) {
    vec2 weights = vec2(0.0, 0.0);
    vec4 d;
    vec2 end;
    if (e.r > 0.0) {
        d.xz = search_diag1(texcoord, vec2(-1.0, 1.0), end);
        d.x += float(end.y > 0.9);
    } else {
        d.xz = vec2(0.0, 0.0);
    }
    d.yw = search_diag1(texcoord, vec2(1.0, -1.0), end);

    if (d.x + d.y > 2.0) {
        vec4 coords = fma(vec4(-d.x + 0.25, d.x, d.y, -d.y - 0.25),
                          push.rt_metrics.xyxy, texcoord.xyxy);
        vec4 c;
        c.xy = textureLodOffset(u_edges, coords.xy, 0.0, ivec2(-1, 0)).rg;
        c.zw = textureLodOffset(u_edges, coords.zw, 0.0, ivec2(1, 0)).rg;
        c.yxwz = decode_diag_bilinear4(c.xyzw);
        vec2 cc = fma(vec2(2.0, 2.0), c.xz, c.yw);
        movc2(bvec2(step(0.9, d.zw)), cc, vec2(0.0, 0.0));
        weights += area_diag(d.xy, cc, 0.0);
    }

    d.xz = search_diag2(texcoord, vec2(-1.0, -1.0), end);
    if (textureLodOffset(u_edges, texcoord, 0.0, ivec2(1, 0)).r > 0.0) {
        d.yw = search_diag2(texcoord, vec2(1.0, 1.0), end);
        d.y += float(end.y > 0.9);
    } else {
        d.yw = vec2(0.0, 0.0);
    }

    if (d.x + d.y > 2.0) {
        vec4 coords = fma(vec4(-d.x, -d.x, d.y, d.y), push.rt_metrics.xyxy, texcoord.xyxy);
        vec4 c;
        c.x = textureLodOffset(u_edges, coords.xy, 0.0, ivec2(-1, 0)).g;
        c.y = textureLodOffset(u_edges, coords.xy, 0.0, ivec2(0, -1)).r;
        c.zw = textureLodOffset(u_edges, coords.zw, 0.0, ivec2(1, 0)).gr;
        vec2 cc = fma(vec2(2.0, 2.0), c.xz, c.yw);
        movc2(bvec2(step(0.9, d.zw)), cc, vec2(0.0, 0.0));
        weights += area_diag(d.xy, cc, 0.0).gr;
    }

    return weights;
}

float search_length(vec2 e, float offset) {
    vec2 scale = kSearchTexSize * vec2(0.5, -1.0);
    vec2 bias = kSearchTexSize * vec2(offset, 1.0);
    scale += vec2(-1.0, 1.0);
    bias += vec2(0.5, -0.5);
    scale *= 1.0 / kSearchTexPackedSize;
    bias *= 1.0 / kSearchTexPackedSize;
    return textureLod(u_search, fma(scale, e, bias), 0.0).r;
}

float search_x_left(vec2 texcoord, float end) {
    vec2 e = vec2(0.0, 1.0);
    while (texcoord.x > end && e.g > 0.8281 && e.r == 0.0) {
        e = textureLod(u_edges, texcoord, 0.0).rg;
        texcoord = fma(-vec2(2.0, 0.0), push.rt_metrics.xy, texcoord);
    }
    float offset = fma(-(255.0 / 127.0), search_length(e, 0.0), 3.25);
    return fma(push.rt_metrics.x, offset, texcoord.x);
}

float search_x_right(vec2 texcoord, float end) {
    vec2 e = vec2(0.0, 1.0);
    while (texcoord.x < end && e.g > 0.8281 && e.r == 0.0) {
        e = textureLod(u_edges, texcoord, 0.0).rg;
        texcoord = fma(vec2(2.0, 0.0), push.rt_metrics.xy, texcoord);
    }
    float offset = fma(-(255.0 / 127.0), search_length(e, 0.5), 3.25);
    return fma(-push.rt_metrics.x, offset, texcoord.x);
}

float search_y_up(vec2 texcoord, float end) {
    vec2 e = vec2(1.0, 0.0);
    while (texcoord.y > end && e.r > 0.8281 && e.g == 0.0) {
        e = textureLod(u_edges, texcoord, 0.0).rg;
        texcoord = fma(-vec2(0.0, 2.0), push.rt_metrics.xy, texcoord);
    }
    float offset = fma(-(255.0 / 127.0), search_length(e.gr, 0.0), 3.25);
    return fma(push.rt_metrics.y, offset, texcoord.y);
}

float search_y_down(vec2 texcoord, float end) {
    vec2 e = vec2(1.0, 0.0);
    while (texcoord.y < end && e.r > 0.8281 && e.g == 0.0) {
        e = textureLod(u_edges, texcoord, 0.0).rg;
        texcoord = fma(vec2(0.0, 2.0), push.rt_metrics.xy, texcoord);
    }
    float offset = fma(-(255.0 / 127.0), search_length(e.gr, 0.5), 3.25);
    return fma(-push.rt_metrics.y, offset, texcoord.y);
}

vec2 area_lookup(vec2 dist, float e1, float e2, float offset) {
    vec2 texcoord = fma(vec2(kAreaTexMaxDistance, kAreaTexMaxDistance),
                        round(4.0 * vec2(e1, e2)), dist);
    texcoord = fma(kAreaTexPixelSize, texcoord, 0.5 * kAreaTexPixelSize);
    texcoord.y = fma(kAreaTexSubtexSize, offset, texcoord.y);
    return textureLod(u_area, texcoord, 0.0).rg;
}

void detect_horizontal_corner_pattern(inout vec2 weights, vec4 texcoord, vec2 d) {
    vec2 left_right = step(d.xy, d.yx);
    vec2 rounding = (1.0 - kCornerRoundingNorm) * left_right;
    rounding /= left_right.x + left_right.y;

    vec2 factor = vec2(1.0, 1.0);
    factor.x -= rounding.x * textureLodOffset(u_edges, texcoord.xy, 0.0, ivec2(0, 1)).r;
    factor.x -= rounding.y * textureLodOffset(u_edges, texcoord.zw, 0.0, ivec2(1, 1)).r;
    factor.y -= rounding.x * textureLodOffset(u_edges, texcoord.xy, 0.0, ivec2(0, -2)).r;
    factor.y -= rounding.y * textureLodOffset(u_edges, texcoord.zw, 0.0, ivec2(1, -2)).r;

    weights *= clamp(factor, 0.0, 1.0);
}

void detect_vertical_corner_pattern(inout vec2 weights, vec4 texcoord, vec2 d) {
    vec2 left_right = step(d.xy, d.yx);
    vec2 rounding = (1.0 - kCornerRoundingNorm) * left_right;
    rounding /= left_right.x + left_right.y;

    vec2 factor = vec2(1.0, 1.0);
    factor.x -= rounding.x * textureLodOffset(u_edges, texcoord.xy, 0.0, ivec2(1, 0)).g;
    factor.x -= rounding.y * textureLodOffset(u_edges, texcoord.zw, 0.0, ivec2(1, 1)).g;
    factor.y -= rounding.x * textureLodOffset(u_edges, texcoord.xy, 0.0, ivec2(-2, 0)).g;
    factor.y -= rounding.y * textureLodOffset(u_edges, texcoord.zw, 0.0, ivec2(-2, 1)).g;

    weights *= clamp(factor, 0.0, 1.0);
}

void main() {
    vec4 weights = vec4(0.0, 0.0, 0.0, 0.0);
    vec2 e = texture(u_edges, v_uv).rg;

    if (e.g > 0.0) {
        weights.rg = calculate_diag_weights(v_uv, e);
        if (weights.r == -weights.g) {
            vec2 d;
            vec3 coords;
            coords.x = search_x_left(v_offset0.xy, v_offset2.x);
            coords.y = v_offset1.y;
            d.x = coords.x;
            float e1 = textureLod(u_edges, coords.xy, 0.0).r;

            coords.z = search_x_right(v_offset0.zw, v_offset2.y);
            d.y = coords.z;
            d = abs(round(fma(push.rt_metrics.zz, d, -v_pixcoord.xx)));
            vec2 sqrt_d = sqrt(d);
            float e2 = textureLodOffset(u_edges, coords.zy, 0.0, ivec2(1, 0)).r;

            weights.rg = area_lookup(sqrt_d, e1, e2, 0.0);
            coords.y = v_uv.y;
            detect_horizontal_corner_pattern(weights.rg, coords.xyzy, d);
        } else {
            e.r = 0.0;
        }
    }

    if (e.r > 0.0) {
        vec2 d;
        vec3 coords;
        coords.y = search_y_up(v_offset1.xy, v_offset2.z);
        coords.x = v_offset0.x;
        d.x = coords.y;
        float e1 = textureLod(u_edges, coords.xy, 0.0).g;

        coords.z = search_y_down(v_offset1.zw, v_offset2.w);
        d.y = coords.z;
        d = abs(round(fma(push.rt_metrics.ww, d, -v_pixcoord.yy)));
        vec2 sqrt_d = sqrt(d);
        float e2 = textureLodOffset(u_edges, coords.xz, 0.0, ivec2(0, 1)).g;

        weights.ba = area_lookup(sqrt_d, e1, e2, 0.0);
        coords.x = v_uv.x;
        detect_vertical_corner_pattern(weights.ba, coords.xyxz, d);
    }

    o_weights = weights;
}
