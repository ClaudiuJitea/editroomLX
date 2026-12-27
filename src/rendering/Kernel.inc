// Kernel.inc — one output pixel of the timeline compositor (TimelineCompositor.compose), shared word for
// word by the Vulkan shader (shaders/rendering.comp) and the CPU renderer (CpuRenderer.cpp).
//
// The host defines, before including this file:
//   ErFrame er_frame();                 ErLayer er_layer(int i);        ErSource er_source(int i);
//   int er_byte(ErSource s, int byteOffset);   int er_u16(ErSource s, int byteOffset);   float er_cubef(int index);
//   ivec2 er_u16x2(ErSource s, int byteOffset);   (two little-endian u16s: the shader reads them as one word)
// (Offsets are within the source; the source's `pad0` is its index, for hosts that keep sources apart.)
// ER_WHOLE_WINDOW builds it for frames whose window sits on whole pixels, which nearly all do: one canvas pixel each.
// ER_NO_EFFECTS builds it without the clip effects (green screen, mask, grain, shadow, Hue/Saturation and Levels,
// blend modes): the GPU's lean pipeline, for frames that use none of them. Unused, their code still costs a quarter
// more GPU time per frame (registers held for paths not taken), so frames without them shouldn't pay for it.
// Coordinates are y-down, in pixels, with pixel centres at +0.5. Core Image is y-up; every y term was
// turned around when the frame was described (RenderPlan), so the maths here has no y flips.

/// One stored texel as premultiplied RGBA: YUV formats converted with their matrix and range (chroma
/// interpolated bilinearly from its half-size plane, edges clamped), RGBA8 as stored.
ER_INLINE vec4 er_texel(ErSource s, int x, int y) {
    if (s.format == ER_SRC_RGBA8) {
        ivec2 w = er_u16x2(s, s.offset0 + y * s.stride0 + x * 4);
        return vec4(float(w.x & 255), float(w.x >> 8), float(w.y & 255), float(w.y >> 8)) / 255.0;
    }
    bool wide = s.format == ER_SRC_P010 || s.format == ER_SRC_YUV420P10;
    float maxCode = wide ? 1023.0 : 255.0;
    float yc;
    if (s.format == ER_SRC_P010) yc = float(er_u16(s, s.offset0 + y * s.stride0 + x * 2) >> 6);
    else if (s.format == ER_SRC_YUV420P10) yc = float(er_u16(s, s.offset0 + y * s.stride0 + x * 2) & 1023);
    else yc = float(er_byte(s, s.offset0 + y * s.stride0 + x));
    // Chroma sits at the centre of each 2×2 block.
    int cw = (s.width + 1) / 2;
    int ch = (s.height + 1) / 2;
    float cx = (float(x) + 0.5) * 0.5 - 0.5;
    float cy = (float(y) + 0.5) * 0.5 - 0.5;
    float fx0 = floor(cx);
    float fy0 = floor(cy);
    float tx = cx - fx0;
    float ty = cy - fy0;
    float cb = 0.0;
    float cr = 0.0;
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 2; i++) {
            int px = clamp(int(fx0) + i, 0, cw - 1);
            int py = clamp(int(fy0) + j, 0, ch - 1);
            float w = (i == 0 ? 1.0 - tx : tx) * (j == 0 ? 1.0 - ty : ty);
            float u;
            float v;
            if (s.format == ER_SRC_NV12) {
                int w = er_u16(s, s.offset1 + py * s.stride1 + px * 2);
                u = float(w & 255);
                v = float(w >> 8);
            } else if (s.format == ER_SRC_P010) {
                ivec2 w = er_u16x2(s, s.offset1 + py * s.stride1 + px * 4);
                u = float(w.x >> 6);
                v = float(w.y >> 6);
            } else if (s.format == ER_SRC_YUV420P10) {
                u = float(er_u16(s, s.offset1 + py * s.stride1 + px * 2) & 1023);
                v = float(er_u16(s, s.offset2 + py * s.stride1 + px * 2) & 1023);
            } else {
                u = float(er_byte(s, s.offset1 + py * s.stride1 + px));
                v = float(er_byte(s, s.offset2 + py * s.stride1 + px));
            }
            cb = cb + u * w;
            cr = cr + v * w;
        }
    }
    vec3 rgb = er_yuv_to_rgb(yc / maxCode, cb / maxCode, cr / maxCode, s.matrix, s.fullRange, maxCode);
    return vec4(rgb, 1.0);
}

