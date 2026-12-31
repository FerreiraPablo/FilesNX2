#pragma once
#include "theme.h"
#include <string>
#include <map>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cstdint>

// CPU framebuffer renderer (reference-style): all drawing happens into a
// 1920x1080 shadow buffer in logical 1280x720 coordinates (x1.5), with
// pixel-exact row-span shapes and stb_truetype text. The finished buffer
// is uploaded to an SDL streaming texture once per frame for display, so
// SDL remains only the transport + input source. This avoids GPU texture
// filtering / subpixel seam artifacts entirely.

namespace fx {

struct Texture {
    int w = 0, h = 0;
    std::vector<uint8_t> px; // RGBA8, row-major
};
using TexPtr = std::shared_ptr<Texture>;

enum class Icon {
    Folder, File, Image, Music, Video, Archive, Code, App,
    Clock, Star, StarOutline, Globe, Trash, Search, Grid, List, Split,
    Plus, X, Check, ChevronLeft, ChevronRight, ChevronUp, ChevronDown,
    Gear, Back, Forward, Up, Download, Upload, Lock, Eye,
    RotateLeft, RotateRight, Crop, Pin, Home, FolderPlus, Info, Play, Sidebar, Split1, Split3,
    Pause, SkipBack, SkipForward, Repeat, Shuffle
};

struct TextEntry {
    TexPtr tex;
    int w = 0, h = 0; // physical px
};

class Renderer {
public:
    bool init(SDL_Renderer* r);
    void shutdown();
    void beginFrame();
    void clear(const Color& c);
    void present();
    void noteFrame(float dt);
    float fps() const { return fps_; }
    float presentMs() const { return presentMsEma_; }
    float drawMs() const { return drawMsEma_; }
    void noteDrawMs(float ms) { drawMsEma_ += (ms - drawMsEma_) * 0.05f; }
    size_t textCacheSize() const { return textCache_.size(); }

    int outW() const { return 1920; }
    int outH() const { return 1080; }
    float scale() const { return 1.5f; }
    float Px(float design) const { return design * 1.5f; }
    float designW() const { return 1280.0f; }
    float designH() const { return 720.0f; }

    void drawRect(float x, float y, float w, float h, const Color& c);
    void drawRectOutline(float x, float y, float w, float h, const Color& c, float lw = 1);
    void drawRR(float x, float y, float w, float h, float radius, const Color& c);
    void drawRROutline(float x, float y, float w, float h, float radius, const Color& c, float lw = 1.5f);
    void drawShadow(float x, float y, float w, float h, float radius, const Color& c, float expand = 14);
    void captureScrim(const Color& scrim);
    void restoreScrim();
    void invalidateScrim() { scrimValid_ = false; }
    bool scrimValid() const { return scrimValid_; }
    void drawCircleFill(float cx, float cy, float r, const Color& c);
    void drawCircleRing(float cx, float cy, float r, const Color& c, float lw = 2);
    void drawLine(float x1, float y1, float x2, float y2, const Color& c, float lw = 2);
    void drawPolyline(const std::vector<std::pair<float,float>>& pts, const Color& c, float lw = 2, bool close = false);
    void drawPolyFill(const std::vector<std::pair<float,float>>& pts, const Color& c);
    void drawEllipseFill(float cx, float cy, float rx, float ry, const Color& c);

    float measure(int weight, float size, const std::string& text, bool italic = false);
    float drawText(const std::string& text, float x, float y, int weight, float size,
                   const Color& c, int align = 0, float maxW = 0, bool italic = false);
    float drawTextMiddleEllipsis(const std::string& text, float x, float y, int weight, float size,
                                 const Color& c, int align, float maxW);
    std::string ellipsizeEnd(const std::string& text, int weight, float size, float maxW, bool italic = false);
    std::string ellipsizeMiddle(const std::string& text, int weight, float size, float maxW, bool italic = false);

