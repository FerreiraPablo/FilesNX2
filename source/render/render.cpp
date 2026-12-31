#include "render.h"
#include "core.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace fx {

static int fontSlotFor(int weight) {
    if (weight == fx::fw::medium) return 1;
    if (weight == fx::fw::semibold) return 2;
    if (weight == fx::fw::bold) return 3;
    return 0;
}

// ================= setup =================
static bool readWholeFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    out.resize((size_t)n);
    size_t r = fread(out.data(), 1, (size_t)n, f);
    fclose(f);
    return r == (size_t)n;
}
static int ttfUnitsPerEm(const std::vector<uint8_t>& ttf) {
    if (ttf.size() < 12) return 2048;
    auto u16 = [&](size_t off) -> int { return (ttf[off] << 8) | ttf[off + 1]; };
    int numTables = u16(4);
    for (int i = 0; i < numTables; i++) {
        size_t rec = 12 + (size_t)i * 16;
        if (rec + 16 > ttf.size()) break;
        if (!memcmp(&ttf[rec], "head", 4)) {
            size_t off = ((size_t)u16(rec + 8) << 16) | (size_t)u16(rec + 10);
            if (off + 20 <= ttf.size()) {
                int upem = u16(off + 18);
                if (upem > 0) return upem;
            }
        }
    }
    return 2048;
}
static const char* fontPathForSlot(int slot) {
    switch (slot) {
        case 1: return "romfs:/assets/fonts/Inter-Medium.ttf";
        case 2: return "romfs:/assets/fonts/Inter-SemiBold.ttf";
        case 3: return "romfs:/assets/fonts/Inter-Bold.ttf";
        case 4: return "romfs:/assets/fonts/Inter-Italic.ttf";
        case 5: return "romfs:/assets/fonts/Inter-MediumItalic.ttf";
        case 6: return "romfs:/assets/fonts/Inter-SemiBoldItalic.ttf";
        case 7: return "romfs:/assets/fonts/Inter-BoldItalic.ttf";
        default: return "romfs:/assets/fonts/Inter-Regular.ttf";
    }
}

bool Renderer::init(SDL_Renderer* r) {
    r_ = r;
    fb_ = (uint32_t*)aligned_alloc(64, (size_t)FW * FH * sizeof(uint32_t));
    if (!fb_) return false;
    memset(fb_, 0, (size_t)FW * FH * sizeof(uint32_t));
    if (r_) {
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(r_, &info) == 0) {
            char buf[128];
            snprintf(buf, sizeof(buf), "renderer driver=%s accelerated=%d software=%d", info.name,
                     (info.flags & SDL_RENDERER_ACCELERATED) ? 1 : 0,
                     (info.flags & SDL_RENDERER_SOFTWARE) ? 1 : 0);
            bootLog(buf);
        }
        streamTex_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, FW, FH);
        if (streamTex_) SDL_SetTextureBlendMode(streamTex_, SDL_BLENDMODE_NONE);
        bootLog(streamTex_ ? "streamTex created ok" : "streamTex creation FAILED");
    }
    for (int s = 0; s < 8; s++) {
        if (readWholeFile(fontPathForSlot(s), fontTtf_[s])) {
            auto* info = new stbtt_fontinfo();
            if (stbtt_InitFont(info, fontTtf_[s].data(), stbtt_GetFontOffsetForIndex(fontTtf_[s].data(), 0))) {
                fontInfo_[s] = info;
                fontUpem_[s] = ttfUnitsPerEm(fontTtf_[s]);
                fontReady_[s] = true;
            } else {
                delete info;
            }
        }
    }
    return true;
}

void Renderer::shutdown() {
    if (streamTex_) { SDL_DestroyTexture(streamTex_); streamTex_ = nullptr; }
    free(fb_); fb_ = nullptr;
    textCache_.clear();
    texCache_.clear();
    promptCache_.clear();
    for (int s = 0; s < 8; s++) { delete (stbtt_fontinfo*)fontInfo_[s]; fontInfo_[s] = nullptr; fontReady_[s] = false; }
    advanceCache_.clear();
}

void Renderer::beginFrame() {
    clipX0_ = 0; clipY0_ = 0; clipX1_ = FW; clipY1_ = FH;
    if (textCache_.size() > 900) textCache_.clear();
    if (advanceCache_.size() > 30000) advanceCache_.clear();
}