/// A texel of the oriented picture; transparent outside it.
ER_INLINE vec4 er_oriented_texel(ErSource s, int u, int v) {
    int ow = er_swaps(s.orientation) ? s.height : s.width;
    int oh = er_swaps(s.orientation) ? s.width : s.height;
    if (u < 0 || v < 0 || u >= ow || v >= oh) return vec4(0.0);
    ivec2 p = er_orient(u, v, s.orientation, s.width, s.height);
    return er_texel(s, p.x, p.y);
}

/// Bilinear sample of the oriented picture at (x, y), transparent outside (Core Image's affine
/// transform of a finite image).
ER_INLINE vec4 er_sample(ErSource s, vec2 p) {
    ivec2 p0;
    vec2 f;
    er_bilinear_taps(p.x, p.y, p0, f);
    // A tap whose weight is exactly 0 adds exactly 0, so it isn't fetched (a picture placed 1:1 reads one texel,
    // not four); the result is bit for bit the same.
    vec4 a = er_oriented_texel(s, p0.x, p0.y);
    vec4 b = f.x == 0.0 ? a : er_oriented_texel(s, p0.x + 1, p0.y);
    vec4 c = f.y == 0.0 ? a : er_oriented_texel(s, p0.x, p0.y + 1);
    vec4 d = f.x == 0.0 ? c : (f.y == 0.0 ? b : er_oriented_texel(s, p0.x + 1, p0.y + 1));
    return er_bilerp(a, b, c, d, f);
}

// MARK: Upscaling (export)
//
// The Mac enlarges video drawn bigger than its own pixels with MetalFX's spatial upscaler. Linux has no MetalFX; the
// nearest open equivalent is AMD FidelityFX Super Resolution 1's EASU (Edge Adaptive Spatial Upsampling, MIT), ported
// here: 12 taps around the point, the local edge direction and strength from their luma, a Lanczos-like kernel
// stretched along the edge, and the result kept within the four nearest texels (no ringing).

/// FSR's luma stand-in: green plus half of red and blue.
ER_INLINE float er_easu_luma(vec4 c) { return c.x * 0.5 + c.z * 0.5 + c.y; }

/// One 2×2 quad's contribution to the direction and length (FsrEasuSetF).
ER_INLINE void er_easu_set(ER_INOUT(vec2) dir, ER_INOUT(float) len, float w, float lA, float lB, float lC, float lD, float lE) {
    float dc = lD - lC;
    float cb = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX = lenX > 0.0 ? 1.0 / lenX : 0.0;
    float dirX = lD - lB;
    dir.x = dir.x + dirX * w;
    lenX = er_clamp01(abs(dirX) * lenX);
    lenX = lenX * lenX;
    len = len + lenX * w;
    float ec = lE - lC;
    float ca = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY = lenY > 0.0 ? 1.0 / lenY : 0.0;
    float dirY = lE - lA;
    dir.y = dir.y + dirY * w;
    lenY = er_clamp01(abs(dirY) * lenY);
    lenY = lenY * lenY;
    len = len + lenY * w;
}

/// One tap (FsrEasuTapF): its weight from its offset, rotated to the edge and stretched along it.
ER_INLINE void er_easu_tap(ER_INOUT(vec4) aC, ER_INOUT(float) aW, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec4 c) {
    float vx = off.x * dir.x + off.y * dir.y;
    float vy = off.x * (-dir.y) + off.y * dir.x;
    vx = vx * len2.x;
    vy = vy * len2.y;
    float d2 = min(vx * vx + vy * vy, clp);
    float wB = 0.4 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB = wB * wB;
    wA = wA * wA;
    wB = 1.5625 * wB - 0.5625;
    float w = wB * wA;
    aC = aC + c * w;
    aW = aW + w;
}

ER_INLINE vec4 er_min4(vec4 a, vec4 b) { return vec4(min(a.x, b.x), min(a.y, b.y), min(a.z, b.z), min(a.w, b.w)); }
ER_INLINE vec4 er_max4(vec4 a, vec4 b) { return vec4(max(a.x, b.x), max(a.y, b.y), max(a.z, b.z), max(a.w, b.w)); }

