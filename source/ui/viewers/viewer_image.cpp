#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "stb_image.h" // implementation lives in render.cpp
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace fx {

using namespace platform::connections;

// Toolbar layout shared by draw + pointer handling (design coords).
struct VBtn { const char* id; RectF rect; };
static std::vector<VBtn> viewerButtons(float W) {
    std::vector<VBtn> b;
    float cy = 30;
    b.push_back({"close", {16, cy - 20, 44, 40}});
    float x = W - 16;
    auto addR = [&](const char* id, float w) {
        x -= w;
        b.push_back({id, {x, cy - 20, w, 40}});
        x -= 8;
    };
    addR("save", 92);
    addR("saveas", 112);
    addR("aspect", 76);
    addR("crop", 88);
    addR("rotR", 48);
    addR("rotL", 48);
    return b;
}
static const char* aspectName(int i) {
    switch (i) { case 1: return "1:1"; case 2: return "4:3"; case 3: return "3:2"; case 4: return "16:9"; default: return tr("Free"); }
}
static float aspectRatio(int i) { // w/h
    switch (i) { case 1: return 1.0f; case 2: return 4.0f/3.0f; case 3: return 3.0f/2.0f; case 4: return 16.0f/9.0f; default: return 0; }
}

void App::openViewer(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    viewer_.entry = *e;
    viewer_.srcLoc = p.loc;
    viewer_.saveErr.clear();
    // hero rect
    if (viewIdx >= 0 && viewIdx < (int)p.itemRects.size()) {
        RectF c = p.itemRects[viewIdx];
        if (p.viewMode == 0) viewer_.heroRect = {c.x + 8, c.y + 4, std::max(10.0f, c.w - 16), std::max(10.0f, c.h - 46)};
        else viewer_.heroRect = {c.x + 64, c.y + 8, 40, 40};
    } else viewer_.heroRect = {rend_.designW() * 0.4f, rend_.designH() * 0.4f, 200, 140};

    if (p.loc.src == Src::Local) {
        viewer_.localPath = e->path;
        viewer_.isTemp = false;
        if (!loadViewerPixels(e->path)) {
            toast(tr("Could not open image"));
            return;
        }
    } else if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (!c) { toast(tr("Connection not found")); return; }
        ensureDir(store_.cacheDir());
        std::string safe;
        for (char ch : e->name) safe += (isalnum((unsigned char)ch) || ch == '.' || ch == '_' || ch == '-') ? ch : '_';
        std::string tmp = store_.cacheDir() + "view_" + safe;
        string err;
        Progress prog;
        toast(tr("Downloading preview…"));
        if (!providerForConn(*c)->download(*c, store_.decryptPass(*c), e->path, tmp, err, &prog)) {
            toast(err.empty() ? tr("Download failed") : err);
            return;
        }
        viewer_.localPath = tmp;
        viewer_.isTemp = true;
        if (!loadViewerPixels(tmp)) { toast(tr("Could not decode image")); unlink(tmp.c_str()); return; }
    } else {
        toast(tr("Open restored images from Trash"));
        return;
    }
    viewer_.open = true;
    viewer_.closing = false;
    viewer_.opening = true;
    viewer_.openAnim.snap(0);
    viewer_.openAnim.setCurve(0.55f, 0.9f);
    viewer_.openAnim.set(1);
    viewer_.zoom = viewer_.zoomT = 1;
    viewer_.panX = viewer_.panXT = viewer_.panY = viewer_.panYT = 0;
    viewer_.cropMode = false;
    viewer_.aspectIdx = 0;
    viewer_.cropX = 0.18f; viewer_.cropY = 0.18f; viewer_.cropW = 0.64f; viewer_.cropH = 0.64f;
    rebuildViewerTex();
}

bool App::loadViewerPixels(const std::string& path) {
    int w = 0, h = 0, ch = 0;
    if (!stbi_info(path.c_str(), &w, &h, &ch)) return false;
    if ((long long)w * h > 80000000LL) return false; // >80MP: refuse (memory safety)
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!data) return false;
    viewer_.iw = w; viewer_.ih = h;
    viewer_.pixels.assign(data, data + (size_t)w * h * 4);
    free(data); // stb_image allocates with malloc
    viewer_.texDirty = true;
    return true;
}