void Renderer::clear(const Color& c) {
    if (!fb_) return;
    uint32_t v = pack(Color(c.r, c.g, c.b, 255));
    uint64_t pair = ((uint64_t)v << 32) | v;
    uint64_t* rows = (uint64_t*)fb_;
    size_t n = (size_t)FW * FH / 2;
    for (size_t i = 0; i < n; i++) rows[i] = pair;
}

void Renderer::present() {
    if (!r_ || !fb_) return;
    uint64_t t0 = SDL_GetPerformanceCounter();
    if (streamTex_) {
        SDL_UpdateTexture(streamTex_, nullptr, fb_, FW * (int)sizeof(uint32_t));
        SDL_RenderCopy(r_, streamTex_, nullptr, nullptr);
    } else {
        // Fallback: owned surface upload (slower, still correct).
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, FW, FH, 32, SDL_PIXELFORMAT_RGBA32);
        if (!surf) return;
        memcpy(surf->pixels, fb_, (size_t)FW * FH * sizeof(uint32_t));
        SDL_Texture* tex = SDL_CreateTextureFromSurface(r_, surf);
        SDL_FreeSurface(surf);
        if (!tex) return;
        SDL_RenderCopy(r_, tex, nullptr, nullptr);
        uint64_t t1 = SDL_GetPerformanceCounter();
        float ms = (float)(t1 - t0) * 1000.0f / (float)SDL_GetPerformanceFrequency();
        presentMsEma_ += (ms - presentMsEma_) * 0.05f;
        SDL_RenderPresent(r_);
        SDL_DestroyTexture(tex);
        return;
    }
    uint64_t t1 = SDL_GetPerformanceCounter();
    float ms = (float)(t1 - t0) * 1000.0f / (float)SDL_GetPerformanceFrequency();
    presentMsEma_ += (ms - presentMsEma_) * 0.05f;
    SDL_RenderPresent(r_);
}

void Renderer::noteFrame(float dt) {
    if (dt <= 0) return;
    float ms = dt * 1000.0f;
    fpsEma_ += (ms - fpsEma_) * 0.05f;
    fps_ = fpsEma_ > 0.01f ? 1000.0f / fpsEma_ : 60.0f;
}

// ================= pixel helpers =================
static inline uint32_t div255u(uint32_t v) { return (v + 1u + (v >> 8)) >> 8; }

void Renderer::blendPx(int x, int y, const Color& c, uint8_t extraA) {
    if (x < clipX0_ || x >= clipX1_ || y < clipY0_ || y >= clipY1_) return;
    uint32_t a = (uint32_t)c.a * extraA / 255u;
    uint32_t* dst = &fb_[(size_t)y * FW + x];
    if (a == 0) return;
    if (a >= 255) { *dst = pack(Color(c.r, c.g, c.b, 255)); return; }
    uint32_t d = *dst;
    uint32_t ia = 255u - a;
    uint32_t r = div255u((uint32_t)c.r * a + (d & 0xFFu) * ia);
    uint32_t g = div255u((uint32_t)c.g * a + ((d >> 8) & 0xFFu) * ia);
    uint32_t b = div255u((uint32_t)c.b * a + ((d >> 16) & 0xFFu) * ia);
    *dst = (255u << 24) | (b << 16) | (g << 8) | r;
}

void Renderer::fillSpan(int y, int x0, int x1, const Color& c) {
    if (y < clipY0_ || y >= clipY1_) return;
    if (x0 < clipX0_) x0 = clipX0_;
    if (x1 > clipX1_) x1 = clipX1_;
    if (x1 <= x0) return;
    uint32_t* row = fb_ + (size_t)y * FW + x0;
    int w = x1 - x0;
    if (c.a >= 255) {
        uint32_t v = pack(Color(c.r, c.g, c.b, 255));
        uint64_t pair = ((uint64_t)v << 32) | v;
        int i = 0;
        if (((uintptr_t)row & 7u) && i < w) row[i++] = v;
        uint64_t* r64 = (uint64_t*)(row + i);
        int pairs = (w - i) >> 1;
        for (int p = 0; p < pairs; p++) r64[p] = pair;
        i += pairs << 1;
        if (i < w) row[i] = v;
    } else {
        // inline blend (span already clamped to clip rect)
        uint32_t a = c.a;
        uint32_t ia = 255u - a;
        for (int i = 0; i < w; i++) {
            uint32_t d = row[i];
            uint32_t r = div255u((uint32_t)c.r * a + (d & 0xFFu) * ia);
            uint32_t g = div255u((uint32_t)c.g * a + ((d >> 8) & 0xFFu) * ia);
            uint32_t b = div255u((uint32_t)c.b * a + ((d >> 16) & 0xFFu) * ia);
            row[i] = (255u << 24) | (b << 16) | (g << 8) | r;
        }
    }
}

