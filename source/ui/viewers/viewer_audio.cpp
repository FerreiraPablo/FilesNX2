#include "app.h"
#include "connection.h"
#include "audio.h"
#include "i18n.h"
#include "stb_image.h"
#include <algorithm>
#include <cmath>
#ifdef __SWITCH__
#include <switch.h>
#endif

namespace fx {

using namespace platform::connections;

// ================= audio player (modular: engine/decoders in audio.cpp) =================

// Short haptic ticks (volume dial steps / overlay toggle) via Joy-Con LRA.
#ifdef __SWITCH__
static HidVibrationDeviceHandle g_vibHandles[2];
static int g_vibCount = 0;
static bool g_vibTried = false;
static double g_pulseUntil = 0;
static bool g_pulseOn = false;
static void vibPulse(float amp, double now) {
    if (!g_vibTried) {
        g_vibTried = true;
        if (R_SUCCEEDED(hidInitializeVibrationDevices(g_vibHandles, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey))) g_vibCount = 2;
        else if (R_SUCCEEDED(hidInitializeVibrationDevices(g_vibHandles, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey))) g_vibCount = 1;
    }
    if (!g_vibCount) return;
    HidVibrationValue v{};
    v.amp_low = amp; v.freq_low = 170.0f;
    v.amp_high = amp * 0.6f; v.freq_high = 340.0f;
    for (int i = 0; i < g_vibCount; i++) hidSendVibrationValue(g_vibHandles[i], &v);
    g_pulseUntil = now + 0.035;
    g_pulseOn = true;
}
static void vibUpdate(double now) {
    if (g_pulseOn && now >= g_pulseUntil) {
        HidVibrationValue z{};
        for (int i = 0; i < g_vibCount; i++) hidSendVibrationValue(g_vibHandles[i], &z);
        g_pulseOn = false;
    }
}
#else
static void vibPulse(float, double) {}
static void vibUpdate(double) {}
#endif

static string fmtTime(double sec) {
    if (sec < 0 || !std::isfinite(sec)) sec = 0;
    int s = (int)sec;
    char b[32];
    snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
}

static Color shade(Color c, float f) {
    return Color((uint8_t)(c.r * f), (uint8_t)(c.g * f), (uint8_t)(c.b * f), c.a);
}
// Saturation-boosted version of the cover average, for player accents.
static Color vibrantFrom(Color avg) {
    float r = avg.r / 255.0f, g = avg.g / 255.0f, b = avg.b / 255.0f;
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    if (mx - mn < 0.02f) return avg;
    float l = (mx + mn) * 0.5f;
    float s = l > 0.5f ? (mx - mn) / (2.0f - mx - mn) : (mx - mn) / (mx + mn);
    float h;
    if (mx == r) h = fmodf((g - b) / (mx - mn), 6.0f);
    else if (mx == g) h = (b - r) / (mx - mn) + 2.0f;
    else h = (r - g) / (mx - mn) + 4.0f;
    if (h < 0) h += 6.0f;
    h /= 6.0f;
    s = std::max(s, 0.55f);
    l = std::max(0.42f, std::min(0.60f, l));
    float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
    float x = c * (1.0f - fabsf(fmodf(h * 6.0f, 2.0f) - 1.0f));
    float m = l - c * 0.5f;
    float rr = 0, gg = 0, bb = 0;
    if (h < 1.0f / 6) { rr = c; gg = x; }
    else if (h < 2.0f / 6) { rr = x; gg = c; }
    else if (h < 3.0f / 6) { gg = c; bb = x; }
    else if (h < 4.0f / 6) { gg = x; bb = c; }
    else if (h < 5.0f / 6) { rr = x; bb = c; }
    else { rr = c; bb = x; }
    return Color((uint8_t)((rr + m) * 255), (uint8_t)((gg + m) * 255), (uint8_t)((bb + m) * 255), 255);
}

static Color lerpColor(Color a, Color b, float t) {
    return Color((uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t),
                 (uint8_t)(a.b + (b.b - a.b) * t), (uint8_t)(a.a + (b.a - a.a) * t));
}

void App::openAudioPlayer(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (extOf(cur.name) == "m4a") { toast(tr("M4A playback is not supported yet")); return; }
    // Playlist: audio files of this pane in current view order.
    player_.playlist.clear();
    for (int i : p.view) {
        const Entry& en = p.entries[i];
        if (en.kind == EntryKind::Audio) player_.playlist.push_back(en);
    }
    if (player_.playlist.empty()) player_.playlist.push_back(cur);
    int idx = 0;
    for (int i = 0; i < (int)player_.playlist.size(); i++)
        if (player_.playlist[i].path == cur.path) { idx = i; break; }
    player_.loc = p.loc;
    player_.open = true;
    player_.closing = false;
    player_.anim.snap(0);
    player_.anim.set(1);
    player_.seekDragging = false;
    if (!loadAudioTrack(idx, true)) {
        player_.open = false;
        player_.playlist.clear();
    }
}

bool App::loadAudioTrack(int idx, bool autoplay) {
    if (idx < 0 || idx >= (int)player_.playlist.size()) return false;
    if (player_.isTemp && !player_.localPath.empty()) unlink(player_.localPath.c_str());
    player_.isTemp = false;
    player_.localPath.clear();
    const Entry& trackEntry = player_.playlist[idx];
    player_.index = idx;
    string local;
    if (player_.loc.src == Src::Local) {
        local = trackEntry.path;
    } else if (player_.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(player_.loc.conn);
        if (!c) { toast(tr("Connection not found")); return false; }
        ensureDir(store_.cacheDir());
        string safe;
        for (char ch : trackEntry.name) safe += (isalnum((unsigned char)ch) || ch == '.' || ch == '_' || ch == '-') ? ch : '_';
        local = store_.cacheDir() + "audio_" + safe;
        Progress prog;
        string err;
        if (!providerForConn(*c)->download(*c, store_.decryptPass(*c), trackEntry.path, local, err, &prog)) {
            toast(err.empty() ? string(tr("Download failed")) : err);
            return false;
        }
        player_.isTemp = true;
    } else {
        toast(tr("Audio is not available here"));
        return false;
    }
    player_.localPath = local;
    string err;
    if (!audioLoad(local, autoplay, err)) {
        toast(err.empty() ? string(tr("Could not play this file")) : err);
        if (player_.isTemp) { unlink(local.c_str()); player_.isTemp = false; }
        return false;
    }
    const AudioMeta& m = audioCurrentMeta();
    player_.title = !m.title.empty() ? m.title : trackEntry.name;
    player_.artist = m.artist;
    player_.album = m.album;
    player_.year = m.year;
    player_.duration = (float)audioDuration();
    player_.playing = autoplay;
    player_.trackFade = 0.0f;
    player_.cover.reset();
    player_.hasCover = false;
    if (!m.cover.empty()) {
        int tw = 0, th = 0, tc = 0;
        unsigned char* data = stbi_load_from_memory(m.cover.data(), (int)m.cover.size(), &tw, &th, &tc, 4);
        if (data && tw > 0 && th > 0) {
            player_.cover = rend_.scaleToFit(rend_.makeTexture(tw, th, data), 640);
            // Adaptive gradient from the cover's average color.
            long long sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = 0; y < th; y += 16)
                for (int x = 0; x < tw; x += 16) {
                    const unsigned char* px = data + ((size_t)y * tw + x) * 4;
                    sr += px[0]; sg += px[1]; sb += px[2]; cnt++;
                }
            if (cnt > 0) {
                Color avg((uint8_t)(sr / cnt), (uint8_t)(sg / cnt), (uint8_t)(sb / cnt), 255);
                player_.gradTop = shade(avg, 0.55f);
                player_.gradBot = shade(avg, 0.22f);
                player_.playAccent = vibrantFrom(avg);
                player_.hasCover = true;
            }
            free(data);
        }
    }
    if (!player_.hasCover) {
        player_.gradTop = shade(theme_.accent, 0.35f);
        player_.gradBot = shade(theme_.accent, 0.16f);
        player_.playAccent = theme_.accent;
    }
    return true;
}