void App::rebuildViewerTex() {
    viewer_.tex.reset();
    viewer_.scaledCache.reset();
    viewer_.scaledKey.clear();
    viewer_.pixVersion++;
    if (viewer_.iw <= 0 || viewer_.ih <= 0 || viewer_.pixels.empty()) return;
    viewer_.tex = rend_.makeTexture(viewer_.iw, viewer_.ih, viewer_.pixels.data());
    viewer_.texDirty = false;
}

void App::closeViewer() {
    if (!viewer_.open || viewer_.closing) return;
    viewer_.closing = true;
    viewer_.openAnim.set(0);
}
void App::finishCloseViewer() {
    viewer_.tex.reset();
    viewer_.scaledCache.reset();
    if (viewer_.isTemp && !viewer_.localPath.empty()) unlink(viewer_.localPath.c_str());
    viewer_.pixels.clear();
    viewer_.iw = viewer_.ih = 0;
    viewer_.open = false;
    viewer_.closing = false;
    viewer_.opening = false;
    viewer_.cropMode = false;
}

static void rotatePixelsCW(std::vector<unsigned char>& px, int& w, int& h) {
    std::vector<unsigned char> out(px.size());
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int nx = h - 1 - y, ny = x;
        memcpy(&out[((size_t)ny * h + nx) * 4], &px[((size_t)y * w + x) * 4], 4);
    }
    px.swap(out);
    std::swap(w, h);
}

void App::viewerRotate(int steps) {
    if (!viewer_.open || viewer_.pixels.empty()) return;
    int s = ((steps % 4) + 4) % 4;
    for (int i = 0; i < s; i++) rotatePixelsCW(viewer_.pixels, viewer_.iw, viewer_.ih);
    viewer_.zoomT = 1; viewer_.panXT = viewer_.panYT = 0;
    viewer_.cropX = 0.18f; viewer_.cropY = 0.18f; viewer_.cropW = 0.64f; viewer_.cropH = 0.64f;
    rebuildViewerTex();
    toast(tr("Rotated"));
}

void App::viewerApplyCrop() {
    if (viewer_.pixels.empty() || viewer_.iw <= 0) return;
    int x0 = std::max(0, std::min(viewer_.iw - 1, (int)(viewer_.cropX * viewer_.iw)));
    int y0 = std::max(0, std::min(viewer_.ih - 1, (int)(viewer_.cropY * viewer_.ih)));
    int x1 = std::max(x0 + 1, std::min(viewer_.iw, (int)((viewer_.cropX + viewer_.cropW) * viewer_.iw)));
    int y1 = std::max(y0 + 1, std::min(viewer_.ih, (int)((viewer_.cropY + viewer_.cropH) * viewer_.ih)));
    int nw = x1 - x0, nh = y1 - y0;
    std::vector<unsigned char> out((size_t)nw * nh * 4);
    for (int y = 0; y < nh; y++)
        memcpy(&out[(size_t)y * nw * 4], &viewer_.pixels[((size_t)(y0 + y) * viewer_.iw + x0) * 4], (size_t)nw * 4);
    viewer_.pixels.swap(out);
    viewer_.iw = nw; viewer_.ih = nh;
    viewer_.cropX = 0.18f; viewer_.cropY = 0.18f; viewer_.cropW = 0.64f; viewer_.cropH = 0.64f;
    rebuildViewerTex();
}

static bool writeAllFile(const std::string& path, const std::vector<unsigned char>& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    size_t w = fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return w == data.size();
}
static bool readAllFile(const std::string& path, std::vector<unsigned char>& data) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    data.resize((size_t)n);
    size_t r = fread(data.data(), 1, (size_t)n, f);
    fclose(f);
    return r == (size_t)n;
}