void Renderer::fillSpanAA(int y, float x0, float x1, const Color& c) {
    int ix0 = (int)ceilf(x0);
    int ix1 = (int)floorf(x1);
    if (ix1 > ix0) fillSpan(y, ix0, ix1, c);
    int lx = (int)floorf(x0);
    float lcov = 1.0f - (x0 - (float)lx);
    if (lcov > 0.01f) blendPx(lx, y, c, (uint8_t)(lcov * 255.0f));
    int rx = (int)floorf(x1);
    float rcov = x1 - (float)rx;
    if (rx != lx && rcov > 0.01f) blendPx(rx, y, c, (uint8_t)(rcov * 255.0f));
}

void Renderer::fillRectPhys(int x0, int y0, int x1, int y1, const Color& c) {
    if (y0 < clipY0_) y0 = clipY0_;
    if (y1 > clipY1_) y1 = clipY1_;
    for (int y = y0; y < y1; y++) fillSpan(y, x0, x1, c);
}

// Horizontal span of a rounded rect at physical row y (pixel-centre test).
bool Renderer::spanRR(int y, int x0, int y0, int x1, int y1, int r, float& left, float& right) {
    float cy = y + 0.5f;
    float dyTop = (y0 + r) - cy;
    float dyBot = cy - (y1 - r);
    float dy = std::max(dyTop, dyBot);
    float inset = 0.0f;
    if (dy > 0 && r > 0) {
        float v = (float)r * r - dy * dy;
        inset = v > 0 ? (float)r - sqrtf(v) : (float)r;
    }
    left = x0 + inset;
    right = x1 - inset;
    return right > left;
}

