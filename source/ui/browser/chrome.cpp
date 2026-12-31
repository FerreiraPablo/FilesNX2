#include "app.h"
#include "file_icon.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace platform;
using namespace ui::browser;

// Browser chrome: entry icons, input prompts, prompt bar, drag ghost,
// toasts, cursors, and the lock screen.

Icon App::iconFor(const Entry& e) const {
    switch (e.kind) {
        case EntryKind::Folder: return Icon::Folder;
        case EntryKind::Image: return Icon::Image;
        case EntryKind::Video: return Icon::Video;
        case EntryKind::Audio: return Icon::Music;
        case EntryKind::Archive: return Icon::Archive;
        case EntryKind::Code: return Icon::Code;
        case EntryKind::App: return Icon::App;
        default: return Icon::File;
    }
}

// Header (pathbar) buttons for one pane, in visual left-to-right order.
// headerBtns_ is rebuilt every frame during drawing, so callers between
// frames navigate last frame's complete list.
std::string App::promptFor(const std::string& action, const std::string& device) const {
    // returns asset base name (without .png)
    if (device == "s2") {
        if (action == "open") return "s2_button_a";
        if (action == "select") return "s2_button_y";
        if (action == "menu") return "s2_button_x";
        if (action == "back") return "s2_button_b";
        if (action == "drop") return "s2_button_a";
        if (action == "cancel") return "s2_button_b";
        if (action == "nav") return "s2_buttons_vertical";
        if (action == "rotateL") return "s2_button_l";
        if (action == "rotateR") return "s2_button_r";
        if (action == "out") return "s2_button_minus";
        if (action == "in") return "s2_button_plus";
        if (action == "sidebar") return "s2_button_minus";
        if (action == "quit") return "s2_button_plus";
    } else if (device == "touch") {
        if (action == "open") return "touch_tap";
        if (action == "select") return "touch_tap_hold";
        if (action == "menu") return "touch_hand_open";
        if (action == "back") return "touch_swipe_right";
        if (action == "drop") return "touch_hand_closed";
        if (action == "cancel") return "touch_swipe_move";
        if (action == "nav") return "touch_swipe_vertical";
        if (action == "rotateL") return "touch_rotate_left";
        if (action == "rotateR") return "touch_rotate_right";
        if (action == "out") return "touch_zoom_out";
        if (action == "in") return "touch_zoom_in";
    } else {
        if (action == "open") return "mouse_left";
        if (action == "select") return "keyboard_ctrl";
        if (action == "menu") return "mouse_right";
        if (action == "back") return "keyboard_escape";
        if (action == "drop") return "mouse_left";
        if (action == "cancel") return "keyboard_escape";
        if (action == "nav") return "keyboard_arrow_up";
        if (action == "rotateL") return "keyboard_delete";
        if (action == "rotateR") return "keyboard_enter";
        if (action == "out") return "mouse_scroll";
        if (action == "in") return "mouse_scroll";
        if (action == "quit") return "keyboard_ctrl";
    }
    return "";
}

void App::drawPromptItem(float x, float y, const std::string& device, const std::string& name,
                         const std::string& label, float& advanceX) {
    float h = 22;
    TexPtr t = rend_.promptTex(device, name);
    float w = h;
    if (t) {
        int tw, th; rend_.texSize(t, tw, th);
        if (th > 0) w = h * (float)tw / (float)th;
        // Kenney glyphs are white silhouettes: tint muted so they read on
        // both light and dark bars without going pure black. Prescaled
        // (float bilinear, cached) for smooth edges at small sizes.
        int pw = std::max(8, (int)lround(w * 1.5f));
        int ph = std::max(8, (int)lround(h * 1.5f));
        int qw = std::max(8, ((pw + 3) / 4) * 4);
        int qh = std::max(8, ((ph + 3) / 4) * 4);
        TexPtr pt = rend_.prescale(t, qw, qh);
        if (pt) rend_.drawTex(pt, x, y - h * 0.5f, qw / 1.5f, qh / 1.5f, theme_.labelSecondary);
        else rend_.drawTex(t, x, y - h * 0.5f, w, h, theme_.labelSecondary);
    }
    float lw = rend_.measure(fw::medium, type::caption * textFactor_, label);
    rend_.drawText(label, x + w + sp::s8, y - type::caption * textFactor_ * 0.5f - 1,
                   fw::medium, type::caption * textFactor_, theme_.labelSecondary);
    advanceX = x + w + sp::s8 + lw + sp::s20;
}