void App::audioNextTrack(bool /*autoAdvance*/) {
    if (player_.playlist.empty()) return;
    int next = player_.index + 1;
    if (next >= (int)player_.playlist.size()) {
        if (player_.repeat == 1) next = 0;
        else { audioPause(); player_.playing = false; return; }
    }
    loadAudioTrack(next, true);
}

void App::audioPrevTrack() {
    if (player_.playlist.empty()) return;
    if (audioPosition() > 3.0) { audioSeek(0); return; }
    int prev = player_.index - 1;
    if (prev < 0) prev = player_.repeat == 1 ? (int)player_.playlist.size() - 1 : 0;
    loadAudioTrack(prev, true);
}

void App::closeAudioPlayer() {
    if (!player_.open || player_.closing) return;
    player_.closing = true;
    player_.anim.set(0);
}

void App::finishCloseAudioPlayer() {
    audioStop();
    if (player_.isTemp && !player_.localPath.empty()) unlink(player_.localPath.c_str());
    player_.isTemp = false;
    player_.localPath.clear();
    player_.cover.reset();
    player_.playlist.clear();
    player_.open = false;
    player_.closing = false;
    player_.playing = false;
}

void App::toggleAudioPlay() {
    audioTogglePlay();
    player_.playing = audioIsPlaying();
}

