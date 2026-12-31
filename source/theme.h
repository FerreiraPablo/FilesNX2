#pragma once
#include <SDL.h>
#include <cstdint>
#include <cmath>

namespace fx {

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    constexpr Color() = default;
    constexpr Color(uint8_t R, uint8_t G, uint8_t B, uint8_t A = 255) : r(R), g(G), b(B), a(A) {}
    SDL_Color sdl() const { return SDL_Color{r, g, b, a}; }
    Color withAlpha(uint8_t A) const { Color c = *this; c.a = A; return c; }
    bool operator==(const Color& o) const { return r==o.r && g==o.g && b==o.b && a==o.a; }
};

inline Color mixColor(const Color& a, const Color& b, float t) {
    auto l = [&](uint8_t x, uint8_t y) { return (uint8_t)(x + (float)((int)y - (int)x) * t + 0.5f); };
    return Color(l(a.r,b.r), l(a.g,b.g), l(a.b,b.b), l(a.a,b.a));
}

inline uint32_t colorKey(const Color& c) {
    return ((uint32_t)c.r << 24) | ((uint32_t)c.g << 16) | ((uint32_t)c.b << 8) | c.a;
}

// Accents: 0 blue, 1 purple, 2 pink, 3 orange, 4 teal, 5 green, 6 yellow,
// 7 indigo, 8 mint, 9 brown. Order is persisted in settings — append only.
inline constexpr int kAccentCount = 10;
inline Color accentColor(int idx, bool dark) {
    struct P { Color light, dark; };
    static const P kAccents[] = {
        { Color(0x00,0x7A,0xFF), Color(0x0A,0x84,0xFF) },
        { Color(0xAF,0x52,0xDE), Color(0xBF,0x5A,0xF2) },
        { Color(0xFF,0x2D,0x55), Color(0xFF,0x37,0x5F) },
        { Color(0xFF,0x95,0x00), Color(0xFF,0x9F,0x0A) },
        { Color(0x00,0xA6,0xC8), Color(0x64,0xD2,0xFF) },
        { Color(0x1F,0xA8,0x4A), Color(0x30,0xD1,0x58) },
        { Color(0xD9,0x8E,0x00), Color(0xFF,0xD6,0x0A) },
        { Color(0x58,0x56,0xD6), Color(0x5E,0x5C,0xE6) },
        { Color(0x00,0xB8,0xA9), Color(0x63,0xE6,0xE2) },
        { Color(0x9A,0x7B,0x4F), Color(0xB0,0x8D,0x67) },
    };
    if (idx < 0 || idx >= kAccentCount) idx = 0;
    return dark ? kAccents[idx].dark : kAccents[idx].light;
}

struct Theme {
    bool dark = false;
    Color bg, bgSecondary, bgTertiary, panel, panelAlt;
    Color material, scrim, separator;
    Color label, labelSecondary, labelTertiary;
    Color accent, accentSoft, danger, success, warning;
    Color selectionFill, fieldBg, thumbBg;
    Color shadowCol = Color(0,0,0,70);
};