/// The oriented picture at (x, y) (pixel units, centres at +0.5), enlarged with EASU; transparent outside.
ER_INLINE vec4 er_sample_easu(ErSource s, vec2 p) {
    float px = p.x - 0.5;
    float py = p.y - 0.5;
    float fx0 = floor(px);
    float fy0 = floor(py);
    int x = int(fx0);
    int y = int(fy0);
    vec2 pp = vec2(px - fx0, py - fy0);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    vec4 b = er_oriented_texel(s, x, y - 1);
    vec4 c = er_oriented_texel(s, x + 1, y - 1);
    vec4 e = er_oriented_texel(s, x - 1, y);
    vec4 f = er_oriented_texel(s, x, y);
    vec4 g = er_oriented_texel(s, x + 1, y);
    vec4 h = er_oriented_texel(s, x + 2, y);
    vec4 i = er_oriented_texel(s, x - 1, y + 1);
    vec4 j = er_oriented_texel(s, x, y + 1);
    vec4 k = er_oriented_texel(s, x + 1, y + 1);
    vec4 l = er_oriented_texel(s, x + 2, y + 1);
    vec4 n = er_oriented_texel(s, x, y + 2);
    vec4 o = er_oriented_texel(s, x + 1, y + 2);
    float bL = er_easu_luma(b), cL = er_easu_luma(c), eL = er_easu_luma(e), fL = er_easu_luma(f);
    float gL = er_easu_luma(g), hL = er_easu_luma(h), iL = er_easu_luma(i), jL = er_easu_luma(j);
    float kL = er_easu_luma(k), lL = er_easu_luma(l), nL = er_easu_luma(n), oL = er_easu_luma(o);
    vec2 dir = vec2(0.0);
    float len = 0.0;
    er_easu_set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
    er_easu_set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    er_easu_set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
    er_easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
    // Normalised direction; none (flat) reads as across.
    float dirR = dir.x * dir.x + dir.y * dir.y;
    bool zro = dirR < (1.0 / 32768.0);
    dirR = zro ? 1.0 : 1.0 / sqrt(dirR);
    dir.x = zro ? 1.0 : dir.x;
    dir = dir * dirR;
    len = len * 0.5;
    len = len * len;
    // Stretched along the edge, by how strong it is.
    float stretch = (dir.x * dir.x + dir.y * dir.y) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;
    vec4 aC = vec4(0.0);
    float aW = 0.0;
    er_easu_tap(aC, aW, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, b);
    er_easu_tap(aC, aW, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, c);
    er_easu_tap(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, i);
    er_easu_tap(aC, aW, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, j);
    er_easu_tap(aC, aW, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, f);
    er_easu_tap(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);
    er_easu_tap(aC, aW, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, k);
    er_easu_tap(aC, aW, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, l);
    er_easu_tap(aC, aW, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, h);
    er_easu_tap(aC, aW, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, g);
    er_easu_tap(aC, aW, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, o);
    er_easu_tap(aC, aW, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, n);
    // Kept within the four nearest texels, so edges don't ring.
    vec4 lo = er_min4(er_min4(f, g), er_min4(j, k));
    vec4 hi = er_max4(er_max4(f, g), er_max4(j, k));
    vec4 r = aW != 0.0 ? aC / aW : f;
    return er_min4(hi, er_max4(lo, r));
}

ER_INLINE vec3 er_cube_at(int base, int n, int r, int g, int b) {
    int i = base + er_cube_index(r, g, b, n) * 4;
    return vec3(er_cubef(i), er_cubef(i + 1), er_cubef(i + 2));
}

/// CIColorCube on a premultiplied colour: unpremultiplied, looked up, premultiplied again.
ER_INLINE vec4 er_apply_cube(vec4 c, int base, int n) {
    if (base < 0 || c.w <= 0.0) return c;
    vec3 rgb = er_unpremultiply(c);
    ivec3 i0;
    vec3 f;
    er_cube_cell(rgb, n, i0, f);
    vec3 o = er_trilerp(er_cube_at(base, n, i0.x, i0.y, i0.z), er_cube_at(base, n, i0.x + 1, i0.y, i0.z),
                        er_cube_at(base, n, i0.x, i0.y + 1, i0.z), er_cube_at(base, n, i0.x + 1, i0.y + 1, i0.z),
                        er_cube_at(base, n, i0.x, i0.y, i0.z + 1), er_cube_at(base, n, i0.x + 1, i0.y, i0.z + 1),
                        er_cube_at(base, n, i0.x, i0.y + 1, i0.z + 1), er_cube_at(base, n, i0.x + 1, i0.y + 1, i0.z + 1), f);
    return vec4(o * c.w, c.w);
}