bool App::viewerSave(bool asCopy) {
    if (!viewer_.open || viewer_.pixels.empty()) return false;
    viewer_.saveErr.clear();
    if (viewer_.cropMode) {
        viewerApplyCrop();
        viewer_.cropMode = false;
    }
    std::string ext = extOf(viewer_.entry.name);
    bool jpegOut = (ext == "jpg" || ext == "jpeg");
    std::string tmpEnc = store_.cacheDir() + (jpegOut ? "save_tmp.jpg" : "save_tmp.png");
    ensureDir(store_.cacheDir());
    int rc;
    if (jpegOut) rc = stbi_write_jpg(tmpEnc.c_str(), viewer_.iw, viewer_.ih, 4, viewer_.pixels.data(), 92);
    else rc = stbi_write_png(tmpEnc.c_str(), viewer_.iw, viewer_.ih, 4, viewer_.pixels.data(), viewer_.iw * 4);
    if (!rc) { viewer_.saveErr = "Encode failed"; return false; }

    std::string outName = viewer_.entry.name;
    if (asCopy) {
        std::string stem = viewer_.entry.name;
        if (!ext.empty()) stem = viewer_.entry.name.substr(0, viewer_.entry.name.size() - ext.size() - 1);
        outName = stem + " edited." + (ext.empty() ? std::string("png") : ext);
    }

    bool ok = false;
    if (viewer_.srcLoc.src == Src::Local) {
        std::string dstBase = dirNameOf(viewer_.localPath);
        std::string dst = joinPath(dstBase, outName);
        if (asCopy) dst = uniquePath(dst);
        std::vector<unsigned char> bytes;
        if (readAllFile(tmpEnc, bytes)) ok = writeAllFile(dst, bytes);
        if (ok && !asCopy) viewer_.localPath = dst;
        if (ok && asCopy) { viewer_.entry.name = outName; viewer_.entry.path = dst; viewer_.localPath = dst; }
    } else if (viewer_.srcLoc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(viewer_.srcLoc.conn);
        if (!c) { viewer_.saveErr = "Connection not found"; unlink(tmpEnc.c_str()); return false; }
        std::string dstRemote = joinPath(dirNameOf(viewer_.entry.path), outName);
        if (asCopy) {
            // uniquify against listing
            vector<Entry> sibs; string e2;
            if (providerForConn(*c)->list(*c, store_.decryptPass(*c), dirNameOf(viewer_.entry.path), sibs, e2)) {
                for (int i = 2; i < 100; i++) {
                    bool exists = false;
                    for (auto& s : sibs) if (s.name == baseNameOf(dstRemote)) exists = true;
                    if (!exists) break;
                    std::string stem = outName;
                    size_t dot = stem.find_last_of('.');
                    std::string base = dot == string::npos ? stem : stem.substr(0, dot);
                    std::string ex = dot == string::npos ? "" : stem.substr(dot);
                    dstRemote = joinPath(dirNameOf(viewer_.entry.path), base + " " + std::to_string(i) + ex);
                }
            }
        }
        string err; Progress prog;
        ok = providerForConn(*c)->upload(*c, store_.decryptPass(*c), tmpEnc, dstRemote, err, &prog);
        if (!ok) viewer_.saveErr = err.empty() ? "Upload failed" : err;
        else if (asCopy) { viewer_.entry.name = baseNameOf(dstRemote); viewer_.entry.path = dstRemote; }
    }
    unlink(tmpEnc.c_str());
    if (!ok && viewer_.saveErr.empty()) viewer_.saveErr = tr("Save failed");
    if (ok) {
        toast(asCopy ? tr("Saved a copy") : tr("Saved"));
        // refresh source pane listing
        int pi = 0;
        for (int i = 0; i < splitCount_; i++) if (panes_[i].loc == viewer_.srcLoc) pi = i;
        refreshPane(pi);
    }
    return ok;
}

static float softClamp(float v, float limit) {
    if (std::abs(v) <= limit) return v;
    float over = std::abs(v) - limit;
    float sign = v > 0 ? 1 : -1;
    return sign * (limit + over * 0.35f);
}

static RectF viewerFitRect(const ViewerState& v, float W, float H) {
    float areaY0 = 60, areaY1 = H - 44;
    float availW = W - 32, availH = areaY1 - areaY0 - 16;
    float base = std::min(availW / std::max(1, v.iw), availH / std::max(1, v.ih));
    float dw = v.iw * base * v.zoom, dh = v.ih * base * v.zoom;
    float cx = W * 0.5f + v.panX, cy = (areaY0 + areaY1) * 0.5f + v.panY;
    return {cx - dw * 0.5f, cy - dh * 0.5f, dw, dh};
}