void App::drawPromptBar() {
    float y0 = rend_.designH() - lay::promptBarH;
    rend_.drawRect(0, y0, rend_.designW(), lay::promptBarH, theme_.material);
    rend_.drawRect(0, y0, rend_.designW(), 1, theme_.separator);
    float cy = y0 + lay::promptBarH * 0.5f;

    std::string dev = lastInput_ == LastInput::Pad ? "s2" : lastInput_ == LastInput::Touch ? "touch" : "kbm";
    struct Pr { std::string act, label; };
    std::vector<Pr> prompts;
    if (drag_.active) {
        prompts = {{"drop", tr("Drop")}, {"cancel", tr("Cancel")}};
    } else if (zone_ == Zone::Sidebar) {
        prompts = {{"open", tr("Open")}, {"nav", tr("Move")}, {"back", lastInput_ == LastInput::Pad ? tr("Back") : tr("Close")}};
    } else if (zone_ == Zone::Toolbar || zone_ == Zone::Header) {
        prompts = {{"nav", tr("Move")}, {"open", tr("Activate")}, {"back", tr("Back")}};
    } else if (zone_ == Zone::Divider) {
        prompts = {{"nav", tr("Resize")}, {"back", tr("Done")}};
    } else {
        Pane& p = panes_[activePane_];
        if (p.selecting) prompts = {{"select", tr("Select")}, {"menu", tr("Actions")}, {"back", tr("Done")}};
        else prompts = {{"open", tr("Open")}, {"select", tr("Multi-select")}, {"menu", tr("Menu")}, {"back", tr("Back")}};
    }
    // Quit affordance (touch has no glyph mapping and is skipped; touch users
    // quit via Settings -> Quit Files).
    if (!drag_.active && zone_ != Zone::Divider)
        prompts.push_back({"quit", dev == "kbm" ? tr("Ctrl+Q Quit") : tr("Quit")});
    float x = sp::s16;
    float maxX = rend_.designW() - 320;
    for (auto& pr : prompts) {
        if (x > maxX) break;
        std::string asset = promptFor(pr.act, dev);
        if (asset.empty()) continue;
        float adv = 0;
        drawPromptItem(x, cy, dev, asset, pr.label, adv);
        x = adv;
    }

    // right status
    Pane& p = panes_[activePane_];
    char buf[160];
    std::string right;
    if (!p.selected.empty()) {
        snprintf(buf, sizeof(buf), tr("%d selected · "), (int)p.selected.size());
        right += buf;
    }
    snprintf(buf, sizeof(buf), tr("%d items"), (int)p.view.size());
    right += buf;
    if (p.loc.src == Src::Local) {
        long long fr = localFreeBytes(p.loc.path.empty() ? "sdmc:/" : p.loc.path);
        if (fr >= 0) { right += " · "; right += formatSize(fr); right += tr(" free"); }
    }
    {
        char fb[32];
        snprintf(fb, sizeof(fb), " \xC2\xB7 %.0f fps", (double)rend_.fps());
        right += fb;
    }
    float fs = type::caption * textFactor_;
    rend_.drawText(right, rend_.designW() - sp::s16, cy - fs * 0.5f - 1, fw::medium, fs, theme_.labelSecondary, 2);
}