/// CIColorCube with a table that has its own alpha (the green screen's, premultiplied): unpremultiplied, looked up,
/// then scaled by the colour's own coverage.
ER_INLINE vec4 er_apply_cube_alpha(vec4 c, int base, int n) {
    if (base < 0 || c.w <= 0.0) return c;
    vec3 rgb = er_unpremultiply(c);
    ivec3 i0;
    vec3 f;
    er_cube_cell(rgb, n, i0, f);
    vec4 o = vec4(0.0);
    for (int k = 0; k < 8; k++) {
        int dx = k & 1;
        int dy = (k >> 1) & 1;
        int dz = (k >> 2) & 1;
        float w = (dx == 1 ? f.x : 1.0 - f.x) * (dy == 1 ? f.y : 1.0 - f.y) * (dz == 1 ? f.z : 1.0 - f.z);
        int i = base + er_cube_index(i0.x + dx, i0.y + dy, i0.z + dz, n) * 4;
        o = o + vec4(er_cubef(i), er_cubef(i + 1), er_cubef(i + 2), er_cubef(i + 3)) * w;
    }
    return o * c.w;
}

/// The grade, then Hue/Saturation and Levels. In an HDR project they work on the HLG signal, which runs 0…1 like
/// the cubes (highlights above standard white included), converted once around both.
ER_INLINE vec4 er_apply_grade(vec4 c, int base, int adjust, int hdr) {
    if ((base < 0 && adjust < 0) || c.w <= 0.0) return c;
    if (hdr == ER_HDR_OFF) return er_apply_cube(er_apply_cube(c, base, 32), adjust, 32);
    vec4 h = vec4(er_linear_to_hlg(er_unpremultiply(c)) * c.w, c.w);
    h = er_apply_cube(er_apply_cube(h, base, 32), adjust, 32);
    return vec4(er_hlg_to_linear(er_unpremultiply(h)) * c.w, c.w);
}

// MARK: Effects

/// Φ, the normal distribution (erf by Abramowitz & Stegun 7.1.26, within 1.5e-7): the fraction of a Gaussian blur
/// of a straight edge that falls on one side.
ER_INLINE float er_phi(float x) {
    float z = abs(x) * 0.70710678;
    float t = 1.0 / (1.0 + 0.3275911 * z);
    float e = 1.0 - ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-z * z);
    return x >= 0.0 ? 0.5 + 0.5 * e : 0.5 - 0.5 * e;
}

/// How far q is outside the mask's rounded rectangle (negative inside what's kept), in canvas pixels.
ER_INLINE float er_mask_shape(ER_IN(ErLayer) L, vec2 q) {
    float dx = q.x - L.maskX;
    float dy = q.y - L.maskY;
    // Into the mask's own frame: turned back by its (clockwise) rotation.
    float lx = L.maskCos * dx + L.maskSin * dy;
    float ly = L.maskCos * dy - L.maskSin * dx;
    float ax = abs(lx) - L.maskHalfW + L.maskRadius;
    float ay = abs(ly) - L.maskHalfH + L.maskRadius;
    float ox = max(ax, 0.0);
    float oy = max(ay, 0.0);
    float d = sqrt(ox * ox + oy * oy) + min(max(ax, ay), 0.0) - L.maskRadius;
    return L.mask == 2 ? -d : d;
}

/// How far q is outside the picture, counting only edges inside the frame (W × H) when `inner` is set.
ER_INLINE float er_picture_distance(ER_IN(ErLayer) L, vec2 q, float W, float H, bool inner) {
    float d = -1.0e9;
    if (!inner || L.picX0 > 0.5) d = max(d, L.picX0 - q.x);
    if (!inner || L.picY0 > 0.5) d = max(d, L.picY0 - q.y);
    if (!inner || L.picX1 < W - 0.5) d = max(d, q.x - L.picX1);
    if (!inner || L.picY1 < H - 0.5) d = max(d, q.y - L.picY1);
    return d;
}

/// ClipEffects.mask: how much of the picture shows at q (the frame before the transform). The shape is cut to the
/// picture (the footage's own edges are edges too, the frame's aren't), shrunk by the feather and softened by half
/// of it, so the fade sits inside the edge. The shrink and blur are worked out from the distance to the edge
/// (exact for a straight edge; corners come out a touch rounder).
ER_INLINE float er_mask_alpha(ER_IN(ErLayer) L, vec2 q, float W, float H) {
    float d = max(er_mask_shape(L, q), er_picture_distance(L, q, W, H, true));
    if (L.maskSoft <= 0.5) return er_clamp01(0.5 - d);
    return er_phi(-(d + L.maskSoft) / (L.maskSoft * 0.5));
}

