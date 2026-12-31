#include "render.h"
#include "render_internal.h"
#include "core.h"
#include "stb_image.h" // declarations only (implementation in render.cpp)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace fx {

// ================= textures =================
TexPtr Renderer::makeTexture(int w, int h, const uint8_t* rgba) {
    auto t = std::make_shared<Texture>();
    t->w = w; t->h = h;
    t->px.assign(rgba, rgba + (size_t)w * h * 4);
    return t;
}
TexPtr Renderer::loadTex(const std::string& path) {
    auto it = texCache_.find(path);
    if (it != texCache_.end()) return it->second;
    TexPtr t;
    std::vector<uint8_t> bytes;
    if (readWholeFile(path, bytes)) {
        int w = 0, h = 0, ch = 0;
        uint8_t* data = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &h, &ch, 4);
        if (data) {
            t = makeTexture(w, h, data);
            free(data);
        }
    }
    texCache_[path] = t;
    return t;
}
TexPtr Renderer::promptTex(const std::string& device, const std::string& name) {
    std::string key = device + "/" + name;
    auto it = promptCache_.find(key);
    if (it != promptCache_.end()) return it->second;
    std::string path = "romfs:/assets/prompts/" + device + "/" + name + ".png";
    TexPtr t;
    std::vector<uint8_t> bytes;
    if (readWholeFile(path, bytes)) {
        int w = 0, h = 0, ch = 0;
        uint8_t* data = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &h, &ch, 4);
        if (data) { t = makeTexture(w, h, data); free(data); }
    }
    promptCache_[key] = t;
    return t;
}
TexPtr Renderer::cursorTex(const std::string& name) {
    std::string key = "cursor/" + name;
    auto it = promptCache_.find(key);
    if (it != promptCache_.end()) return it->second;
    std::string path = "romfs:/assets/cursors/" + name + ".png";
    TexPtr t;
    std::vector<uint8_t> bytes;
    if (readWholeFile(path, bytes)) {
        int w = 0, h = 0, ch = 0;
        uint8_t* data = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &h, &ch, 4);
        if (data) { t = makeTexture(w, h, data); free(data); }
    }
    promptCache_[key] = t;
    return t;
}
void Renderer::texSize(TexPtr t, int& w, int& h) const {
    if (t) { w = t->w; h = t->h; }
    else { w = h = 0; }
}
void Renderer::sampleBilinear(TexPtr t, float fx, float fy, uint8_t out[4]) const {
    float x = std::max(0.0f, std::min((float)t->w - 1.0f, fx));
    float y = std::max(0.0f, std::min((float)t->h - 1.0f, fy));
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    int x1 = std::min(x0 + 1, t->w - 1), y1 = std::min(y0 + 1, t->h - 1);
    float tx = x - x0, ty = y - y0;
    const uint8_t* p00 = &t->px[((size_t)y0 * t->w + x0) * 4];
    const uint8_t* p10 = &t->px[((size_t)y0 * t->w + x1) * 4];
    const uint8_t* p01 = &t->px[((size_t)y1 * t->w + x0) * 4];
    const uint8_t* p11 = &t->px[((size_t)y1 * t->w + x1) * 4];
    float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
    for (int i = 0; i < 4; i++)
        out[i] = (uint8_t)(p00[i] * w00 + p10[i] * w10 + p01[i] * w01 + p11[i] * w11 + 0.5f);
}
void Renderer::drawTexRegion(TexPtr t, int sx0, int sy0, int sw, int sh,
                             int dx0, int dy0, int dx1, int dy1, const Color& tint, float alphaMul) {
    if (!t || sw <= 0 || sh <= 0) return;
    int dw = dx1 - dx0, dh = dy1 - dy0;
    if (dw <= 0 || dh <= 0) return;
    int cx0 = std::max(dx0, clipX0_), cy0 = std::max(dy0, clipY0_);
    int cx1 = std::min(dx1, clipX1_), cy1 = std::min(dy1, clipY1_);
    if (cx1 <= cx0 || cy1 <= cy0) return;
    float tr = tint.r / 255.0f, tg = tint.g / 255.0f, tb = tint.b / 255.0f;
    float ta = (tint.a / 255.0f) * alphaMul;
    bool whiteTint = (tint.r == 255 && tint.g == 255 && tint.b == 255);
    // 1:1 white-tint fast path: opaque runs are memcpy'd (RGBA8 texel layout
    // matches the framebuffer word layout exactly on little-endian).
    if (whiteTint && alphaMul == 1.0f && tint.a == 255 && sw == dw && sh == dh) {
        for (int yy = cy0; yy < cy1; yy++) {
            int sy = sy0 + (yy - dy0);
            const uint8_t* srow = &t->px[(size_t)sy * t->w * 4];
            uint32_t* drow = fb_ + (size_t)yy * FW;
            int xx = cx0;
            while (xx < cx1) {
                const uint8_t* sp = srow + (size_t)(sx0 + (xx - dx0)) * 4;
                if (sp[3] == 255) {
                    int runStart = xx;
                    const uint8_t* rp = sp;
                    while (xx < cx1 && rp[3] == 255) { xx++; rp += 4; }
                    memcpy(&drow[runStart], sp, (size_t)(xx - runStart) * 4);
                } else if (sp[3] == 0) {
                    xx++;
                } else {
                    uint32_t sa255 = sp[3];
                    uint32_t ia = 255u - sa255;
                    uint32_t d = drow[xx];
                    uint32_t r = div255u((uint32_t)sp[0] * sa255 + (d & 0xFFu) * ia);
                    uint32_t g = div255u((uint32_t)sp[1] * sa255 + ((d >> 8) & 0xFFu) * ia);
                    uint32_t b = div255u((uint32_t)sp[2] * sa255 + ((d >> 16) & 0xFFu) * ia);
                    drow[xx] = (255u << 24) | (b << 16) | (g << 8) | r;
                    xx++;
                }
            }
        }
        return;
    }
    bool nearest = (dw >= sw * 0.8f && dh >= sh * 0.8f);
    if (nearest) {
        // fixed-point incremental nearest mapping
        int64_t stepX = (int64_t)sw * 65536 / dw;
        int64_t stepY = (int64_t)sh * 65536 / dh;
        int64_t srcY = (int64_t)(cy0 - dy0) * stepY;
        for (int yy = cy0; yy < cy1; yy++) {
            int sy = sy0 + (int)(srcY >> 16);
            if (sy < 0) sy = 0; if (sy >= sy0 + sh) sy = sy0 + sh - 1;
            int64_t srcX = (int64_t)(cx0 - dx0) * stepX;
            const uint8_t* srow = &t->px[(size_t)sy * t->w * 4];
            uint32_t* drow = fb_ + (size_t)yy * FW;
            for (int xx = cx0; xx < cx1; xx++) {
                int sx = sx0 + (int)(srcX >> 16);
                srcX += stepX;
                if (sx < sx0) sx = sx0; if (sx >= sx0 + sw) sx = sx0 + sw - 1;
                const uint8_t* sp = srow + (size_t)sx * 4;
                if (whiteTint && alphaMul == 1.0f && tint.a == 255) {
                    uint32_t sa255 = sp[3];
                    if (sa255 == 0) continue;
                    if (sa255 >= 255) {
                        drow[xx] = pack(Color(sp[0], sp[1], sp[2], 255));
                    } else {
                        uint32_t ia = 255u - sa255;
                        uint32_t d = drow[xx];
                        uint32_t r = div255u((uint32_t)sp[0] * sa255 + (d & 0xFFu) * ia);
                        uint32_t g = div255u((uint32_t)sp[1] * sa255 + ((d >> 8) & 0xFFu) * ia);
                        uint32_t b = div255u((uint32_t)sp[2] * sa255 + ((d >> 16) & 0xFFu) * ia);
                        drow[xx] = (255u << 24) | (b << 16) | (g << 8) | r;
                    }
                    continue;
                }
                float sa = (sp[3] / 255.0f) * ta;
                if (sa <= 0.003f) continue;
                if (sa >= 0.999f) {
                    drow[xx] = pack(Color((uint8_t)(sp[0] * tr), (uint8_t)(sp[1] * tg), (uint8_t)(sp[2] * tb), 255));
                } else {
                    uint32_t sa255 = (uint32_t)(sa * 255.0f);
                    uint32_t ia = 255u - sa255;
                    uint32_t d = drow[xx];
                    uint32_t r = div255u((uint32_t)(sp[0] * tr) * sa255 + (d & 0xFFu) * ia);
                    uint32_t g = div255u((uint32_t)(sp[1] * tg) * sa255 + ((d >> 8) & 0xFFu) * ia);
                    uint32_t b = div255u((uint32_t)(sp[2] * tb) * sa255 + ((d >> 16) & 0xFFu) * ia);
                    drow[xx] = (255u << 24) | (b << 16) | (g << 8) | r;
                }
            }
            srcY += stepY;
        }
    } else {
        // Fixed-point bilinear (16.16 texel coords, 8-bit fractional weights).
        int64_t stepX = ((int64_t)sw << 16) / dw;
        int64_t stepY = ((int64_t)sh << 16) / dh;
        int64_t startX = ((int64_t)sx0 << 16) - 32768 + stepX / 2 - ((int64_t)(cx0 - dx0) * stepX);
        // Note: iterate from cx0; account skipped left pixels via startX offset above.
        int64_t fy = ((int64_t)sy0 << 16) - 32768 + stepY / 2 + (int64_t)(cy0 - dy0) * stepY;
        int64_t fxBase = ((int64_t)sx0 << 16) - 32768 + stepX / 2;
        (void)startX;
        for (int yy = cy0; yy < cy1; yy++) {
            int yi = (int)(fy >> 16);
            int ty = (int)((fy >> 8) & 0xFF);
            int y0 = std::max(0, std::min(yi, t->h - 1));
            int y1 = std::min(y0 + 1, t->h - 1);
            int wy0 = 255 - ty, wy1 = ty;
            const uint8_t* row0 = &t->px[(size_t)y0 * t->w * 4];
            const uint8_t* row1 = &t->px[(size_t)y1 * t->w * 4];
            int64_t fx = fxBase + (int64_t)(cx0 - dx0) * stepX;
            uint32_t* drow = fb_ + (size_t)yy * FW;
            for (int xx = cx0; xx < cx1; xx++) {
                int xi = (int)(fx >> 16);
                int tx = (int)((fx >> 8) & 0xFF);
                fx += stepX;
                int x0 = std::max(0, std::min(xi, t->w - 1));
                int x1 = std::min(x0 + 1, t->w - 1);
                int wx0 = 255 - tx, wx1 = tx;
                const uint8_t* p00 = row0 + (size_t)x0 * 4;
                const uint8_t* p10 = row0 + (size_t)x1 * 4;
                const uint8_t* p01 = row1 + (size_t)x0 * 4;
                const uint8_t* p11 = row1 + (size_t)x1 * 4;
                int w00 = wx0 * wy0, w10 = wx1 * wy0, w01 = wx0 * wy1, w11 = wx1 * wy1;
                int a = (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) >> 16;
                if (a <= 0) continue;
                int sa = (int)(a * ta);
                if (sa <= 0) continue;
                if (sa >= 255) {
                    int r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
                    int g = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16;
                    int b = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16;
                    drow[xx] = pack(Color((uint8_t)(whiteTint ? r : (int)(r * tr)), (uint8_t)(whiteTint ? g : (int)(g * tg)), (uint8_t)(whiteTint ? b : (int)(b * tb)), 255));
                } else {
                    int r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
                    int g = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16;
                    int b = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16;
                    Color sc((uint8_t)(whiteTint ? r : (int)(r * tr)), (uint8_t)(whiteTint ? g : (int)(g * tg)), (uint8_t)(whiteTint ? b : (int)(b * tb)), (uint8_t)sa);
                    blendPx(xx, yy, sc);
                }
            }
            fy += stepY;
        }
    }
}
void Renderer::drawTex(TexPtr t, float x, float y, float w, float h, const Color& tint, float alphaMul) {
    if (!t) return;
    drawTexRegion(t, 0, 0, t->w, t->h, PX(x), PX(y), PX(x + w), PX(y + h), tint, alphaMul);
}
void Renderer::drawTexCentered(TexPtr t, float cx, float cy, float size, float alphaMul) {
    if (!t || t->w <= 0) return;
    float hh = size * (float)t->h / (float)t->w;
    drawTex(t, cx - size * 0.5f, cy - hh * 0.5f, size, hh, Color(255,255,255), alphaMul);
}
void Renderer::drawTexClip(TexPtr t, int sx, int sy, int sw, int sh, float x, float y, float w, float h, float alphaMul) {
    if (!t) return;
    drawTexRegion(t, sx, sy, sw, sh, PX(x), PX(y), PX(x + w), PX(y + h), Color(255,255,255), alphaMul);
}
TexPtr Renderer::scaledCopy(TexPtr src, int dstW, int dstH) {
    if (!src || dstW <= 0 || dstH <= 0) return nullptr;
    if (src->w == dstW && src->h == dstH) return src;
    // Safety cap: never allocate a texture vastly larger than the source
    // (callers drawing it scaled will just bilinear-upscale the original).
    int64_t dstPx = (int64_t)dstW * dstH;
    int64_t srcPx = (int64_t)src->w * src->h;
    if (dstPx > std::max<int64_t>(srcPx, 16 * 1024 * 1024)) return src;
    auto out = std::make_shared<Texture>();
    out->w = dstW; out->h = dstH;
    out->px.assign((size_t)dstW * dstH * 4, 0);
    if (dstW <= src->w && dstH <= src->h) {
        // Area-average (box) downscale: proper anti-aliasing when shrinking
        // glyphs/thumbnails, instead of point-sampled bilinear aliasing.
        for (int yy = 0; yy < dstH; yy++) {
            int sy0 = (int)((int64_t)yy * src->h / dstH);
            int sy1 = (int)((int64_t)(yy + 1) * src->h / dstH);
            if (sy1 <= sy0) sy1 = sy0 + 1;
            if (sy1 > src->h) sy1 = src->h;
            for (int xx = 0; xx < dstW; xx++) {
                int sx0 = (int)((int64_t)xx * src->w / dstW);
                int sx1 = (int)((int64_t)(xx + 1) * src->w / dstW);
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sx1 > src->w) sx1 = src->w;
                uint64_t sr = 0, sg = 0, sb = 0, sa = 0;
                for (int sy = sy0; sy < sy1; sy++) {
                    const uint8_t* row = &src->px[(size_t)sy * src->w * 4];
                    for (int sx = sx0; sx < sx1; sx++) {
                        const uint8_t* p = row + (size_t)sx * 4;
                        sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3];
                    }
                }
                uint64_t cnt = (uint64_t)(sx1 - sx0) * (uint64_t)(sy1 - sy0);
                uint8_t* d = &out->px[((size_t)yy * dstW + xx) * 4];
                d[0] = (uint8_t)((sr + cnt / 2) / cnt);
                d[1] = (uint8_t)((sg + cnt / 2) / cnt);
                d[2] = (uint8_t)((sb + cnt / 2) / cnt);
                d[3] = (uint8_t)((sa + cnt / 2) / cnt);
            }
        }
        return out;
    }
    for (int yy = 0; yy < dstH; yy++) {
        float fy = ((yy + 0.5f) * (float)src->h / (float)dstH) - 0.5f;
        for (int xx = 0; xx < dstW; xx++) {
            float fx = ((xx + 0.5f) * (float)src->w / (float)dstW) - 0.5f;
            uint8_t s[4];
            sampleBilinear(src, fx, fy, s);
            uint8_t* d = &out->px[((size_t)yy * dstW + xx) * 4];
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        }
    }
    return out;
}
TexPtr Renderer::prescale(TexPtr src, int pw, int ph) {
    if (!src || pw <= 0 || ph <= 0) return nullptr;
    if (src->w == pw && src->h == ph) return src;
    char keybuf[96];
    snprintf(keybuf, sizeof(keybuf), "pre:%p:%dx%d", (const void*)src.get(), pw, ph);
    std::string key = keybuf;
    auto it = promptCache_.find(key);
    if (it != promptCache_.end()) return it->second;
    TexPtr out = scaledCopy(src, pw, ph);
    if (promptCache_.size() > 400) promptCache_.clear();
    promptCache_[key] = out;
    return out;
}
TexPtr Renderer::scaleToFit(TexPtr src, int maxDim) {
    if (!src) return nullptr;
    int m = std::max(src->w, src->h);
    if (m <= maxDim) return src;
    float sc = (float)maxDim / (float)m;
    int nw = std::max(1, (int)lround(src->w * sc));
    int nh = std::max(1, (int)lround(src->h * sc));
    return scaledCopy(src, nw, nh);
}
void Renderer::drawImageRR(TexPtr t, float x, float y, float w, float h, float radius, const Color& bgBehind) {
    (void)bgBehind;
    if (!t || w <= 0 || h <= 0) return;
    int dx0 = PX(x), dy0 = PX(y), dx1 = PX(x + w), dy1 = PX(y + h);
    int r = PX(std::min(radius, std::min(w, h) * 0.5f));
    int dw = dx1 - dx0, dh = dy1 - dy0;
    if (dw <= 0 || dh <= 0) return;
    // cover-fit source window
    float srcScale = std::max((float)dw / (float)t->w, (float)dh / (float)t->h);
    float srcW = dw / srcScale, srcH = dh / srcScale;
    float srcX0 = (t->w - srcW) * 0.5f, srcY0 = (t->h - srcH) * 0.5f;
    int64_t stepX = (int64_t)(srcW * 65536.0) / dw;
    int64_t stepY = (int64_t)(srcH * 65536.0) / dh;
    int64_t srcY = (int64_t)(srcY0 * 65536.0);
    // Skip source rows above the clip rect, or the visible part restarts at
    // the image top pinned to the clip edge (parallax while scrolling).
    int yy0 = std::max(dy0, clipY0_);
    srcY += (int64_t)(yy0 - dy0) * stepY;
    for (int yy = yy0; yy < std::min(dy1, clipY1_); yy++) {
        float l, rgt;
        if (!spanRR(yy, dx0, dy0, dx1, dy1, r, l, rgt)) { srcY += stepY; continue; }
        int sx0 = std::max(clipX0_, (int)ceilf(l));
        int sx1 = std::min(clipX1_, (int)floorf(rgt));
        int sy = (int)(srcY >> 16);
        if (sy < 0) sy = 0; if (sy >= t->h) sy = t->h - 1;
        const uint8_t* srow = &t->px[(size_t)sy * t->w * 4];
        int64_t srcX = (int64_t)(srcX0 * 65536.0) + (int64_t)(sx0 - dx0) * stepX;
        for (int xx = sx0; xx < sx1; xx++) {
            int sxi = (int)(srcX >> 16);
            srcX += stepX;
            if (sxi < 0) sxi = 0; if (sxi >= t->w) sxi = t->w - 1;
            const uint8_t* sp = srow + (size_t)sxi * 4;
            if (sp[3] == 0) continue;
            if (sp[3] == 255) {
                fb_[(size_t)yy * FW + xx] = pack(Color(sp[0], sp[1], sp[2], 255));
            } else {
                Color sc(sp[0], sp[1], sp[2], sp[3]);
                blendPx(xx, yy, sc);
            }
        }
        srcY += stepY;
    }
}

} // namespace fx
