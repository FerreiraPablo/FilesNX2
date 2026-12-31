#include "file_icon.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace fx::ui::browser {

// File-type icons (extracted desktop-style set, romfs/assets/fileicons).
// Only folder-like icons are tinted: converted to grayscale and multiplied
// by the app accent (luminance-preserving, cached per accent). All other
// icons keep their original colors.
TexPtr fileIconTex(Renderer& rend, const Entry& e, const Color& accent) {
    const char* name = "document";
    switch (e.kind) {
        case EntryKind::Folder: name = "folder"; break;
        case EntryKind::Image: name = "image"; break;
        case EntryKind::Video: name = "video"; break;
        case EntryKind::Audio: name = "audio"; break;
        case EntryKind::Text: name = (extOf(e.name) == "pdf") ? "pdf" : "document"; break;
        case EntryKind::Archive: name = "zip-archive"; break;
        case EntryKind::Code: name = "code-file"; break;
        case EntryKind::App: name = "executable-app"; break; // generic executable icon (rocket)
        default: name = "document"; break;
    }
    TexPtr src = rend.loadTex(std::string("romfs:/assets/fileicons/") + name + ".png");
    if (!src || src->w <= 0 || src->h <= 0) return src;
    // The generic app icon keeps its own colors (like embedded .nro icons).
    if (std::string(name) == "executable-app") return src;
    // Only folder-like icons get the grayscale -> accent tint.
    if (std::string(name) != "folder") return src;
    static std::map<std::string, TexPtr> tintCache;
    std::string key = std::string(name) + "|" + std::to_string(colorKey(accent));
    auto it = tintCache.find(key);
    if (it != tintCache.end()) return it->second;
    std::vector<uint8_t> px = src->px;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (px[i + 3] == 0) continue;
        int lum = (299 * px[i] + 587 * px[i + 1] + 114 * px[i + 2]) / 1000;
        px[i]     = (uint8_t)((accent.r * lum) / 255);
        px[i + 1] = (uint8_t)((accent.g * lum) / 255);
        px[i + 2] = (uint8_t)((accent.b * lum) / 255);
    }
    TexPtr tinted = rend.makeTexture(src->w, src->h, px.data());
    tintCache[key] = tinted;
    return tinted;
}
void drawFileIconFit(Renderer& rend, TexPtr t, float cx, float cy, float maxW, float maxH, float alphaMul) {
    if (!t || t->w <= 0 || t->h <= 0) return;
    float sc = std::min(maxW / (float)t->w, maxH / (float)t->h);
    float w = t->w * sc, h = t->h * sc;
    if (alphaMul >= 0.999f) {
        // Pre-scale once per size bucket, then blit 1:1 (memcpy fast path).
        int pw = std::max(8, (int)lround(w * 1.5f));
        int ph = std::max(8, (int)lround(h * 1.5f));
        int qw = std::max(16, ((pw + 15) / 16) * 16);
        int qh = std::max(16, ((ph + 15) / 16) * 16);
        static std::map<std::string, TexPtr> scaledCache;
        char keybuf[96];
        snprintf(keybuf, sizeof(keybuf), "%p|%dx%d", (const void*)t.get(), qw, qh);
        std::string key = keybuf;
        auto it = scaledCache.find(key);
        TexPtr scaled;
        if (it != scaledCache.end()) scaled = it->second;
        else {
            scaled = rend.scaledCopy(t, qw, qh);
            if (scaledCache.size() > 48) scaledCache.clear();
            scaledCache[key] = scaled;
        }
        if (scaled) {
            float dw = qw / 1.5f, dh = qh / 1.5f;
            rend.drawTex(scaled, cx - dw * 0.5f, cy - dh * 0.5f, dw, dh, Color(255,255,255), alphaMul);
            return;
        }
    }
    rend.drawTex(t, cx - w * 0.5f, cy - h * 0.5f, w, h, Color(255,255,255), alphaMul);
}

} // namespace fx::ui::browser