void App::updateAudioPlayer(float dt) {
    vibUpdate(timeSec_);
    player_.anim.update(dt);
    // Seek-bar wave: phase advances and layers fade in only while playing.
    if (audioIsPlaying()) player_.wavePhase += dt * 1.8f;
    float waveTarget = audioIsPlaying() ? 1.0f : 0.0f;
    player_.waveAlpha += (waveTarget - player_.waveAlpha) * std::min(1.0f, dt * 5.0f);
    if (g_reduceMotion) player_.trackFade = 1.0f;
    else if (player_.trackFade < 1.0f) player_.trackFade = std::min(1.0f, player_.trackFade + dt * 3.0f);
    if (player_.closing && (player_.anim.x < 0.02f || player_.anim.settled())) {
        finishCloseAudioPlayer();
        return;
    }
    player_.playing = audioIsPlaying();
    if (audioConsumeFinished() && !player_.closing) {
        if (player_.repeat == 2) {
            audioSeek(0);
            audioPlay();
        } else {
            audioNextTrack(true);
        }
        player_.playing = audioIsPlaying();
    }
}

static float easeOutCubic(float t) { float u = 1.0f - t; return 1.0f - u * u * u; }

void App::drawAudioPlayer() {
    float W = rend_.designW(), H = rend_.designH();
    float a = std::max(0.0f, std::min(1.0f, player_.anim.x));
    float fade = a * player_.trackFade;
    float tf = textFactor_;

    // Adaptive gradient background (cover average): pre-rendered diagonal
    // corner-to-corner texture, bilinear-stretched — smooth, no banding.
    rend_.drawRect(0, 0, W, H, Color(0, 0, 0, (uint8_t)(255 * a)));
    if (!player_.gradTexInit || !(player_.gradTexTop == player_.gradTop) || !(player_.gradTexBot == player_.gradBot)) {
        // Full framebuffer resolution: blits 1:1 (no scaling = no banding).
        // A small texture would be nearest-upscaled by drawTexRegion.
        const int GW = (int)lround(W * 1.5f), GH = (int)lround(H * 1.5f);
        std::vector<unsigned char> px((size_t)GW * GH * 4);
        float invS = 1.0f / (float)((GW - 1) + (GH - 1));
        float invDx = 2.0f / (float)GW, invDy = 2.0f / (float)GH;
        for (int yy = 0; yy < GH; yy++) {
            float dy = yy * invDy - 1.0f;
            float dy2 = dy * dy;
            unsigned char* row = &px[(size_t)yy * GW * 4];
            for (int xx = 0; xx < GW; xx++) {
                float t = (xx + yy) * invS; // diagonal top-left -> bottom-right
                float dx = xx * invDx - 1.0f;
                float d2 = (dx * dx + dy2) * 0.5f;              // 0 center .. 1 corners
                float shadeF = 1.0f - 0.30f * d2;               // soft corner vignette
                unsigned char* o = row + (size_t)xx * 4;
                o[0] = (unsigned char)((player_.gradTop.r + (player_.gradBot.r - player_.gradTop.r) * t) * shadeF);
                o[1] = (unsigned char)((player_.gradTop.g + (player_.gradBot.g - player_.gradTop.g) * t) * shadeF);
                o[2] = (unsigned char)((player_.gradTop.b + (player_.gradBot.b - player_.gradTop.b) * t) * shadeF);
                o[3] = 255;
            }
        }
        player_.gradTex = rend_.makeTexture(GW, GH, px.data());
        player_.gradTexTop = player_.gradTop;
        player_.gradTexBot = player_.gradBot;
        player_.gradTexInit = true;
    }
    if (player_.gradTex)
        rend_.drawTex(player_.gradTex, 0, 0, W, H, Color(255, 255, 255, (uint8_t)(255 * a)), 1.0f);

    float contentH = H - lay::promptBarH;
    float leftW = W * 0.55f;

    // Cover art (left): scale-in with the open animation + soft shadow.
    float coverS = 430.0f * (0.94f + 0.06f * easeOutCubic(a));
    float coverX = (leftW - coverS) * 0.5f;
    float coverY = (contentH - coverS) * 0.5f;
    player_.coverRect = {coverX, coverY, coverS, coverS};
    if (player_.cover) {
        rend_.drawImageRR(player_.cover, coverX, coverY, coverS, coverS, rad::xlarge, Color(0, 0, 0, 0));
        rend_.drawRROutline(coverX, coverY, coverS, coverS, rad::xlarge, Color(255, 255, 255, (uint8_t)(46 * a)), 1.5f);
    } else {
        rend_.drawRR(coverX, coverY, coverS, coverS, rad::xlarge, Color(255, 255, 255, (uint8_t)(26 * a)));
        rend_.drawIcon(Icon::Music, coverX + coverS * 0.5f, coverY + coverS * 0.5f, 150,
                       Color(255, 255, 255, (uint8_t)(140 * a * fade)));
    }

    // Volume dial overlay (tap the cover to show/hide; drag the handle).
    if (player_.volOverlay) {
        float ccx = coverX + coverS * 0.5f, ccy = coverY + coverS * 0.5f;
        const float R = 88.0f;
        const float th0 = 0.75f * 3.14159265f, sweep = 1.5f * 3.14159265f;
        rend_.drawCircleFill(ccx, ccy, R + 42, Color(0, 0, 0, (uint8_t)(120 * a)));
        auto arcPts = [&](float f0, float f1) {
            std::vector<std::pair<float, float>> pts;
            int seg = 44;
            for (int i = 0; i <= seg; i++) {
                float ang = th0 + sweep * (f0 + (f1 - f0) * (float)i / (float)seg);
                pts.push_back({ccx + cosf(ang) * R, ccy + sinf(ang) * R});
            }
            return pts;
        };
        rend_.drawPolyline(arcPts(0.0f, 1.0f), Color(255, 255, 255, (uint8_t)(80 * a)), 10);
        if (player_.volume > 0.001f) {
            Color ac = player_.playAccent;
            ac.a = (uint8_t)(255 * a);
            rend_.drawPolyline(arcPts(0.0f, player_.volume), ac, 10);
        }
        float ha = th0 + sweep * player_.volume;
        float hx = ccx + cosf(ha) * R, hy = ccy + sinf(ha) * R;
        rend_.drawCircleFill(hx, hy, 13, Color(255, 255, 255, (uint8_t)(255 * a)));
        rend_.drawCircleFill(hx, hy, 8, Color(player_.playAccent.r, player_.playAccent.g, player_.playAccent.b, (uint8_t)(255 * a)));
        char pb[8];
        snprintf(pb, sizeof(pb), "%d", (int)(player_.volume * 100.0f + 0.5f));
        float pfs = 34.0f * tf;
        rend_.drawText(pb, ccx, ccy - pfs * 0.5f - 1, fw::regular, pfs, Color(255,255,255,(uint8_t)(235 * a)), 1);
    }

    // Info + controls (right column).
    float rx = leftW + sp::s32;
    float rw = W - rx - sp::s48;
    float cxMid = rx + rw * 0.5f;
    float colY = contentH * 0.5f - 175;

    float titleFs = 36.0f * tf;
    rend_.drawText(!player_.title.empty() ? player_.title : player_.playlist[player_.index].name,
                   cxMid, colY, fw::regular, titleFs, Color(255,255,255,(uint8_t)(240 * fade)), 1, rw);
    colY += titleFs + sp::s24;
    if (!player_.artist.empty()) {
        float afs = 20.0f * tf;
        rend_.drawText(player_.artist, cxMid, colY, fw::regular, afs, Color(255,255,255,(uint8_t)(175 * fade)), 1, rw);
        colY += afs + sp::s16;
    }
    string albumLine = player_.album;
    if (!player_.year.empty()) albumLine += (albumLine.empty() ? "" : " · ") + player_.year;
    if (!albumLine.empty()) {
        float cfs = type::caption * textFactor_;
        rend_.drawText(albumLine, cxMid, colY, fw::regular, cfs, Color(255,255,255,(uint8_t)(105 * fade)), 1, rw);
        colY += cfs;
    }
    (void)colY;

    // Progress + transport are anchored to the bottom (fixed position with a
    // big margin above the prompt bar), independent of how many metadata
    // lines the track has.
    float barY = contentH - 196;
    float dur = player_.duration > 0 ? player_.duration : audioDuration();
    double pos = player_.seekDragging ? (double)player_.seekFrac * dur : audioPosition();
    float frac = dur > 0 ? std::max(0.0f, std::min(1.0f, (float)(pos / dur))) : 0.0f;
    player_.seekRect = {rx, barY - 14, rw, 28};
    // Soft layered waves behind the seek bar (transparent, tinted, filled):
    // three sine layers fill from their curve down to the bar line, animated
    // while playing and faded out when paused. Drawn before the bar track.
    if (player_.waveAlpha > 0.01f) {
        float waveBase = barY + 3;
        Color waveCols[3] = {
            Color(player_.playAccent.r, player_.playAccent.g, player_.playAccent.b, (uint8_t)(92 * player_.waveAlpha * fade)),
            Color(255, 255, 255, (uint8_t)(48 * player_.waveAlpha * fade)),
            Color(player_.gradTop.r, player_.gradTop.g, player_.gradTop.b, (uint8_t)(72 * player_.waveAlpha * fade)),
        };
        for (int layer = 0; layer < 3; layer++) {
            float amp = 21.0f - layer * 4.5f;
            float ph = player_.wavePhase * (1.0f + layer * 0.35f) + layer * 2.1f;
            Color c = waveCols[layer == 0 ? 0 : (layer == 1 ? 2 : 1)];
            for (float px = rx; px < rx + rw; px += 4.0f) {
                float wx = px - rx;
                float wy = waveBase - amp * 0.5f + sinf(wx * 0.010f + ph) * amp * 0.5f +
                           sinf(wx * 0.004f - ph * 0.6f) * amp * 0.5f;
                // Taper to flat at both ends so the wave merges smoothly
                // into the seek bar instead of ending in a vertical cut.
                float env = std::min(1.0f, std::min(wx, rw - wx) / 90.0f);
                env = env * env * (3.0f - 2.0f * env);
                float h = (waveBase - wy) * env;
                if (h > 0.5f) rend_.drawRect(px, waveBase - h, 5, h + 2, c);
            }
        }
    }
    rend_.drawRR(rx, barY, rw, 6, 3, Color(255,255,255,(uint8_t)(70 * fade)));
    if (frac > 0) {
        Color fc = player_.playAccent;
        fc.a = (uint8_t)(235 * fade);
        rend_.drawRR(rx, barY, rw * frac, 6, 3, fc);
    }
    rend_.drawCircleFill(rx + rw * frac, barY + 3, 10, Color(255,255,255,(uint8_t)(255 * fade)));
    float tfs2 = type::caption * textFactor_;
    rend_.drawText(fmtTime(pos), rx, barY + 22, fw::medium, tfs2, Color(255,255,255,(uint8_t)(200 * fade)), 0);
    rend_.drawText(fmtTime(dur), rx + rw, barY + 22, fw::medium, tfs2, Color(255,255,255,(uint8_t)(150 * fade)), 2);

    // Transport row: shuffle | prev | play | next | repeat.
    float cyBtn = contentH - 104;
    auto layoutBtn = [&](float cxm, float s) { return RectF{cxm - s * 0.5f, cyBtn - s * 0.5f, s, s}; };
    float gap = 34.0f;
    float totalW = 52 + 64 + 84 + 64 + 52 + gap * 4;
    float bx = cxMid - totalW * 0.5f;
    player_.shuffleRect = layoutBtn(bx + 26, 52); bx += 52 + gap;
    player_.prevRect = layoutBtn(bx + 32, 64); bx += 64 + gap;
    player_.playRect = layoutBtn(bx + 42, 84); bx += 84 + gap;
    player_.nextRect = layoutBtn(bx + 32, 64); bx += 64 + gap;
    player_.repeatRect = layoutBtn(bx + 26, 52);

    auto drawBtn = [&](const RectF& r, Icon ic, bool active, float alphaMul) {
        Color bg = active ? player_.playAccent : Color(255, 255, 255, (uint8_t)(34 * alphaMul));
        rend_.drawRR(r.x, r.y, r.w, r.h, r.w * 0.5f, Color(bg.r, bg.g, bg.b, (uint8_t)(bg.a * alphaMul)));
        Color icCol = active ? Color(255,255,255,(uint8_t)(255 * alphaMul)) : Color(255,255,255,(uint8_t)(220 * alphaMul));
        rend_.drawIcon(ic, r.x + r.w * 0.5f, r.y + r.h * 0.5f, r.w * 0.42f, icCol);
    };
    drawBtn(player_.shuffleRect, Icon::Shuffle, player_.shuffle, fade);
    drawBtn(player_.prevRect, Icon::SkipBack, false, fade);
    drawBtn(player_.playRect, player_.playing ? Icon::Pause : Icon::Play, true, fade);
    drawBtn(player_.nextRect, Icon::SkipForward, false, fade);
    drawBtn(player_.repeatRect, Icon::Repeat, player_.repeat > 0, fade);
    if (player_.repeat == 2) {
        float fs3 = 11.0f * tf;
        rend_.drawText("1", player_.repeatRect.x + player_.repeatRect.w - 10, player_.repeatRect.y + 10,
                       fw::semibold, fs3, Color(255,255,255,(uint8_t)(240 * fade)), 1);
    }

    // Close button (top-left, above cover).
    player_.closeRect = {sp::s24, sp::s24, 48, 48};
    rend_.drawRR(player_.closeRect.x, player_.closeRect.y, 48, 48, 24, Color(255,255,255,(uint8_t)(30 * a)));
    rend_.drawIcon(Icon::X, player_.closeRect.x + 24, player_.closeRect.y + 24, 22, Color(255,255,255,(uint8_t)(235 * a)));

    // Bottom prompt bar (viewer-style).
    float y0 = H - lay::promptBarH;
    rend_.drawRect(0, y0, W, lay::promptBarH, Color(10, 10, 12, (uint8_t)(210 * a)));
    rend_.drawRect(0, y0, W, 1, Color(255, 255, 255, 30));
    std::string dev = lastInput_ == LastInput::Pad ? "s2" : lastInput_ == LastInput::Touch ? "touch" : "kbm";
    struct Pr { const char* act; const char* label; };
    std::vector<Pr> prs = {
        {"open", player_.playing ? tr("Pause") : tr("Play")},
        {"nav", tr("Seek")},
        {"back", tr("Close")},
    };
    float px2 = sp::s16;
    float pcy = y0 + lay::promptBarH * 0.5f;
    for (auto& pr : prs) {
        std::string asset = promptFor(pr.act, dev);
        if (asset.empty()) continue;
        TexPtr t = rend_.promptTex(dev, asset);
        float h = 22, w = h;
        if (t) {
            int tw2, th2; rend_.texSize(t, tw2, th2);
            if (th2 > 0) w = h * (float)tw2 / th2;
            rend_.drawTex(t, px2, pcy - h * 0.5f, w, h, Color(255,255,255,(uint8_t)(255 * a)), a);
        }
        float fs = type::caption * textFactor_;
        rend_.drawText(pr.label, px2 + w + sp::s8, pcy - fs * 0.5f - 1, fw::regular, fs, Color(255,255,255,(uint8_t)(200 * a)), 0);
        float lw = rend_.measure(fw::regular, fs, pr.label);
        px2 += w + sp::s8 + lw + sp::s24;
        if (px2 > W - 200) break;
    }
}

