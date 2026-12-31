#include "app.h"
#include "doc_io.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <unistd.h>

// Text reader component (contract: formats/formats.h). Plain-text wrapping
// lives here; Markdown parsing/rendering is viewer_markdown.cpp.

namespace fx {

using namespace ui::viewers;

static void wrapParagraph(const std::string& para, const std::string& wordWs, Renderer& rend, float fs, float maxW,
                          std::vector<std::string>& lines) {
    (void)wordWs;
    if (para.empty()) { lines.push_back(""); return; }
    auto measure = [&](const std::string& s) { return rend.measure(fw::regular, fs, s); };
    std::string cur;
    size_t pos = 0;
    while (pos < para.size()) {
        size_t sp = para.find(' ', pos);
        if (sp == std::string::npos) sp = para.size();
        std::string word = para.substr(pos, sp - pos);
        pos = sp + 1;
        if (word.empty()) continue;
        // Hard-split words longer than a full line.
        while (!word.empty() && measure(word) > maxW) {
            std::string room = cur.empty() ? std::string() : cur + " ";
            float roomW = measure(room);
            // largest prefix of word fitting remaining width (or full width if line empty)
            float budget = maxW - roomW;
            if (budget < maxW * 0.3f && !cur.empty()) {
                lines.push_back(cur);
                cur.clear();
                budget = maxW;
            }
            size_t lo = 0, hi = word.size(), best = 0;
            while (lo <= hi) {
                size_t mid = (lo + hi) / 2;
                std::string pre = word.substr(0, mid);
                // trim to UTF-8 boundary
                while (!pre.empty() && ((unsigned char)pre.back() & 0xC0) == 0x80) pre.pop_back();
                if (measure(pre) <= budget) { best = pre.size(); lo = mid + 1; }
                else hi = mid - 1;
                if (mid == 0) break;
            }
            if (best == 0) best = 1;
            if (!cur.empty()) cur += " ";
            cur += word.substr(0, best);
            lines.push_back(cur);
            cur.clear();
            word = word.substr(best);
        }
        if (word.empty()) continue;
        if (cur.empty()) cur = word;
        else if (measure(cur + " " + word) <= maxW) cur += " " + word;
        else { lines.push_back(cur); cur = word; }
    }
    if (!cur.empty() || lines.empty()) lines.push_back(cur);
}

// ================= text reader =================
float App::textFontSize() const {
    static const float sizes[4] = {13.0f, 15.0f, 17.0f, 19.0f};
    int idx = std::max(0, std::min(3, text_.fontIdx));
    return sizes[idx] * textFactor_;
}
float App::textLineHeight() const { return textFontSize() * 1.45f; }
float App::textMaxScroll() const {
    float viewport = rend_.designH() - 56 - 44 - 32;
    float total = text_.markdown ? text_.mdTotalH : (float)text_.lines.size() * textLineHeight();
    return std::max(0.0f, total - viewport);
}
void App::textScrollBy(float dy) {
    text_.scrollT = rubberizeScroll(text_.scrollT + dy, textMaxScroll());
    text_.lastScrollInput = timeSec_;
}
void App::rewrapText() {
    if (text_.markdown) { rewrapMarkdown(); return; }
    text_.lines.clear();
    float fs = textFontSize();
    float maxW = rend_.designW() - 64;
    std::string content = text_.content;
    // split paragraphs on \n (strip \r)
    size_t pos = 0;
    while (pos <= content.size()) {
        size_t nl = content.find('\n', pos);
        if (nl == std::string::npos) nl = content.size();
        std::string para = content.substr(pos, nl - pos);
        if (!para.empty() && para.back() == '\r') para.pop_back();
        wrapParagraph(para, "", rend_, fs, maxW, text_.lines);
        if (nl == content.size()) break;
        pos = nl + 1;
    }
    text_.scrollT = std::max(0.0f, std::min(textMaxScroll(), text_.scrollT));
    text_.scroll = text_.scrollT;
}
void App::openTextViewer(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    if (p.loc.src == Src::Trash) { openProperties(paneIdx, viewIdx); return; }
    Entry cur = *e;
    std::string localPath; bool isTemp = false; std::string content; std::string err;
    toast(tr("Opening…"));
    if (!readLocalOrRemote(p.loc, cur, store_, localPath, isTemp, content, err)) {
        toast(err.empty() ? tr("Could not open file") : err);
        return;
    }
    const size_t CAP = 4u * 1024 * 1024;
    bool truncated = content.size() > CAP;
    if (truncated) content.resize(CAP);
    closeJsonEditor(true);
    text_.loc = p.loc;
    text_.entry = cur;
    text_.localPath = localPath;
    text_.isTemp = isTemp;
    text_.content = content;
    if (truncated) text_.content += "\n\n[... file truncated at 4 MB ...]\n";
    text_.fontIdx = 1;
    {
        std::string ext = extOf(cur.name);
        text_.markdown = (ext == "md" || ext == "markdown");
    }
    text_.scroll = text_.scrollT = 0;
    text_.open = true;
    text_.closing = false;
    text_.anim.snap(0);
    text_.anim.set(1);
    viewer_.open = false;
    rewrapText();
}
void App::closeTextViewer() {
    if (!text_.open || text_.closing) return;
    text_.closing = true;
    text_.anim.set(0);
}
void App::finishCloseText() {
    if (text_.isTemp && !text_.localPath.empty()) unlink(text_.localPath.c_str());
    text_.open = false;
    text_.closing = false;
    text_.content.clear();
    text_.lines.clear();
    text_.mdLines.clear();
    text_.mdTotalH = 0;
    text_.isTemp = false;
}

void App::drawTextViewer() {
    float W = rend_.designW(), H = rend_.designH();
    rend_.drawRect(0, 0, W, H, theme_.bg);
    // header
    rend_.drawRect(0, 0, W, 56, theme_.material);
    rend_.drawRect(0, 55, W, 1, theme_.separator);
    text_.backRect = {12, 8, 40, 40};
    rend_.drawRR(text_.backRect.x, text_.backRect.y, 40, 40, rad::medium, theme_.panelAlt);
    rend_.drawIcon(Icon::Back, text_.backRect.x + 20, 28, 20, theme_.label);
    float tfs = type::headline * textFactor_;
    rend_.drawText(text_.entry.name, W * 0.5f, 28 - tfs * 0.5f - 1, fw::semibold, tfs, theme_.label, 1, W * 0.5f);
    // font size buttons
    float bw = 44;
    text_.fontMinusRect = {W - 12 - bw * 2 - 8, 8, bw, 40};
    text_.fontPlusRect = {W - 12 - bw, 8, bw, 40};
    auto fontBtn = [&](const RectF& r, const char* label) {
        rend_.drawRR(r.x, r.y, r.w, r.h, rad::medium, theme_.panelAlt);
        float fs = type::body * textFactor_;
        rend_.drawText(label, r.x + r.w * 0.5f, r.y + r.h * 0.5f - fs * 0.5f - 1, fw::semibold, fs, theme_.label, 1);
    };
    fontBtn(text_.fontMinusRect, "A-");
    fontBtn(text_.fontPlusRect, "A+");

    float bodyY0 = 56, bodyY1 = H - 44;
    // Immersive full-bleed body (no card/container).
    rend_.setClip(0, bodyY0, W, bodyY1 - bodyY0);
    if (text_.markdown) {
        drawTextMarkdown(8, bodyY0, W - 16, bodyY1);
    } else {
        float fs = textFontSize();
        float lh = textLineHeight();
        float y = bodyY0 + 20 - text_.scroll;
        int first = std::max(0, (int)floorf(text_.scroll / lh) - 1);
        for (int i = first; i < (int)text_.lines.size(); i++) {
            if (y > bodyY1) break;
            if (y + lh >= bodyY0)
                rend_.drawText(text_.lines[i], 32, y, fw::regular, fs, theme_.label);
            y += lh;
        }
    }
    rend_.clearClip();
    // scrollbar
    float maxS = textMaxScroll();
    if (maxS > 0.5f) {
        float trackH = bodyY1 - bodyY0 - 32;
        float thumbH = std::max(36.0f, trackH * (trackH / (trackH + maxS)));
        float thumbY = bodyY0 + 16 + (trackH - thumbH) * (text_.scroll / maxS);
        rend_.drawRR(W - 26, bodyY0 + 16, 6, trackH, 3, theme_.bgTertiary.withAlpha(140));
        rend_.drawRR(W - 26, thumbY, 6, thumbH, 3, theme_.accent.withAlpha(170));
    }
    // bottom hint bar
    rend_.drawRect(0, H - 44, W, 44, theme_.material);
    rend_.drawRect(0, H - 44, W, 1, theme_.separator);
    std::string dev = lastInput_ == LastInput::Pad ? "s2" : lastInput_ == LastInput::Touch ? "touch" : "kbm";
    struct Pr { const char* act; const char* label; };
    Pr prs[3] = {{"back", tr("Close")}, {"nav", tr("Scroll")}, {"select", tr("Text size")}};
    (void)prs;
    float x = sp::s16;
    float adv = 0;
    auto hint = [&](const char* act, const char* label) {
        std::string asset = promptFor(act, dev);
        if (!asset.empty()) drawPromptItem(x, H - 22, dev, asset, label, adv);
        x = adv > 0 ? adv : x + 120;
    };
    hint("back", tr("Close"));
    hint("nav", tr("Scroll"));
    hint("select", "Text size (ZL/ZR)");
    (void)dev;
    float fa = std::max(0.0f, std::min(1.0f, text_.anim.x));
    if (fa < 0.999f) rend_.drawRect(0, 0, W, H, theme_.bg.withAlpha((uint8_t)((1.0f - fa) * 255.0f)));
}

} // namespace fx