inline Theme makeTheme(bool dark, int accentIdx) {
    Theme t;
    t.dark = dark;
    t.accent = accentColor(accentIdx, dark);
    if (!dark) {
        t.bg            = Color(0xFF,0xFF,0xFF);
        t.bgSecondary   = Color(0xF5,0xF5,0xF7);
        t.bgTertiary    = Color(0xE9,0xE9,0xEC);
        t.panel         = Color(0xFF,0xFF,0xFF);
        t.panelAlt      = Color(0xF5,0xF5,0xF7);
        t.material      = Color(0xFF,0xFF,0xFF,200);
        t.scrim         = Color(0x1D,0x1D,0x1F,92);
        t.separator     = Color(0,0,0,26);
        t.label         = Color(0x1D,0x1D,0x1F);
        t.labelSecondary= Color(0x6E,0x6E,0x73);
        t.labelTertiary = Color(0xAE,0xAE,0xB2);
        t.danger        = Color(0xFF,0x3B,0x30);
        t.success       = Color(0x1F,0x9D,0x4D);
        t.warning       = Color(0xC9,0x34,0x0A);
        t.fieldBg       = Color(0xF5,0xF5,0xF7);
        t.thumbBg       = Color(0xF5,0xF5,0xF7);
        t.shadowCol     = Color(0,0,0,60);
    } else {
        t.bg            = Color(0x00,0x00,0x00);
        t.bgSecondary   = Color(0x1C,0x1C,0x1E);
        t.bgTertiary    = Color(0x2C,0x2C,0x2E);
        t.panel         = Color(0x1C,0x1C,0x1E);
        t.panelAlt      = Color(0x2C,0x2C,0x2E);
        t.material      = Color(0x1C,0x1C,0x1E,214);
        t.scrim         = Color(0,0,0,140);
        t.separator     = Color(255,255,255,31);
        t.label         = Color(0xF5,0xF5,0xF7);
        t.labelSecondary= Color(0xAE,0xAE,0xB2);
        t.labelTertiary = Color(0x6E,0x6E,0x73);
        t.danger        = Color(0xFF,0x45,0x3A);
        t.success       = Color(0x30,0xD1,0x58);
        t.warning       = Color(0xFF,0x9F,0x0A);
        t.fieldBg       = Color(0x2C,0x2C,0x2E);
        t.thumbBg       = Color(0x1C,0x1C,0x1E);
        t.shadowCol     = Color(0,0,0,160);
    }
    Color ac = t.accent;
    t.accentSoft = Color(ac.r, ac.g, ac.b, dark ? 46 : 36);
    t.selectionFill = Color(ac.r, ac.g, ac.b, dark ? 52 : 38);
    return t;
}

// Spacing ramp (Fluent 4px base + Carbon/Atlassian 8px multiples). No other values.
namespace sp {
    constexpr float s2 = 2, s4 = 4, s8 = 8, s12 = 12, s16 = 16, s20 = 20,
                    s24 = 24, s32 = 32, s40 = 40, s48 = 48, s64 = 64, s80 = 80;
}
// Corner radii
namespace rad {
    constexpr float small = 8, medium = 12, large = 16, xlarge = 20, pill = 999;
}
// Layout metrics (design px at 720p height)
namespace lay {
    constexpr float toolbarH = 56, pathbarH = 52, promptBarH = 44;
    constexpr float sidebarW = 320, sidebarRailW = 76;
    constexpr float minPaneW = 340, minTouch = 44;
    constexpr float designW = 1280, designH = 720;
}
// Font weights (Inter)
namespace fw {
    constexpr int regular = 400, medium = 500, semibold = 600, bold = 700;
}
// Type scale tokens: size, leading
namespace type {
    constexpr float largeTitle = 28, title = 22, headline = 17, body = 15, label = 13, caption = 12;
}

// Reduce Motion gate: when true, every Spring snaps instantly to its
// target (no animated transitions anywhere). Set from the store setting
// at the top of App::frame. Default false = animations enabled.
inline bool g_reduceMotion = false;

// Frame-independent spring: accel = k(target-x) - c*v
struct Spring {
    float x = 0, v = 0, target = 0;
    float stiffness = 120.0f; // response ~ 2pi/sqrt(k)
    float damping = 18.0f;    // critical ~ 2*sqrt(k) ~= 21.9
    void snap(float t) { target = x = t; v = 0; }
    void set(float t) { target = t; }
    void setCurve(float responseSec, float dampingRatio) {
        float w = 6.2831853f / responseSec;
        stiffness = w * w;
        damping = 2.0f * dampingRatio * w;
    }
    void update(float dt) {
        if (g_reduceMotion) { x = target; v = 0; return; }
        if (dt <= 0) return;
        if (dt > 0.05f) dt = 0.05f;
        int steps = 2;
        float h = dt / steps;
        for (int i = 0; i < steps; i++) {
            float a = stiffness * (target - x) - damping * v;
            v += a * h;
            x += v * h;
        }
        if (fabsf(target - x) < 0.01f && fabsf(v) < 0.01f) { x = target; v = 0; }
    }
    bool settled() const { return fabsf(target - x) < 0.5f && fabsf(v) < 4.0f; }
};

inline Spring makeSpring(float response, float dampingRatio, float init = 0) {
    Spring s; s.setCurve(response, dampingRatio); s.snap(init); return s;
}
inline Spring springSnappy(float init = 0) { return makeSpring(0.30f, 0.82f, init); }
inline Spring springSmooth(float init = 0) { return makeSpring(0.45f, 0.86f, init); }
inline Spring springGentle(float init = 0) { return makeSpring(0.60f, 0.90f, init); }

} // namespace fx