// ================= shapes (design coords) =================
void Renderer::drawRect(float x, float y, float w, float h, const Color& c) {
    fillRectPhys(PX(x), PX(y), PX(x + w), PX(y + h), c);
}
void Renderer::drawRectOutline(float x, float y, float w, float h, const Color& c, float lw) {
    float t = lw;
    drawRect(x, y, w, t, c);
    drawRect(x, y + h - t, w, t, c);
    drawRect(x, y, t, h, c);
    drawRect(x + w - t, y, t, h, c);
}
void Renderer::drawRR(float x, float y, float w, float h, float radius, const Color& c) {
    if (w <= 0 || h <= 0) return;
    int x0 = PX(x), y0 = PX(y), x1 = PX(x + w), y1 = PX(y + h);
    int r = PX(std::min(radius, std::min(w, h) * 0.5f));
    if (r < 1) { fillRectPhys(x0, y0, x1, y1, c); return; }
    for (int yy = std::max(y0, clipY0_); yy < std::min(y1, clipY1_); yy++) {
        float l, rgt;
        if (spanRR(yy, x0, y0, x1, y1, r, l, rgt)) fillSpanAA(yy, l, rgt, c);
    }
}
void Renderer::drawRROutline(float x, float y, float w, float h, float radius, const Color& c, float lw) {
    int x0 = PX(x), y0 = PX(y), x1 = PX(x + w), y1 = PX(y + h);
    int r = PX(std::min(radius, std::min(w, h) * 0.5f));
    int t = std::max(1, PX(lw));
    int ix0 = x0 + t, iy0 = y0 + t, ix1 = x1 - t, iy1 = y1 - t;
    int ir = std::max(0, r - t);
    for (int yy = std::max(y0, clipY0_); yy < std::min(y1, clipY1_); yy++) {
        float l, rgt;
        if (!spanRR(yy, x0, y0, x1, y1, r, l, rgt)) continue;
        if (yy >= iy0 && yy < iy1 && ir >= 0 && ix1 > ix0) {
            float il, irgt;
            if (spanRR(yy, ix0, iy0, ix1, iy1, ir, il, irgt)) {
                fillSpanAA(yy, l, il, c);
                fillSpanAA(yy, irgt, rgt, c);
                continue;
            }
        }
        fillSpanAA(yy, l, rgt, c);
    }
}
void Renderer::drawShadow(float x, float y, float w, float h, float radius, const Color& c, float expand) {
    // Cached SDF shadow texture per (size, radius, expand, colour); blitted
    // 1:1 each frame instead of per-pixel SDF evaluation.
    int pad = PX(expand * 1.2f);
    int coreW = PX(w), coreH = PX(h);
    int tw = coreW + pad * 2, th = coreH + pad * 2;
    if (tw <= 0 || th <= 0) return;
    char keybuf[128];
    snprintf(keybuf, sizeof(keybuf), "%dx%d r%d e%d c%08x", coreW, coreH, PX(radius), PX(expand), colorKey(c));
    std::string key = keybuf;
    auto it = shadowCache_.find(key);
    TexPtr tex;
    if (it != shadowCache_.end()) {
        tex = it->second;
    } else {
        tex = std::make_shared<Texture>();
        tex->w = tw; tex->h = th;
        tex->px.assign((size_t)tw * th * 4, 0);
        float hx = coreW * 0.5f, hy = coreH * 0.5f;
        float ccx = pad + hx, ccy = pad + hy;
        float r = (float)PX(radius);
        float blur = std::max(4.0f, (float)PX(expand));
        for (int yy = 0; yy < th; yy++) {
            for (int xx = 0; xx < tw; xx++) {
                float qx = fabsf((xx + 0.5f) - ccx) - (hx - r);
                float qy = fabsf((yy + 0.5f) - ccy) - (hy - r);
                float ax = std::max(qx, 0.0f), ay = std::max(qy, 0.0f);
                float d = sqrtf(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - r;
                float t = 1.0f - std::max(0.0f, std::min(1.0f, (d + blur * 0.5f) / blur));
                t = t * t * (3.0f - 2.0f * t);
                if (t <= 0.003f) continue;
                uint8_t* dst = &tex->px[((size_t)yy * tw + xx) * 4];
                dst[0] = c.r; dst[1] = c.g; dst[2] = c.b;
                dst[3] = (uint8_t)(t * (float)c.a + 0.5f);
            }
        }
        if (shadowCache_.size() > 24) shadowCache_.clear();
        shadowCache_[key] = tex;
    }
    float dyOff = expand * 0.35f;
    drawTex(tex, x - expand * 1.2f, y - expand * 1.2f + dyOff, w + expand * 2.4f, h + expand * 2.4f);
}

void Renderer::captureScrim(const Color& scrim) {
    if (!fb_) return;
    scrimBuf_.assign(fb_, fb_ + (size_t)FW * FH);
    uint32_t a = scrim.a;
    uint32_t ia = 255u - a;
    for (size_t i = 0; i < scrimBuf_.size(); i++) {
        uint32_t d = scrimBuf_[i];
        uint32_t r = div255u((uint32_t)scrim.r * a + (d & 0xFFu) * ia);
        uint32_t g = div255u((uint32_t)scrim.g * a + ((d >> 8) & 0xFFu) * ia);
        uint32_t b = div255u((uint32_t)scrim.b * a + ((d >> 16) & 0xFFu) * ia);
        scrimBuf_[i] = (255u << 24) | (b << 16) | (g << 8) | r;
    }
    scrimValid_ = true;
}
void Renderer::restoreScrim() {
    if (scrimValid_ && fb_) memcpy(fb_, scrimBuf_.data(), (size_t)FW * FH * sizeof(uint32_t));
}
void Renderer::drawCircleFill(float cx, float cy, float r, const Color& c) {
    if (r <= 0) return;
    float pcx = PX(cx), pcy = PX(cy), pr = PX(r);
    int y0 = (int)floorf(pcy - pr), y1 = (int)ceilf(pcy + pr);
    for (int yy = std::max(y0, clipY0_); yy < std::min(y1, clipY1_); yy++) {
        float dy = (yy + 0.5f) - pcy;
        float v = pr * pr - dy * dy;
        if (v < 0) continue;
        float dx = sqrtf(v);
        fillSpanAA(yy, pcx - dx, pcx + dx, c);
    }
}
void Renderer::drawCircleRing(float cx, float cy, float r, const Color& c, float lw) {
    float pcx = PX(cx), pcy = PX(cy), pr = PX(r);
    float pir = std::max(0.0f, (float)PX(r - lw));
    int y0 = (int)floorf(pcy - pr), y1 = (int)ceilf(pcy + pr);
    for (int yy = std::max(y0, clipY0_); yy < std::min(y1, clipY1_); yy++) {
        float dy = (yy + 0.5f) - pcy;
        float vo = pr * pr - dy * dy;
        if (vo < 0) continue;
        float dxo = sqrtf(vo);
        float lo = pcx - dxo, hi = pcx + dxo;
        float vi = pir * pir - dy * dy;
        if (vi <= 0) { fillSpanAA(yy, lo, hi, c); continue; }
        float dxi = sqrtf(vi);
        fillSpanAA(yy, lo, pcx - dxi, c);
        fillSpanAA(yy, pcx + dxi, hi, c);
    }
}
void Renderer::drawEllipseFill(float cx, float cy, float rx, float ry, const Color& c) {
    if (rx <= 0 || ry <= 0) return;
    float pcx = PX(cx), pcy = PX(cy), prx = PX(rx), pry = PX(ry);
    int y0 = (int)floorf(pcy - pry), y1 = (int)ceilf(pcy + pry);
    for (int yy = std::max(y0, clipY0_); yy < std::min(y1, clipY1_); yy++) {
        float dy = ((yy + 0.5f) - pcy) / pry;
        float v = 1.0f - dy * dy;
        if (v < 0) continue;
        float dx = sqrtf(v) * prx;
        fillSpanAA(yy, pcx - dx, pcx + dx, c);
    }
}
void Renderer::drawLine(float x1, float y1, float x2, float y2, const Color& c, float lw) {
    float dx = x2 - x1, dy = y2 - y1;
    float len = sqrtf(dx * dx + dy * dy);
    float rad = lw * 0.5f;
    if (len < 0.01f) { drawCircleFill(x1, y1, rad, c); return; }
    int steps = std::max(1, (int)ceilf(len * 2.0f));
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        drawCircleFill(x1 + dx * t, y1 + dy * t, rad, c);
    }
}
void Renderer::drawPolyline(const std::vector<std::pair<float,float>>& pts, const Color& c, float lw, bool close) {
    for (size_t i = 1; i < pts.size(); i++)
        drawLine(pts[i-1].first, pts[i-1].second, pts[i].first, pts[i].second, c, lw);
    if (close && pts.size() > 2)
        drawLine(pts.back().first, pts.back().second, pts[0].first, pts[0].second, c, lw);
}
void Renderer::drawPolyFill(const std::vector<std::pair<float,float>>& pts, const Color& c) {
    if (pts.size() < 3) return;
    std::vector<std::pair<float,float>> pp;
    for (auto& p : pts) pp.push_back({PX(p.first), PX(p.second)});
    float minY = 1e9f, maxY = -1e9f;
    for (auto& p : pp) { minY = std::min(minY, p.second); maxY = std::max(maxY, p.second); }
    for (int yy = (int)floorf(minY); yy <= (int)ceilf(maxY); yy++) {
        float y = yy + 0.5f;
        float xs[64]; int n = 0;
        for (size_t i = 0; i < pp.size(); i++) {
            auto a = pp[i], b = pp[(i + 1) % pp.size()];
            if ((a.second <= y && b.second > y) || (b.second <= y && a.second > y)) {
                float t = (y - a.second) / (b.second - a.second);
                if (n < 64) xs[n++] = a.first + t * (b.first - a.first);
            }
        }
        std::sort(xs, xs + n);
        for (int i = 1; i < n; i += 2) fillSpanAA(yy, xs[i-1], xs[i], c);
    }
}
void Renderer::setClip(float x, float y, float w, float h) {
    clipX0_ = std::max(0, PX(x));
    clipY0_ = std::max(0, PX(y));
    clipX1_ = std::min(FW, PX(x + w));
    clipY1_ = std::min(FH, PX(y + h));
}
void Renderer::clearClip() { clipX0_ = 0; clipY0_ = 0; clipX1_ = FW; clipY1_ = FH; }