void App::drawDragGhost() {
    int n = (int)drag_.items.size();
    if (n == 0) return;
    float cx = drag_.x.x, cy = drag_.y.x;
    const Entry& front = drag_.items.back().entry;

    auto drawCard = [&](int idx, float ox, float oy, float ang, float alpha) {
        float w = 150, h = 108;
        float x = cx + ox - w * 0.5f, y = cy + oy - h * 0.5f;
        rend_.drawShadow(x, y, w, h, rad::large, theme_.shadowCol.withAlpha((uint8_t)(120 * alpha)), 18);
        // rotated card: use CopyEx on a pre-rendered approach is complex; approximate with slight offsets only.
        rend_.drawRR(x, y, w, h, rad::large, theme_.panel.withAlpha((uint8_t)(248 * alpha)));
        TexPtr th = ((front.kind == EntryKind::Image || (front.kind == EntryKind::App && extOf(front.name) == "nro")) && drag_.items.back().src.src == Src::Local) ? thumbFor(front, drag_.items.back().src) : nullptr;
        const Entry& en = drag_.items[std::max(0, std::min(idx, n - 1))].entry;
        th = ((en.kind == EntryKind::Image || (en.kind == EntryKind::App && extOf(en.name) == "nro")) && drag_.items[std::max(0, std::min(idx, n - 1))].src.src == Src::Local) ? thumbFor(en, drag_.items[std::max(0, std::min(idx, n - 1))].src) : nullptr;
        if (th) {
            if (en.kind == EntryKind::App && extOf(en.name) == "nro") {
                float s = std::min(w - 20, h - 40);
                rend_.drawImageRR(th, x + 10 + (w - 20 - s) * 0.5f, y + 8 + (h - 40 - s) * 0.5f, s, s, rad::medium, theme_.panel);
            } else {
                rend_.drawImageRR(th, x + 10, y + 8, w - 20, h - 40, rad::medium, theme_.panel);
            }
        } else {
            TexPtr fit = fileIconTex(rend_, en, theme_.accent);
            if (fit) {
                drawFileIconFit(rend_, fit, x + w * 0.5f, y + (h - 24) * 0.5f, 72, 58, alpha);
            } else {
                Color ic = en.dir ? theme_.accent : theme_.labelSecondary;
                rend_.drawIcon(iconFor(en), x + w * 0.5f, y + (h - 24) * 0.5f, 44, ic.withAlpha((uint8_t)(255 * alpha)));
            }
        }
        float fs = type::caption * textFactor_;
        rend_.drawText((store_.settings.showNroTitles && !en.displayName.empty()) ? en.displayName : en.name, x + w * 0.5f, y + h - 24, fw::semibold, fs, theme_.label.withAlpha((uint8_t)(255 * alpha)), 1, w - 16);
        (void)ang;
    };
    if (n > 1) drawCard(0, -16, -12, -0.06f, 0.85f);
    if (n > 2) drawCard(1, 14, -8, 0.05f, 0.9f);
    drawCard(n - 1, 0, 0, 0, 1.0f);

    if (n > 1) {
        float bx = cx + 62, by = cy - 52;
        rend_.drawCircleFill(bx, by, 15, theme_.accent);
        char buf[16]; snprintf(buf, sizeof(buf), "%d", n);
        rend_.drawText(buf, bx, by - 7, fw::bold, 13 * textFactor_, Color(255,255,255), 1);
    }
}

void App::drawToasts() {
    float yTop = rend_.designH() - lay::promptBarH - 14;
    for (int ti = (int)toasts_.size() - 1; ti >= 0; ti--) {
        Toast& t = toasts_[ti];
        float a = std::max(0.0f, std::min(1.0f, t.anim));
        float fs = type::label * textFactor_;
        float tw = rend_.measure(fw::medium, fs, t.msg);
        float aw = 0;
        if (!t.actionLabel.empty()) aw = rend_.measure(fw::semibold, fs, t.actionLabel) + sp::s24;
        float bw = tw + aw + sp::s32;
        float bh = 40;
        float bx = rend_.designW() * 0.5f - bw * 0.5f;
        float by = yTop - bh - ( (int)toasts_.size() - 1 - ti) * (bh + 8) + (1 - a) * 12;
        yTop = by - 8;
        rend_.drawShadow(bx, by, bw, bh, rad::pill, theme_.shadowCol.withAlpha((uint8_t)(110 * a)), 12);
        rend_.drawRR(bx, by, bw, bh, rad::pill, theme_.material.withAlpha((uint8_t)(245 * a)));
        rend_.drawText(t.msg, bx + sp::s16, by + bh * 0.5f - fs * 0.5f - 1, fw::medium, fs,
                       theme_.label.withAlpha((uint8_t)(255 * a)));
        if (!t.actionLabel.empty()) {
            float ax = bx + bw - aw;
            rend_.drawText(t.actionLabel, ax + aw * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs,
                           theme_.accent.withAlpha((uint8_t)(255 * a)), 1);
            toastRects_.push_back({{bx, by, bw, bh}, t.action}); // whole toast is tappable, not just the label
        }
    }
}

void App::drawCursor() {
    if (lastInput_ != LastInput::Mouse) return;
    if (locked_) return;
    std::string name = "pointer_a";
    if (drag_.active) name = "hand_closed";
    else if (zone_ == Zone::Divider && dividerFocus_ >= 0) {
        float dx = paneRects_[dividerFocus_].x + paneRects_[dividerFocus_].w;
        if (std::abs(mouseX_ - dx) <= 7) name = "resize_horizontal";
    }
    TexPtr t = rend_.cursorTex(name);
    if (!t) return;
    // hover states
    if (!drag_.active && name == "pointer_a") {
        int pi = paneAt(mouseX_, mouseY_);
        if (pi >= 0 && viewIdxAt(pi, mouseX_, mouseY_) >= 0) name = "hand_open";
        else if (mouseY_ < lay::toolbarH) name = "hand_point";
        t = rend_.cursorTex(name);
        if (!t) return;
    }
    float size = 30;
    int pw = std::max(8, (int)lround(size * 1.5f));
    int qw = std::max(8, ((pw + 7) / 8) * 8);
    TexPtr pt = rend_.prescale(t, qw, qw);
    if (pt) {
        float dw = qw / 1.5f;
        rend_.drawTex(pt, mouseX_ - 3, mouseY_ - 3, dw, dw, theme_.labelSecondary);
    } else {
        rend_.drawTex(t, mouseX_ - 3, mouseY_ - 3, size, size, theme_.labelSecondary);
    }
}