    TexPtr loadTex(const std::string& path);
    TexPtr promptTex(const std::string& device, const std::string& name);
    TexPtr cursorTex(const std::string& name);
    TexPtr makeTexture(int w, int h, const uint8_t* rgba);
    TexPtr scaleToFit(TexPtr src, int maxDim);
    // Cached float-bilinear prescale to exact physical size (smooth glyphs).
    TexPtr prescale(TexPtr src, int pw, int ph);
    TexPtr scaledCopy(TexPtr src, int dstW, int dstH);
    void texSize(TexPtr t, int& w, int& h) const;
    void drawTex(TexPtr t, float x, float y, float w, float h, const Color& tint = Color(255,255,255,255), float alphaMul = 1.0f);
    void drawTexCentered(TexPtr t, float cx, float cy, float size, float alphaMul = 1.0f);
    void drawTexClip(TexPtr t, int sx, int sy, int sw, int sh, float x, float y, float w, float h, float alphaMul = 1.0f);
    void drawImageRR(TexPtr t, float x, float y, float w, float h, float radius, const Color& bgBehind);

    void drawIcon(Icon icon, float cx, float cy, float size, const Color& c);
    void setClip(float x, float y, float w, float h);
    void clearClip();

    SDL_Renderer* raw() const { return r_; }

private:
    static constexpr int FW = 1920, FH = 1080;
    SDL_Renderer* r_ = nullptr;
    SDL_Texture* streamTex_ = nullptr;
    uint32_t* fb_ = nullptr;
    int clipX0_ = 0, clipY0_ = 0, clipX1_ = FW, clipY1_ = FH;
    float fps_ = 60.0f;
    float fpsEma_ = 16.7f;
    float presentMsEma_ = 0.0f;
    float drawMsEma_ = 0.0f;

    // stb_truetype font state (opaque info structs allocated in render.cpp)
    std::vector<uint8_t> fontTtf_[8];
    void* fontInfo_[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    int fontUpem_[8] = {2048, 2048, 2048, 2048, 2048, 2048, 2048, 2048};
    bool fontReady_[8] = {false, false, false, false, false, false, false, false};
    std::unordered_map<uint64_t, float> advanceCache_;
    std::unordered_map<std::string, TextEntry> textCache_;
    std::unordered_map<std::string, TexPtr> texCache_;
    std::unordered_map<std::string, TexPtr> promptCache_;
    std::map<std::string, TexPtr> shadowCache_;
    std::vector<uint32_t> scrimBuf_;
    bool scrimValid_ = false;

    float glyphAdvancePx(int slot, int px, uint32_t cp);
    int readySlot(int weight, bool italic = false) const;
    TextEntry renderString(const std::string& text, int weight, float sizeDesign, const Color& c, bool italic = false);
    static std::vector<uint32_t> decodeUtf8(const std::string& s);
    static std::string truncateUtf8(const std::string& s, size_t maxBytes);

    // physical-space helpers
    static int PX(float v) { return (int)std::lround(v * 1.5f); }
    static uint32_t pack(const Color& c) { return ((uint32_t)c.a << 24) | ((uint32_t)c.b << 16) | ((uint32_t)c.g << 8) | c.r; }
    void blendPx(int x, int y, const Color& c, uint8_t extraA = 255);
    void fillSpan(int y, int x0, int x1, const Color& c);
    void fillSpanAA(int y, float x0, float x1, const Color& c);
    void fillRectPhys(int x0, int y0, int x1, int y1, const Color& c);
    bool spanRR(int y, int x0, int y0, int x1, int y1, int r, float& left, float& right);
    void drawTexRegion(TexPtr t, int sx0, int sy0, int sw, int sh,
                       int dx0, int dy0, int dx1, int dy1, const Color& tint, float alphaMul);
    void sampleBilinear(TexPtr t, float fx, float fy, uint8_t out[4]) const;
};

} // namespace fx