// ================= text (stb_truetype) =================
std::vector<uint32_t> Renderer::decodeUtf8(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0; size_t len = 0;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | ((unsigned char)s[i+1] & 0x3F); len = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | (((unsigned char)s[i+1] & 0x3F) << 6) | ((unsigned char)s[i+2] & 0x3F); len = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) { cp = ((c & 0x07) << 18) | (((unsigned char)s[i+1] & 0x3F) << 12) | (((unsigned char)s[i+2] & 0x3F) << 6) | ((unsigned char)s[i+3] & 0x3F); len = 4; }
        else { cp = 0xFFFD; len = 1; }
        out.push_back(cp);
        i += len;
    }
    return out;
}
std::string Renderer::truncateUtf8(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t n = maxBytes;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return s.substr(0, n);
}
float Renderer::glyphAdvancePx(int slot, int px, uint32_t cp) {
    uint64_t key = ((uint64_t)(uint32_t)slot << 56) | ((uint64_t)(uint32_t)px << 32) | cp;
    auto it = advanceCache_.find(key);
    if (it != advanceCache_.end()) return it->second;
    auto* info = (stbtt_fontinfo*)fontInfo_[slot];
    float scale = (float)px / (float)fontUpem_[slot];
    int idx = stbtt_FindGlyphIndex(info, (int)cp);
    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(info, idx, &adv, &lsb);
    float v = adv * scale;
    advanceCache_[key] = v;
    return v;
}
int Renderer::readySlot(int weight, bool italic) const {
    int base = fontSlotFor(weight);
    int s = italic ? base + 4 : base;
    if (fontReady_[s]) return s;
    return fontReady_[base] ? base : 0;
}