void App::drawViewer() {
    float W = rend_.designW(), H = rend_.designH();
    float a = std::max(0.0f, std::min(1.0f, viewer_.openAnim.x));
    rend_.drawRect(0, 0, W, H, Color(0, 0, 0, (uint8_t)(255 * a)));

    if (viewer_.texDirty) rebuildViewerTex();
    if (viewer_.tex && viewer_.iw > 0) {
        RectF fit = viewerFitRect(viewer_, W, H);
        // hero interpolation
        float t = a * a * (3 - 2 * a);
        RectF disp{
            viewer_.heroRect.x + (fit.x - viewer_.heroRect.x) * t,
            viewer_.heroRect.y + (fit.y - viewer_.heroRect.y) * t,
            viewer_.heroRect.w + (fit.w - viewer_.heroRect.w) * t,
            viewer_.heroRect.h + (fit.h - viewer_.heroRect.h) * t,
        };
        float imgAlpha = std::min(1.0f, a + 0.15f);
        if (a >= 0.98f) {
            // While zoom is moving, the exact-size cache key changes every
            // frame and scaledCopy would resample the whole source image
            // per frame (the lag). Draw direct from the source texture
            // instead (cost bounded by screen pixels); rebuild/use the
            // prescaled cache once zoom settles. Pan-only movement keeps
            // hitting the cache (fit size unchanged).
            bool zoomMoving = std::abs(viewer_.zoom - viewer_.zoomT) > 0.002f;
            if (zoomMoving) {
                rend_.drawTexClip(viewer_.tex, 0, 0, viewer_.iw, viewer_.ih, fit.x, fit.y, fit.w, fit.h, imgAlpha);
            } else {
                // Cap the prescaled cache at native resolution: at high zoom
                // fit.w*1.5 far exceeds the source, and resampling into a
                // gigantic texture froze the app after zooming.
                int pw = std::min(viewer_.iw, std::max(1, (int)lround(fit.w * 1.5f)));
                int ph = std::min(viewer_.ih, std::max(1, (int)lround(fit.h * 1.5f)));
                char keybuf[128];
                snprintf(keybuf, sizeof(keybuf), "%d|%d|%d|%d|%d", viewer_.pixVersion, viewer_.iw, viewer_.ih, pw, ph);
                if (!viewer_.scaledCache || viewer_.scaledKey != keybuf) {
                    viewer_.scaledCache = rend_.scaledCopy(viewer_.tex, pw, ph);
                    viewer_.scaledKey = keybuf;
                }
                rend_.drawTex(viewer_.scaledCache, fit.x, fit.y, fit.w, fit.h, Color(255,255,255), imgAlpha);
            }
        } else {
            rend_.drawTexClip(viewer_.tex, 0, 0, viewer_.iw, viewer_.ih, disp.x, disp.y, disp.w, disp.h, imgAlpha);
        }

        if (viewer_.cropMode && a > 0.9f) {
            float cx0 = fit.x + viewer_.cropX * fit.w;
            float cy0 = fit.y + viewer_.cropY * fit.h;
            float cw = viewer_.cropW * fit.w, chh = viewer_.cropH * fit.h;
            Color dim(0, 0, 0, 120);
            // outside regions (only within image bounds area)
            rend_.drawRect(fit.x, fit.y, fit.w, std::max(0.0f, cy0 - fit.y), dim);
            rend_.drawRect(fit.x, cy0 + chh, fit.w, std::max(0.0f, fit.y + fit.h - (cy0 + chh)), dim);
            rend_.drawRect(fit.x, cy0, std::max(0.0f, cx0 - fit.x), chh, dim);
            rend_.drawRect(cx0 + cw, cy0, std::max(0.0f, fit.x + fit.w - (cx0 + cw)), chh, dim);
            Color grid(255, 255, 255, 70);
            for (int i = 1; i < 3; i++) {
                rend_.drawRect(cx0 + cw * i / 3.0f, cy0, 1, chh, grid);
                rend_.drawRect(cx0, cy0 + chh * i / 3.0f, cw, 1, grid);
            }
            rend_.drawRROutline(cx0, cy0, cw, chh, 2, theme_.accent, 2.5f);
            // corner handles: touch-friendly dots (white ring + accent core)
            Color hc = theme_.accent;
            auto corner = [&](float px2, float py2, float sx, float sy) {
                (void)sx; (void)sy;
                rend_.drawCircleFill(px2, py2, 16, Color(255,255,255,220));
                rend_.drawCircleFill(px2, py2, 12.5f, hc);
            };
            corner(cx0, cy0, 1, 1);
            corner(cx0 + cw, cy0, -1, 1);
            corner(cx0, cy0 + chh, 1, -1);
            corner(cx0 + cw, cy0 + chh, -1, -1);
        }
    }

    // top toolbar (translucent black)
    rend_.drawRect(0, 0, W, 60, Color(10, 10, 12, (uint8_t)(200 * a)));
    rend_.drawRect(0, 59, W, 1, Color(255, 255, 255, 30));
    float tfs = type::label * textFactor_;
    float dfs = type::caption * textFactor_;
    // Center the title+resolution block symmetrically in the 60px bar.
    float blockH = tfs + 4 + dfs;
    float titleY = (60.0f - blockH) * 0.5f;
    rend_.drawText(viewer_.entry.name, W * 0.5f, titleY, fw::semibold, tfs, Color(255,255,255,230), 1, W * 0.34f);
    if (viewer_.iw > 0) {
        char dim[48];
        snprintf(dim, sizeof(dim), "%d × %d", viewer_.iw, viewer_.ih);
        rend_.drawText(dim, W * 0.5f, titleY + tfs + 4, fw::regular, dfs, Color(255,255,255,150), 1);
    }

    for (auto& b : viewerButtons(W)) {
        std::string id = b.id;
        RectF r = b.rect;
        Icon ic = Icon::X;
        std::string label;
        bool active = false;
        if (id == "close") ic = Icon::X;
        else if (id == "rotL") ic = Icon::RotateLeft;
        else if (id == "rotR") ic = Icon::RotateRight;
        else if (id == "crop") { label = tr("Crop"); active = viewer_.cropMode; }
        else if (id == "aspect") label = aspectName(viewer_.aspectIdx);
        else if (id == "saveas") label = tr("Save As");
        else if (id == "save") label = tr("Save");
        rend_.drawRR(r.x, r.y, r.w, r.h, rad::pill, active ? theme_.accent : Color(255,255,255,26));
        if (!label.empty()) {
            float fs = type::label * textFactor_;
            rend_.drawText(label, r.x + r.w * 0.5f, r.y + r.h * 0.5f - fs * 0.5f - 1, fw::semibold, fs,
                           active ? Color(255,255,255) : Color(255,255,255,235), 1);
        } else {
            rend_.drawIcon(ic, r.x + r.w * 0.5f, r.y + r.h * 0.5f, 21, Color(255,255,255,240));
        }
    }
    if (!viewer_.saveErr.empty()) {
        float fs = type::label * textFactor_;
        float tw = rend_.measure(fw::semibold, fs, viewer_.saveErr) + sp::s32;
        float bx = W * 0.5f - tw * 0.5f, by = 72;
        rend_.drawRR(bx, by, tw, 34, rad::pill, theme_.danger);
        rend_.drawText(viewer_.saveErr, W * 0.5f, by + 17 - fs * 0.5f - 1, fw::semibold, fs, Color(255,255,255), 1);
    }
    // zoom level chip bottom-left above prompt bar
    if (viewer_.iw > 0) {
        char zb[24]; snprintf(zb, sizeof(zb), "%d%%", (int)(viewer_.zoom * 100));
        float fs = type::caption * textFactor_;
        rend_.drawText(zb, 16, H - 44 - 26, fw::medium, fs, Color(255,255,255,170));
    }

    // bottom prompt bar (viewer variant)
    float y0 = H - lay::promptBarH;
    rend_.drawRect(0, y0, W, lay::promptBarH, Color(10, 10, 12, 200));
    rend_.drawRect(0, y0, W, 1, Color(255, 255, 255, 30));
    std::string dev = lastInput_ == LastInput::Pad ? "s2" : lastInput_ == LastInput::Touch ? "touch" : "kbm";
    struct Pr { const char* act; const char* label; };
    std::vector<Pr> prs = viewer_.cropMode
        ? std::vector<Pr>{{"nav", tr("Drag handles")}, {"in", tr("Aspect")}, {"back", tr("Cancel crop")}, {"open", tr("Save")}}
        : std::vector<Pr>{{"rotateL", tr("Rotate")}, {"rotateR", tr("Rotate")}, {"in", tr("Zoom")}, {"select", tr("Crop")}, {"back", tr("Close")}};
    float x = sp::s16;
    float cy2 = y0 + lay::promptBarH * 0.5f;
    // prompt bar text in viewer is white-ish; drawPromptItem uses theme colours — acceptable on dark bar in dark theme;
    // in light theme the bar is still dark, so draw labels manually with white:
    for (auto& pr : prs) {
        std::string asset = promptFor(pr.act, dev);
        if (asset.empty()) continue;
        TexPtr t = rend_.promptTex(dev, asset);
        float h = 22, w = h;
        if (t) {
            int tw2, th2; rend_.texSize(t, tw2, th2);
            if (th2 > 0) w = h * (float)tw2 / th2;
            Color tint = theme_.dark ? Color(255,255,255) : Color(255,255,255);
            rend_.drawTex(t, x, cy2 - h * 0.5f, w, h, tint);
        }
        float fs = type::caption * textFactor_;
        float lw = rend_.measure(fw::medium, fs, pr.label);
        rend_.drawText(pr.label, x + w + sp::s8, cy2 - fs * 0.5f - 1, fw::medium, fs, Color(255,255,255,200));
        x += w + sp::s8 + lw + sp::s20;
        if (x > W - 200) break;
    }
}