void App::drawLock() {
    float W = rend_.designW(), H = rend_.designH();
    rend_.drawRect(0, 0, W, H, theme_.bgSecondary);
    float cx = W * 0.5f;
    rend_.drawIcon(Icon::Lock, cx, H * 0.5f - 210, 44, theme_.accent);
    float fs = type::title * textFactor_;
    rend_.drawText(tr("Enter PIN"), cx, H * 0.5f - 160, fw::semibold, fs, theme_.label, 1);
    float sub = type::body * textFactor_;
    rend_.drawText(tr("Unlock File Explorer to access saved FTP passwords"), cx, H * 0.5f - 126,
                   fw::regular, sub, theme_.labelSecondary, 1);
    // dots
    float dy = H * 0.5f - 84;
    for (int i = 0; i < 6; i++) {
        float dx = cx + (i - 2.5f) * 26;
        bool filled = i < (int)lockPin_.size();
        rend_.drawCircleFill(dx, dy, 7, filled ? theme_.accent : theme_.labelTertiary.withAlpha(120));
    }
    if (!lockErr.empty()) {
        float efs = type::label * textFactor_;
        rend_.drawText(lockErr, cx, dy + 18, fw::medium, efs, theme_.danger, 1);
    }
    // keypad 3x4
    static const char* keys = "123456789C0D";
    float bw = 84, bh2 = 64, gap = 14;
    float totalW = bw * 3 + gap * 2;
    float x0 = cx - totalW * 0.5f;
    float y0 = dy + 48;
    if (sheetClickQueued_) {
        for (int i = 0; i < 12; i++) {
            float bx = x0 + (i % 3) * (bw + gap);
            float by = y0 + (i / 3) * (bh2 + gap);
            if (sheetClickX_ >= bx && sheetClickX_ < bx + bw && sheetClickY_ >= by && sheetClickY_ < by + bh2) {
                char kc = keys[i];
                if (kc == 'C') lockPin_.clear();
                else if (kc == 'D') {
                    if (store_.tryUnlock(lockPin_)) { locked_ = false; lockPin_.clear(); for (int i2 = 0; i2 < splitCount_; i2++) refreshPane(i2); }
                    else { lockErr = tr("Wrong PIN"); lockPin_.clear(); }
                } else if (lockPin_.size() < 8) { lockPin_ += kc; lockErr.clear(); }
                break;
            }
        }
        sheetClickQueued_ = false;
    }
    for (int i = 0; i < 12; i++) {
        float bx = x0 + (i % 3) * (bw + gap);
        float by = y0 + (i / 3) * (bh2 + gap);
        bool focused = lastInput_ == LastInput::Pad && lockFocus_ == i;
        rend_.drawRR(bx, by, bw, bh2, rad::pill, focused ? theme_.accentSoft : theme_.panel);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh2 + 4, rad::pill, theme_.accent, 2.5f);
        char kc = keys[i];
        if (kc == 'C') {
            rend_.drawText("⌫", bx + bw * 0.5f, by + bh2 * 0.5f - 11, fw::semibold, 22 * textFactor_, theme_.danger, 1);
        } else if (kc == 'D') {
            rend_.drawIcon(Icon::Check, bx + bw * 0.5f, by + bh2 * 0.5f, 24, theme_.accent);
        } else {
            char s[2] = {kc, 0};
            rend_.drawText(s, bx + bw * 0.5f, by + bh2 * 0.5f - 11, fw::semibold, 22 * textFactor_, theme_.label, 1);
        }
    }
    float hfs = type::caption * textFactor_;
    rend_.drawText(tr("PIN is stored hashed. Without it, saved passwords stay locked."), cx, y0 + 4 * (bh2 + gap) + 6,
                   fw::regular, hfs, theme_.labelTertiary, 1);
}

void App::drawJobsBadge(int, int) {}

} // namespace fx
