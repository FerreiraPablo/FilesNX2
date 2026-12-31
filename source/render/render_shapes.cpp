#include "render.h"
#include "render_internal.h"
#include "core.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace fx {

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

} // namespace fx