float Renderer::measure(int weight, float size, const std::string& text, bool italic) {
    if (text.empty()) return 0;
    int slot = readySlot(weight, italic);
    if (!fontReady_[slot]) return 0;
    int px = std::max(6, (int)lround(size * 1.5f));
    float total = 0;
    for (uint32_t cp : decodeUtf8(text)) total += glyphAdvancePx(slot, px, cp);
    return total / 1.5f;
}
TextEntry Renderer::renderString(const std::string& text, int weight, float sizeDesign, const Color& c, bool italic) {
    TextEntry entry;
    int slot = readySlot(weight, italic);
    if (!fontReady_[slot] || text.empty()) return entry;
    stbtt_fontinfo* info = (stbtt_fontinfo*)fontInfo_[slot];
    // 2x supersampled rasterization, downscaled bilinearly at draw time:
    // uniform smooth antialiasing at all sizes.
    int px = std::max(12, (int)lround(sizeDesign * 3.0f));
    float scale = (float)px / (float)fontUpem_[slot];
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(info, &asc, &desc, &gap);
    int lineH = (int)ceilf((asc - desc) * scale) + 2;
    int baseline = (int)lround(asc * scale) + 1;
    float totalAdv = 0;
    auto cps = decodeUtf8(text);
    for (uint32_t cp : cps) totalAdv += glyphAdvancePx(slot, px, cp);
    int w = (int)ceilf(totalAdv) + 2;
    if (w < 1) w = 1;
    if (lineH < 1) lineH = 1;
    entry.tex = std::make_shared<Texture>();
    entry.tex->w = w; entry.tex->h = lineH;
    entry.tex->px.assign((size_t)w * lineH * 4, 0);
    entry.w = w; entry.h = lineH;
    float penX = 1.0f;
    for (uint32_t cp : cps) {
        int idx = stbtt_FindGlyphIndex(info, (int)cp);
        int gw = 0, gh = 0, xoff = 0, yoff = 0;
        uint8_t* bmp = stbtt_GetGlyphBitmap(info, scale, scale, idx, &gw, &gh, &xoff, &yoff);
        if (bmp) {
            int gx0 = (int)lround(penX) + xoff;
            int gy0 = baseline + yoff;
            for (int yy = 0; yy < gh; yy++) {
                int dy = gy0 + yy;
                if (dy < 0 || dy >= lineH) continue;
                for (int xx = 0; xx < gw; xx++) {
                    int dx = gx0 + xx;
                    if (dx < 0 || dx >= w) continue;
                    uint8_t a = bmp[(size_t)yy * gw + xx];
                    if (!a) continue;
                    uint8_t* dst = &entry.tex->px[((size_t)dy * w + dx) * 4];
                    dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = a;
                }
            }
            free(bmp);
        }
        penX += glyphAdvancePx(slot, px, cp);
    }
    // Box-downscale the 2x supersampled raster to 1x once (premultiplied
    // average); the cached texture is then blitted 1:1 every frame.
    {
        int w2 = (w + 1) / 2, h2 = (lineH + 1) / 2;
        auto small = std::make_shared<Texture>();
        small->w = w2; small->h = h2;
        small->px.assign((size_t)w2 * h2 * 4, 0);
        const uint8_t* src = entry.tex->px.data();
        for (int y = 0; y < h2; y++) {
            for (int x = 0; x < w2; x++) {
                int pr = 0, pg = 0, pb = 0, pa = 0;
                for (int dy = 0; dy < 2; dy++) {
                    for (int dx = 0; dx < 2; dx++) {
                        int sx = x * 2 + dx, sy = y * 2 + dy;
                        if (sx >= w || sy >= lineH) continue;
                        const uint8_t* sp = src + ((size_t)sy * w + sx) * 4;
                        pr += sp[0] * sp[3];
                        pg += sp[1] * sp[3];
                        pb += sp[2] * sp[3];
                        pa += sp[3];
                    }
                }
                uint8_t* d = &small->px[((size_t)y * w2 + x) * 4];
                if (pa > 0) {
                    d[3] = (uint8_t)((pa + 2) / 4);
                    d[0] = (uint8_t)std::min(255, (pr + pa / 2) / pa);
                    d[1] = (uint8_t)std::min(255, (pg + pa / 2) / pa);
                    d[2] = (uint8_t)std::min(255, (pb + pa / 2) / pa);
                }
            }
        }
        entry.tex = small;
        entry.w = w2;
        entry.h = h2;
    }
    return entry;
}
std::string Renderer::ellipsizeEnd(const std::string& text, int weight, float size, float maxW, bool italic) {
    if (maxW <= 0 || measure(weight, size, text, italic) <= maxW) return text;
    std::string ell = "…";
    std::string t = text;
    while (!t.empty() && measure(weight, size, t + ell, italic) > maxW) t = truncateUtf8(t, t.size() - 1);
    return t + ell;
}
std::string Renderer::ellipsizeMiddle(const std::string& text, int weight, float size, float maxW, bool italic) {
    if (maxW <= 0 || measure(weight, size, text, italic) <= maxW) return text;
    std::string ell = "…";
    float avail = maxW - measure(weight, size, ell, italic);
    if (avail <= 0) return ell;
    std::vector<std::string> glyphs;
    for (size_t i = 0; i < text.size();) {
        unsigned char lead = (unsigned char)text[i];
        size_t len = (lead < 0x80) ? 1 : (lead < 0xE0) ? 2 : (lead < 0xF0) ? 3 : 4;
        if (i + len > text.size()) len = text.size() - i;
        glyphs.push_back(text.substr(i, len));
        i += len;
    }
    auto build = [&](int total) {
        int pre = (total + 1) / 2;
        int suf = total - pre;
        std::string out;
        for (int i = 0; i < pre && i < (int)glyphs.size(); i++) out += glyphs[i];
        out += ell;
        for (int i = 0; i < suf; i++) {
            int idx2 = (int)glyphs.size() - suf + i;
            if (idx2 >= pre) out += glyphs[idx2];
        }
        return out;
    };
    int lo = 0, hi = (int)glyphs.size(), best = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (measure(weight, size, build(mid), italic) <= maxW) { best = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return build(best);
}
float Renderer::drawText(const std::string& text, float x, float y, int weight, float size,
                         const Color& c, int align, float maxW, bool italic) {
    if (text.empty()) return 0;
    std::string shown = text;
    if (maxW > 0) shown = ellipsizeEnd(text, weight, size, maxW, italic);
    int px = std::max(6, (int)lround(size * 1.5f));
    std::string key = std::to_string(weight) + "|" + std::to_string(px) + "|" +
                      std::to_string(colorKey(c)) + "|" + (italic ? "i|" : "u|") + shown;
    auto it = textCache_.find(key);
    TextEntry te;
    if (it != textCache_.end()) te = it->second;
    else {
        te = renderString(shown, weight, size, c, italic);
        textCache_[key] = te;
    }
    if (!te.tex) return 0;
    float wDes = te.w / 1.5f;
    float dx = x;
    if (align == 1) dx = x - wDes * 0.5f;
    else if (align == 2) dx = x - wDes;
    int dx0 = PX(dx), dy0 = PX(y);
    drawTexRegion(te.tex, 0, 0, te.w, te.h, dx0, dy0, dx0 + te.w, dy0 + te.h, Color(255,255,255), 1.0f);
    return wDes;
}
float Renderer::drawTextMiddleEllipsis(const std::string& text, float x, float y, int weight, float size,
                                       const Color& c, int align, float maxW) {
    return drawText(ellipsizeMiddle(text, weight, size, maxW), x, y, weight, size, c, align, 0);
}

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

// ================= icons =================
static const char* iconAssetName(Icon i) {
    switch (i) {
        case Icon::Folder: return "folder";
        case Icon::FolderPlus: return "folderplus";
        case Icon::File: return "file";
        case Icon::Image: return "image";
        case Icon::Music: return "music";
        case Icon::Video: return "video";
        case Icon::Archive: return "archive";
        case Icon::Code: return "code";
        case Icon::App: return "app";
        case Icon::Clock: return "clock";
        case Icon::Star: return "star";
        case Icon::StarOutline: return "staro";
        case Icon::Globe: return "globe";
        case Icon::Trash: return "trash";
        case Icon::Search: return "search";
        case Icon::Grid: return "grid";
        case Icon::List: return "list";
        case Icon::Split: return "split";
        case Icon::Sidebar: return "sidebar";
        case Icon::Plus: return "plus";
        case Icon::X: return "x";
        case Icon::Check: return "check";
        case Icon::ChevronLeft: return "chevl";
        case Icon::ChevronRight: return "chevr";
        case Icon::ChevronUp: return "chevu";
        case Icon::ChevronDown: return "chevd";
        case Icon::Gear: return "gear";
        case Icon::Back: return "back";
        case Icon::Forward: return "fwd";
        case Icon::Up: return "up";
        case Icon::Download: return "download";
        case Icon::Upload: return "upload";
        case Icon::Lock: return "lock";
        case Icon::Eye: return "eye";
        case Icon::RotateLeft: return "rotl";
        case Icon::RotateRight: return "rotr";
        case Icon::Crop: return "crop";
        case Icon::Pin: return "pin";
        case Icon::Home: return "home";
        case Icon::Info: return "info";
        case Icon::Play: return "play";
        case Icon::Pause: return "pause";
        case Icon::SkipBack: return "skipback";
        case Icon::SkipForward: return "skipfwd";
        case Icon::Repeat: return "repeat";
        case Icon::Shuffle: return "shuffle";
        case Icon::Split1: return "split1";
        case Icon::Split3: return "split3";
    }
    return "file";
}

void Renderer::drawIcon(Icon icon, float cx, float cy, float size, const Color& c) {
    std::string path = std::string("romfs:/assets/icons/") + iconAssetName(icon) + ".png";
    TexPtr t = loadTex(path);
    if (t) {
        // Prescale (float bilinear, cached per size bucket) then 1:1 blit:
        // smooth glyph edges without per-frame resampling cost/banding.
        int pw = std::max(8, (int)lround(size * 1.5f));
        int ph = pw;
        int qw = std::max(8, ((pw + 7) / 8) * 8);
        int qh = std::max(8, ((ph + 7) / 8) * 8);
        TexPtr small = prescale(t, qw, qh);
        if (small) {
            float dw = qw / 1.5f, dh = qh / 1.5f;
            drawTex(small, cx - dw * 0.5f, cy - dh * 0.5f, dw, dh, c);
            return;
        }
        drawTex(t, cx - size * 0.5f, cy - size * 0.5f, size, size, c);
        return;
    }
    // Fallback (asset missing): simple filled rounded square.
    drawRR(cx - size * 0.36f, cy - size * 0.36f, size * 0.72f, size * 0.72f, size * 0.16f, c);
}

} // namespace fx