void App::playerPointer(int kind, float x, float y) {
    if (!player_.open || player_.closing) return;
    auto fracAt = [&](float px) {
        const RectF& r = player_.seekRect;
        if (r.w <= 0) return 0.0f;
        return std::max(0.0f, std::min(1.0f, (px - r.x) / r.w));
    };
    auto setVolFromPoint = [&](float px, float py) {
        float ccx = player_.coverRect.x + player_.coverRect.w * 0.5f;
        float ccy = player_.coverRect.y + player_.coverRect.h * 0.5f;
        const float th0 = 0.75f * 3.14159265f, sweep = 1.5f * 3.14159265f;
        float ang = atan2f(py - ccy, px - ccx);
        if (ang < 0) ang += 6.2831853f;
        float rel = ang - th0;
        if (rel < 0) rel += 6.2831853f;
        float frac = rel <= sweep ? rel / sweep
                                  : (rel > sweep + (6.2831853f - sweep) * 0.5f ? 0.0f : 1.0f);
        player_.volume = frac;
        audioSetVolume(frac);
        int step = (int)(frac * 10.0f + 0.5f);
        if (step != player_.lastVolStep) {
            player_.lastVolStep = step;
            vibPulse((frac <= 0.0f || frac >= 1.0f) ? 0.9f : 0.45f, timeSec_);
        }
    };
    if (kind == 0) {
        if (player_.closeRect.contains(x, y)) { closeAudioPlayer(); return; }
        if (player_.playRect.contains(x, y)) { toggleAudioPlay(); return; }
        if (player_.prevRect.contains(x, y)) { audioPrevTrack(); return; }
        if (player_.nextRect.contains(x, y)) { audioNextTrack(false); return; }
        if (player_.shuffleRect.contains(x, y)) { player_.shuffle = !player_.shuffle; return; }
        if (player_.repeatRect.contains(x, y)) { player_.repeat = (player_.repeat + 1) % 3; return; }
        if (player_.volOverlay) {
            float ccx = player_.coverRect.x + player_.coverRect.w * 0.5f;
            float ccy = player_.coverRect.y + player_.coverRect.h * 0.5f;
            float dist = std::hypot(x - ccx, y - ccy);
            if (std::abs(dist - 88.0f) < 46.0f) {
                player_.volDragging = true;
                setVolFromPoint(x, y);
                return;
            }
        }
        if (player_.coverRect.contains(x, y)) {
            player_.volOverlay = !player_.volOverlay;
            player_.lastVolStep = -1;
            vibPulse(0.35f, timeSec_);
            return;
        }
        if (player_.volOverlay) player_.volOverlay = false;
        if (player_.seekRect.contains(x, y)) {
            player_.seekDragging = true;
            player_.seekFrac = fracAt(x);
        }
    } else if (kind == 1) {
        if (player_.volDragging) setVolFromPoint(x, y);
        else if (player_.seekDragging) player_.seekFrac = fracAt(x);
    } else if (kind == 2) {
        player_.volDragging = false;
        if (player_.seekDragging) {
            float dur = player_.duration > 0 ? player_.duration : (float)audioDuration();
            if (dur > 0) audioSeek(player_.seekFrac * dur);
            player_.seekDragging = false;
        }
    }
}

} // namespace fx