ER_INLINE uint er_hash(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

/// Smooth value noise: one random value (0…1) per grain, eased between them.
ER_INLINE float er_value_noise(float x, float y, uint seed) {
    float fx = floor(x);
    float fy = floor(y);
    int ix = int(fx);
    int iy = int(fy);
    float tx = x - fx;
    float ty = y - fy;
    tx = tx * tx * (3.0 - 2.0 * tx);
    ty = ty * ty * (3.0 - 2.0 * ty);
    uint hx0 = uint(ix) * 0x8da6b343u;
    uint hx1 = uint(ix + 1) * 0x8da6b343u;
    uint hy0 = er_hash(uint(iy) * 0xd8163841u ^ seed);
    uint hy1 = er_hash(uint(iy + 1) * 0xd8163841u ^ seed);
    float a = float(er_hash(hx0 ^ hy0) >> 8u) * (1.0 / 16777216.0);
    float b = float(er_hash(hx1 ^ hy0) >> 8u) * (1.0 / 16777216.0);
    float c = float(er_hash(hx0 ^ hy1) >> 8u) * (1.0 / 16777216.0);
    float d = float(er_hash(hx1 ^ hy1) >> 8u) * (1.0 / 16777216.0);
    return mix(mix(a, b, tx), mix(c, d, tx), ty);
}

/// Signed noise even either side of zero: the difference of two unrelated patterns, as ClipEffects takes it from
/// two of a layer's channels. Scaled to about the spread of the Mac's (its blurred clumps are smoother than these).
ER_INLINE float er_signed_noise(float x, float y, uint seed) {
    return (er_value_noise(x, y, seed) - er_value_noise(x, y, seed ^ 0x632be59bu)) * 0.7;
}

/// ClipEffects.grain on a premultiplied colour at canvas point P: fine grain with coarser clumps mixed in by the
/// roughness, a little colour, strongest in the midtones ((0.3 + 0.7 · 4y(1 − y)) · (1 − 0.25y)), where the picture is.
ER_INLINE vec4 er_grain(ER_IN(ErLayer) L, vec4 c, vec2 P) {
    if (c.w <= 0.0) return c;
    float x = P.x / L.grainCell;
    float y = P.y / L.grainCell;
    float n = er_signed_noise(x, y, uint(L.grainSeed));
    if (L.grainRough > 0.0) {
        float coarse = er_signed_noise(x / 1.8, y / 1.8, uint(L.grainSeed2));
        n = mix(coarse, n, 1.0 - L.grainRough);
    }
    vec3 noise = vec3(n * L.grainGain);
    if (L.grainChroma > 0.0) {
        // Each channel up or down against the next: colour without changing the brightness.
        uint s3 = uint(L.grainSeed3);
        float r = er_value_noise(x, y, s3);
        float g = er_value_noise(x, y, s3 ^ 0x9e3779b9u);
        float b = er_value_noise(x, y, s3 ^ 0x7f4a7c15u);
        noise = noise + vec3(r - g, g - b, b - r) * (L.grainChroma * 0.7);
    }
    vec3 u = er_unpremultiply(c);
    float luma = er_clamp01(0.2126 * u.x + 0.7152 * u.y + 0.0722 * u.z);
    float weight = 0.3 + luma * (2.725 + luma * (-3.5 + luma * 0.7));
    return vec4(c.x + noise.x * weight * c.w, c.y + noise.y * weight * c.w, c.z + noise.z * weight * c.w, c.w);
}

/// The clip's transform undone: canvas point P to the frame before it was scaled about the centre and moved.
ER_INLINE vec2 er_untransform(ER_IN(ErLayer) L, vec2 P, float W, float H) {
    if (L.scale == 1.0 && L.offsetX == 0.0 && L.offsetY == 0.0) return P;
    return vec2((P.x - W * 0.5 - L.offsetX) / L.scale + W * 0.5, (P.y - H * 0.5 - L.offsetY) / L.scale + H * 0.5);
}

/// ClipEffects.shadow: how much of the shadow falls on P, from the outline of what's showing (picture, wipe and
/// mask), blurred and moved. The blur is worked out from the distance to that outline, so it follows the shape's
/// edges, not what a green screen or a transparent picture took out inside it.
ER_INLINE float er_shadow_cover(ER_IN(ErLayer) L, vec2 P, float W, float H) {
    vec2 q = er_untransform(L, vec2(P.x - L.shadowDX, P.y - L.shadowDY), W, H);
    float d = er_picture_distance(L, q, W, H, false);
    if (L.wipe >= 0.0) d = max(d, q.x - W * L.wipe);
    float soft = 0.0;
    if (L.mask != 0) {
        float m = er_mask_shape(L, q);
        if (L.maskSoft > 0.5) {
            m = m + L.maskSoft;
            soft = L.maskSoft * 0.5;
        }
        d = max(d, m);
    }
    d = d * L.scale;
    soft = soft * L.scale;
    float sigma = sqrt(L.shadowSigma * L.shadowSigma + soft * soft);
    if (sigma < 0.5) return er_clamp01(0.5 - d);
    return er_phi(-d / sigma);
}

/// One layer's premultiplied colour at canvas point P, before its opacity.
ER_INLINE vec4 er_layer_picture(ER_IN(ErLayer) L, vec2 P, ErFrame F) {
    float W = float(F.canvasW);
    float H = float(F.canvasH);
    vec2 q = er_untransform(L, P, W, H);
    // A wipe in progress: cropped to the left part of the frame (before the transform, as on the Mac).
    if (L.wipe >= 0.0 && (q.x >= W * L.wipe || q.x < 0.0 || q.y < 0.0 || q.y >= H)) return vec4(0.0);
    vec4 c;
    if (L.kind == ER_LAYER_SOLID) {
        if (q.x < 0.0 || q.y < 0.0 || q.x >= W || q.y >= H) return vec4(0.0);
        c = vec4(L.r, L.g, L.b, L.a);
    } else {
        ErSource s = er_source(L.source);
        bool pixmap = L.kind == ER_LAYER_PIXMAP;
        vec2 sp = vec2((q.x - L.fitX) / L.fitScale, (q.y - L.fitY) / L.fitScale);
        if (pixmap) sp = vec2(q.x - float(L.pixX), q.y - float(L.pixY));
        // Video drawn bigger than its own pixels, on export: enlarged with detail rebuilt rather than stretched.
        c = !pixmap && L.upscale != 0 ? er_sample_easu(s, sp) : er_sample(s, sp);
        // HDR and Log to Rec.709, after scaling (SourceColor.toRec709). An HDR project's HDR clips have none: they
        // stay HLG (PQ made HLG).
        if (!pixmap) c = er_apply_cube(c, L.colorCube, 64);
    }
    if (c.w <= 0.0 && c.x == 0.0 && c.y == 0.0 && c.z == 0.0) return c;
    // An HDR project: what the layer's values mean, into the working space (SDR at standard white).
    if (F.hdr != ER_HDR_OFF) c = er_to_working(c, L.transfer);
    // Green screen, then the mask, on the clip's own picture (before the transform, so the mask goes with it).
#ifndef ER_NO_EFFECTS
    c = er_apply_cube_alpha(c, L.keyCube, 48);
    if (L.mask != 0) c = c * er_mask_alpha(L, q, W, H);
    // Grain before the grade, as film's is in the picture before it's printed or graded; where the clip is in the
    // frame, so it's the same size on a smaller clip.
    if (L.grain != 0) c = er_grain(L, c, P);
    return er_apply_grade(c, L.gradeCube, L.adjustCube, F.hdr);
#else
    return er_apply_grade(c, L.gradeCube, -1, F.hdr);
#endif
}

/// One layer's premultiplied colour at canvas point P: its picture over its shadow, then its opacity.
ER_INLINE vec4 er_layer_color(ER_IN(ErLayer) L, vec2 P, ErFrame F) {
    vec4 c = er_layer_picture(L, P, F);
#ifndef ER_NO_EFFECTS
    if (L.shadow != 0) {
        float a = L.shadowA * er_shadow_cover(L, P, float(F.canvasW), float(F.canvasH));
        vec4 shade = vec4(L.shadowR * a, L.shadowG * a, L.shadowB * a, a);
        if (F.hdr != ER_HDR_OFF) shade = er_to_working(shade, ER_TF_SRGB);
        c = er_over(c, shade);
    }
#endif
    return c * L.opacity;
}

// MARK: Blend modes (the W3C compositing formulas, which Core Image's blend filters follow)

ER_INLINE float er_blend_channel(int mode, float b, float s) {
    if (mode == ER_BLEND_DARKEN) return min(b, s);
    if (mode == ER_BLEND_MULTIPLY) return b * s;
    if (mode == ER_BLEND_COLOR_BURN) {
        if (b >= 1.0) return 1.0;
        if (s <= 0.0) return 0.0;
        float t = (1.0 - b) / s;
        return 1.0 - min(t, 1.0);
    }
    if (mode == ER_BLEND_LINEAR_BURN) {
        float t = b + s - 1.0;
        return max(t, 0.0);
    }
    if (mode == ER_BLEND_LIGHTEN) return max(b, s);
    if (mode == ER_BLEND_SCREEN) return b + s - b * s;
    if (mode == ER_BLEND_COLOR_DODGE) {
        if (b <= 0.0) return 0.0;
        if (s >= 1.0) return 1.0;
        float t = b / (1.0 - s);
        return min(t, 1.0);
    }
    if (mode == ER_BLEND_ADD) return b + s;
    if (mode == ER_BLEND_OVERLAY) return b <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    if (mode == ER_BLEND_HARD_LIGHT) return s <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    if (mode == ER_BLEND_SOFT_LIGHT) {
        if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(max(b, 0.0));
        return b + (2.0 * s - 1.0) * (d - b);
    }
    if (mode == ER_BLEND_DIFFERENCE) return abs(b - s);
    if (mode == ER_BLEND_EXCLUSION) return b + s - 2.0 * b * s;
    return s;
}

ER_INLINE float er_lum(vec3 c) { return 0.3 * c.x + 0.59 * c.y + 0.11 * c.z; }

ER_INLINE vec3 er_clip_color(vec3 c) {
    float l = er_lum(c);
    float n = min(min(c.x, c.y), c.z);
    float x = max(max(c.x, c.y), c.z);
    if (n < 0.0) c = vec3(l + (c.x - l) * l / (l - n), l + (c.y - l) * l / (l - n), l + (c.z - l) * l / (l - n));
    if (x > 1.0) c = vec3(l + (c.x - l) * (1.0 - l) / (x - l), l + (c.y - l) * (1.0 - l) / (x - l), l + (c.z - l) * (1.0 - l) / (x - l));
    return c;
}

ER_INLINE vec3 er_set_lum(vec3 c, float l) {
    float d = l - er_lum(c);
    return er_clip_color(vec3(c.x + d, c.y + d, c.z + d));
}

ER_INLINE float er_sat(vec3 c) { return max(max(c.x, c.y), c.z) - min(min(c.x, c.y), c.z); }

ER_INLINE vec3 er_set_sat(vec3 c, float s) {
    float mx = max(max(c.x, c.y), c.z);
    float mn = min(min(c.x, c.y), c.z);
    if (mx <= mn) return vec3(0.0);
    return vec3((c.x - mn) * s / (mx - mn), (c.y - mn) * s / (mx - mn), (c.z - mn) * s / (mx - mn));
}

/// A layer's colour (premultiplied, its opacity in its alpha) blended onto what's under it.
ER_INLINE vec4 er_blend(vec4 src, vec4 dst, int mode) {
    if (mode == ER_BLEND_NORMAL) return er_over(src, dst);
    if (src.w <= 0.0) return dst;
    vec3 s = er_unpremultiply(src);
    vec3 b = er_unpremultiply(dst);
    vec3 m;
    if (mode == ER_BLEND_HUE) m = er_set_lum(er_set_sat(s, er_sat(b)), er_lum(b));
    else if (mode == ER_BLEND_SATURATION) m = er_set_lum(er_set_sat(b, er_sat(s)), er_lum(b));
    else if (mode == ER_BLEND_COLOR) m = er_set_lum(s, er_lum(b));
    else if (mode == ER_BLEND_LUMINOSITY) m = er_set_lum(b, er_lum(s));
    else m = vec3(er_blend_channel(mode, b.x, s.x), er_blend_channel(mode, b.y, s.y), er_blend_channel(mode, b.z, s.z));
    float as = src.w;
    float ab = dst.w;
    float both = as * ab;
    return vec4(src.x * (1.0 - ab) + dst.x * (1.0 - as) + both * m.x,
                src.y * (1.0 - ab) + dst.y * (1.0 - as) + both * m.y,
                src.z * (1.0 - ab) + dst.z * (1.0 - as) + both * m.z,
                as + ab - both);
}

/// The canvas at point P: opaque black, then every layer bottom first.
ER_INLINE vec4 er_composite(vec2 P, ErFrame F) {
    vec4 out_ = vec4(0.0, 0.0, 0.0, 1.0);
    for (int i = 0; i < F.layerCount; i++) {
        ER_IN(ErLayer) L = er_layer(i);
        vec4 c = er_layer_color(L, P, F);
        if (c.w > 0.0 || c.x != 0.0 || c.y != 0.0 || c.z != 0.0) {
#ifndef ER_NO_EFFECTS
            out_ = er_blend(c, out_, L.blend);
#else
            out_ = er_over(c, out_);
#endif
        }
    }
    return out_;
}

/// The canvas pixel (x, y), transparent outside the canvas.
ER_INLINE vec4 er_canvas_pixel(int x, int y, ErFrame F) {
    if (x < 0 || y < 0 || x >= F.canvasW || y >= F.canvasH) return vec4(0.0);
    return er_composite(vec2(float(x) + 0.5, float(y) + 0.5), F);
}

/// One output pixel: the canvas through the output's window (resampled when the window sits between
/// pixels, as Core Image's translate does), then the captions on top, in the output's own frame.
ER_INLINE vec4 er_output_pixel(int x, int y) {
    ErFrame F = er_frame();
#ifdef ER_WHOLE_WINDOW
    vec4 c = er_canvas_pixel(x + int(F.offsetX), y + int(F.offsetY), F);
#else
    bool whole = F.offsetX == floor(F.offsetX) && F.offsetY == floor(F.offsetY);
    ivec2 p0 = ivec2(x + int(F.offsetX), y + int(F.offsetY));
    vec2 f = vec2(0.0, 0.0);
    if (!whole) er_bilinear_taps(float(x) + 0.5 + F.offsetX, float(y) + 0.5 + F.offsetY, p0, f);
    // The canvas pixel and the ones right, below and diagonally; one with no weight takes its neighbour's value. A loop,
    // so the compositor is in the shader once: drivers inline every call, and took over a minute to compile five of them.
    vec4 a = vec4(0.0);
    vec4 b = vec4(0.0);
    vec4 cc = vec4(0.0);
    vec4 d = vec4(0.0);
    for (int k = 0; k < 4; k++) {
        int dx = k & 1;
        int dy = k >> 1;
        if ((dx == 1 && f.x == 0.0) || (dy == 1 && f.y == 0.0)) continue;
        vec4 v = er_canvas_pixel(p0.x + dx, p0.y + dy, F);
        if (k == 0) { a = v; b = v; cc = v; }
        if (k == 1) b = v;
        if (k == 2) cc = v;
        d = v;
    }
    vec4 c = whole ? a : er_bilerp(a, b, cc, d, f);
#endif
    for (int i = 0; i < F.captionCount; i++) {
        ER_IN(ErLayer) L = er_layer(F.firstCaption + i);
        ErSource s = er_source(L.source);
        int u = x - L.pixX;
        int v = y - L.pixY;
        if (u >= 0 && v >= 0 && u < s.width && v < s.height) {
            vec4 t = er_texel(s, u, v);
            if (F.hdr != ER_HDR_OFF) t = er_to_working(t, ER_TF_SRGB);
            c = er_over(t * L.opacity, c);
        }
    }
    // An HDR project: written as HLG, or shown as Rec.709 on a screen without HDR.
    if (F.hdr != ER_HDR_OFF) c = er_from_working(c, F.hdr);
    return c;
}

/// Which output pixel one of the scopes' points is (ER_SCOPE_W × ER_SCOPE_H of them, spread over the output).
ER_INLINE ivec2 er_scope_place(int x, int y, int outW, int outH) {
    return ivec2((2 * x + 1) * outW / (2 * ER_SCOPE_W), (2 * y + 1) * outH / (2 * ER_SCOPE_H));
}

/// A finished pixel's red, green and blue as the scopes see them, 0 to 255, in one number from the lowest byte.
ER_INLINE int er_scope_levels(vec4 c, int hdr) {
    return er_scope_level(c.x, hdr) | (er_scope_level(c.y, hdr) << 8) | (er_scope_level(c.z, hdr) << 16);
}
