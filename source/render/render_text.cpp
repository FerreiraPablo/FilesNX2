#include "render.h"
#include "render_internal.h"
#include "core.h"
#include "stb_truetype.h" // declarations only (implementation in render.cpp)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace fx {

static int fontSlotFor(int weight) {
    if (weight == fx::fw::medium) return 1;
    if (weight == fx::fw::semibold) return 2;
    if (weight == fx::fw::bold) return 3;
    return 0;
}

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

} // namespace fx
