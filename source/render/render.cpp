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
#include "render_internal.h"

namespace fx {

// ================= setup =================
bool readWholeFile(const std::string& path, std::vector<uint8_t>& out) {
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

} // namespace fx