void App::viewerPointer(int kind, float x, float y) {
    static float lastX = 0, lastY = 0, downX = 0, downY = 0;
    static double lastDownT = 0;
    static int cropDragMode = 0; // 0 none/new, 1 move, 2 TL,3 TR,4 BL,5 BR
    float W = rend_.designW(), H = rend_.designH();
    if (kind == 0) {
        // toolbar buttons
        for (auto& b : viewerButtons(W)) {
            if (b.rect.contains(x, y)) {
                std::string id = b.id;
                if (id == "close") closeViewer();
                else if (id == "rotL") viewerRotate(-1);
                else if (id == "rotR") viewerRotate(1);
                else if (id == "crop") viewer_.cropMode = !viewer_.cropMode;
                else if (id == "aspect") {
                    viewer_.aspectIdx = (viewer_.aspectIdx + 1) % 5;
                    float r = aspectRatio(viewer_.aspectIdx);
                    if (r > 0 && viewer_.iw > 0 && viewer_.ih > 0) {
                        float imgR = (float)viewer_.iw / (float)viewer_.ih;
                        float cw = viewer_.cropW, chh = viewer_.cropH;
                        float curR = (cw * viewer_.iw) / std::max(1.0f, chh * viewer_.ih);
                        (void)curR;
                        // fit crop rect to ratio around its centre
                        float cxm = viewer_.cropX + cw * 0.5f, cym = viewer_.cropY + chh * 0.5f;
                        float pixelW = cw * viewer_.iw;
                        float pixelH = pixelW / r;
                        if (pixelH > viewer_.ih) { pixelH = viewer_.ih; pixelW = pixelH * r; }
                        viewer_.cropW = pixelW / viewer_.iw;
                        viewer_.cropH = pixelH / viewer_.ih;
                        viewer_.cropX = std::max(0.0f, std::min(1.0f - viewer_.cropW, cxm - viewer_.cropW * 0.5f));
                        viewer_.cropY = std::max(0.0f, std::min(1.0f - viewer_.cropH, cym - viewer_.cropH * 0.5f));
                        (void)imgR;
                    }
                    toast(trf("Aspect: %s", aspectName(viewer_.aspectIdx)));
                }
                else if (id == "save") viewerSave(false);
                else if (id == "saveas") viewerSave(true);
                return;
            }
        }
        double now = timeSec_;
        downX = lastX = x; downY = lastY = y;
        if (now - lastDownT < 0.35) {
            float zOld = viewer_.zoomT;
            viewer_.zoomT = viewer_.zoom > 1.15f ? 1.0f : 2.4f;
            if (viewer_.zoomT == 1.0f) {
                viewer_.panXT = viewer_.panYT = 0;
            } else if (zOld > 0) {
                // Zoom toward the tap point (keep it anchored).
                float cx = W * 0.5f, cy = (60.0f + (H - 44.0f)) * 0.5f;
                float r = viewer_.zoomT / zOld;
                viewer_.panXT = x - cx - (x - cx - viewer_.panXT) * r;
                viewer_.panYT = y - cy - (y - cy - viewer_.panYT) * r;
            }
        }
        lastDownT = now;
        cropDragMode = 0;
        if (viewer_.cropMode) {
            RectF fit = viewerFitRect(viewer_, W, H);
            float cx0 = fit.x + viewer_.cropX * fit.w;
            float cy0 = fit.y + viewer_.cropY * fit.h;
            float cw = viewer_.cropW * fit.w, chh = viewer_.cropH * fit.h;
            const float tol = 26;
            auto nearPt = [&](float px2, float py2) { return std::abs(x - px2) < tol && std::abs(y - py2) < tol; };
            if (nearPt(cx0, cy0)) cropDragMode = 2;
            else if (nearPt(cx0 + cw, cy0)) cropDragMode = 3;
            else if (nearPt(cx0, cy0 + chh)) cropDragMode = 4;
            else if (nearPt(cx0 + cw, cy0 + chh)) cropDragMode = 5;
            else if (x > cx0 && x < cx0 + cw && y > cy0 && y < cy0 + chh) cropDragMode = 1;
            else {
                cropDragMode = 6; // new rect from here
                viewer_.cropX = std::max(0.0f, std::min(1.0f, (x - fit.x) / fit.w));
                viewer_.cropY = std::max(0.0f, std::min(1.0f, (y - fit.y) / fit.h));
                viewer_.cropW = 0.02f; viewer_.cropH = 0.02f;
            }
        }
        return;
    }
    if (kind == 1) {
        float dx = x - lastX, dy = y - lastY;
        lastX = x; lastY = y;
        if (viewer_.cropMode) {
            RectF fit = viewerFitRect(viewer_, W, H);
            float fdx = dx / std::max(1.0f, fit.w), fdy = dy / std::max(1.0f, fit.h);
            if (cropDragMode == 1) {
                viewer_.cropX = std::max(0.0f, std::min(1.0f - viewer_.cropW, viewer_.cropX + fdx));
                viewer_.cropY = std::max(0.0f, std::min(1.0f - viewer_.cropH, viewer_.cropY + fdy));
            } else if (cropDragMode >= 2 && cropDragMode <= 5) {
                float x0 = viewer_.cropX, y0 = viewer_.cropY;
                float x1 = x0 + viewer_.cropW, y1 = y0 + viewer_.cropH;
                if (cropDragMode == 2) { x0 += fdx; y0 += fdy; }
                if (cropDragMode == 3) { x1 += fdx; y0 += fdy; }
                if (cropDragMode == 4) { x0 += fdx; y1 += fdy; }
                if (cropDragMode == 5) { x1 += fdx; y1 += fdy; }
                x0 = std::max(0.0f, std::min(0.95f, x0)); y0 = std::max(0.0f, std::min(0.95f, y0));
                x1 = std::max(x0 + 0.04f, std::min(1.0f, x1)); y1 = std::max(y0 + 0.04f, std::min(1.0f, y1));
                if (aspectRatio(viewer_.aspectIdx) > 0) {
                    float r = aspectRatio(viewer_.aspectIdx);
                    float pw = (x1 - x0) * viewer_.iw;
                    float ph2 = pw / r;
                    float fh = ph2 / viewer_.ih;
                    if (cropDragMode == 2 || cropDragMode == 3) y0 = std::max(0.0f, y1 - fh);
                    else y1 = std::min(1.0f, y0 + fh);
                    fh = y1 - y0;
                    float fw2 = fh * viewer_.ih * r / viewer_.iw;
                    x1 = std::min(1.0f, x0 + fw2);
                }
                viewer_.cropX = x0; viewer_.cropY = y0;
                viewer_.cropW = x1 - x0; viewer_.cropH = y1 - y0;
            } else if (cropDragMode == 6) {
                RectF f2 = fit;
                float nx0 = viewer_.cropX, ny0 = viewer_.cropY;
                float mx = std::max(0.0f, std::min(1.0f, (x - f2.x) / f2.w));
                float my = std::max(0.0f, std::min(1.0f, (y - f2.y) / f2.h));
                viewer_.cropW = std::abs(mx - nx0);
                viewer_.cropH = std::abs(my - ny0);
                if (mx < nx0) viewer_.cropX = mx;
                if (my < ny0) viewer_.cropY = my;
                (void)ny0;
            }
        } else {
            // Pan range follows the zoomed image size (was a fixed
            // +/-420/320px wall that made zoomed panning feel stuck).
            float availW = W - 32, availH = (H - 44.0f) - 60.0f - 16.0f;
            float base = std::min(availW / std::max(1, viewer_.iw), availH / std::max(1, viewer_.ih));
            float limX = std::max(0.0f, (viewer_.iw * base * viewer_.zoomT - availW) * 0.5f) + 24;
            float limY = std::max(0.0f, (viewer_.ih * base * viewer_.zoomT - availH) * 0.5f) + 24;
            viewer_.panXT = softClamp(viewer_.panXT + dx, limX);
            viewer_.panYT = softClamp(viewer_.panYT + dy, limY);
        }
        (void)downX; (void)downY;
        return;
    }
    if (kind == 2) {
        cropDragMode = 0;
    }
}

} // namespace fx
