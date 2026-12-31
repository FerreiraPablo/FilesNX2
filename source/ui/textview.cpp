#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fx {

// ================= helpers =================
static bool isReaderExt(const std::string& ext) {
    static const char* exts[] = {"txt","md","log","csv","ini","cfg","json","xml","c","h","cpp","hpp","cc","py","js","ts","lua","rs","sh","htm","html"};
    for (auto* e : exts) if (ext == e) return true;
    return false;
}
static bool readLocalOrFtp(App& /*self*/, const Loc& loc, const Entry& entry, const Store& store,
                           std::string& localPath, bool& isTemp, std::string& content, std::string& err) {
    if (loc.src == Src::Local) {
        localPath = entry.path;
        isTemp = false;
        if (!readTextFile(localPath, content)) { err = "Could not read file."; return false; }
        return true;
    }
    if (loc.src == Src::Remote) {
        const FtpConn* c = store.findConn(loc.conn);
        if (!c) { err = "Connection not found."; return false; }
        ensureDir(store.cacheDir());
        std::string safe;
        for (char ch : entry.name) safe += (isalnum((unsigned char)ch) || ch == '.' || ch == '_' || ch == '-') ? ch : '_';
        localPath = store.cacheDir() + "edit_" + safe;
        isTemp = true;
        Progress prog;
        if (!providerForConn(*c)->download(*c, store.decryptPass(*c), entry.path, localPath, err, &prog)) {
            if (err.empty()) err = "Download failed.";
            return false;
        }
        if (!readTextFile(localPath, content)) { err = "Could not read downloaded file."; return false; }
        return true;
    }
    err = "Not available here.";
    return false;
}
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
    if (!readLocalOrFtp(*this, p.loc, cur, store_, localPath, isTemp, content, err)) {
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

// ================= markdown =================
namespace {
struct MdWord {
    std::string text;
    int weight = 400;
    bool italic = false;
    bool code = false;
    bool link = false;
    float sizeScale = 1.0f;
    bool spaceBefore = false;
};

std::vector<TextState::MdRun> parseInlineRuns(const std::string& s, int baseWeight, float sizeScale) {
    std::vector<TextState::MdRun> runs;
    auto push = [&](const std::string& txt, int weight, bool italic, bool code, bool link) {
        if (txt.empty()) return;
        if (!runs.empty()) {
            auto& last = runs.back();
            if (last.weight == weight && last.italic == italic && last.code == code && last.link == link && !code) {
                last.text += txt;
                return;
            }
        }
        TextState::MdRun r;
        r.text = txt; r.weight = weight; r.italic = italic; r.code = code; r.link = link; r.sizeScale = sizeScale;
        runs.push_back(r);
    };
    size_t i = 0;
    while (i < s.size()) {
        if (s.compare(i, 2, "**") == 0) {
            size_t end = s.find("**", i + 2);
            if (end != std::string::npos) {
                push(s.substr(i + 2, end - (i + 2)), fw::semibold, false, false, false);
                i = end + 2;
                continue;
            }
        }
        if (s[i] == '`') {
            size_t end = s.find('`', i + 1);
            if (end != std::string::npos) {
                push(s.substr(i + 1, end - (i + 1)), fw::medium, false, true, false);
                i = end + 1;
                continue;
            }
        }
        if (s[i] == '[') {
            size_t closeB = s.find(']', i + 1);
            if (closeB != std::string::npos && closeB + 1 < s.size() && s[closeB + 1] == '(') {
                size_t closeP = s.find(')', closeB + 2);
                if (closeP != std::string::npos) {
                    push(s.substr(i + 1, closeB - (i + 1)), baseWeight, false, false, true);
                    i = closeP + 1;
                    continue;
                }
            }
        }
        if (s[i] == '*' || s[i] == '_') {
            size_t end = s.find(s[i], i + 1);
            if (end != std::string::npos && end > i + 1) {
                push(s.substr(i + 1, end - (i + 1)), baseWeight, true, false, false);
                i = end + 1;
                continue;
            }
        }
        // plain run until next special
        size_t next = i + 1;
        while (next < s.size() && s[next] != '*' && s[next] != '`' && s[next] != '[' && s[next] != '_') next++;
        push(s.substr(i, next - i), baseWeight, false, false, false);
        i = next;
    }
    return runs;
}
} // namespace

void App::rewrapMarkdown() {
    text_.mdLines.clear();
    text_.mdTotalH = 0;
    float baseFs = textFontSize();
    float maxW = rend_.designW() - 64;
    auto meas = [&](const std::string& s, int weight, bool italic, float sz) {
        return rend_.measure(weight, sz, s, italic);
    };
    // split raw lines
    std::vector<std::string> rawLines;
    {
        const std::string& content = text_.content;
        size_t pos = 0;
        while (pos <= content.size()) {
            size_t nl = content.find('\n', pos);
            if (nl == std::string::npos) nl = content.size();
            std::string ln = content.substr(pos, nl - pos);
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            rawLines.push_back(ln);
            if (nl == content.size()) break;
            pos = nl + 1;
        }
    }
    auto emitLine = [&](std::vector<TextState::MdRun>&& runs, TextState::MdLine::Kind kind, float height, int listNum) {
        TextState::MdLine ml;
        ml.kind = kind;
        ml.runs = std::move(runs);
        ml.height = height;
        ml.listNum = listNum;
        text_.mdTotalH += height;
        text_.mdLines.push_back(std::move(ml));
    };
    auto wrapRuns = [&](const std::vector<TextState::MdRun>& runs, TextState::MdLine::Kind kind, int listNum, float indent) {
        int baseWeight = (kind == TextState::MdLine::H1 || kind == TextState::MdLine::H2 || kind == TextState::MdLine::H3) ? fw::semibold : fw::regular;
        float sizeScale = kind == TextState::MdLine::H1 ? 1.75f : kind == TextState::MdLine::H2 ? 1.45f : kind == TextState::MdLine::H3 ? 1.2f : 1.0f;
        float lineH = baseFs * sizeScale * 1.45f;
        float spaceBefore = kind == TextState::MdLine::H1 ? 18 : kind == TextState::MdLine::H2 ? 14 : kind == TextState::MdLine::H3 ? 10 : 0;
        float avail = maxW - indent;
        // tokenize into styled words
        std::vector<MdWord> words;
        for (auto& r : runs) {
            size_t p = 0;
            bool firstInRun = true;
            while (p < r.text.size()) {
                size_t sp = r.text.find(' ', p);
                if (sp == std::string::npos) sp = r.text.size();
                std::string w = r.text.substr(p, sp - p);
                if (!w.empty()) {
                    MdWord mw;
                    mw.text = w; mw.weight = r.weight; mw.italic = r.italic; mw.code = r.code; mw.link = r.link;
                    mw.sizeScale = sizeScale;
                    mw.spaceBefore = !words.empty();
                    words.push_back(mw);
                }
                firstInRun = false;
                (void)firstInRun;
                p = sp + 1;
            }
        }
        if (words.empty()) {
            emitLine({}, kind, lineH + spaceBefore, listNum);
            return;
        }
        auto wordW = [&](const MdWord& w) { return meas(w.text, w.weight, w.italic, baseFs * w.sizeScale); };
        std::vector<TextState::MdRun> cur;
        float curX = 0;
        float pendingSpace = 0;
        auto flushLine = [&](bool last) {
            (void)last;
            emitLine(std::move(cur), kind, lineH + (cur.empty() ? 0 : spaceBefore), listNum);
            cur.clear();
            spaceBefore = 0;
            curX = 0;
            pendingSpace = 0;
        };
        for (auto& w : words) {
            float ww = wordW(w);
            float need = ww + (cur.empty() ? 0 : (w.spaceBefore ? pendingSpace : 0));
            if (!cur.empty() && curX + need > avail) {
                flushLine(false);
                need = ww;
            }
            // hard-split overlong words
            while (ww > avail) {
                float budget = avail - curX - (cur.empty() ? 0 : pendingSpace);
                if (budget < avail * 0.25f && !cur.empty()) { flushLine(false); budget = avail; }
                size_t lo = 0, hi = w.text.size(), best = 0;
                while (lo <= hi) {
                    size_t mid = (lo + hi) / 2;
                    std::string pre = w.text.substr(0, mid);
                    while (!pre.empty() && ((unsigned char)pre.back() & 0xC0) == 0x80) pre.pop_back();
                    if (meas(pre, w.weight, w.italic, baseFs * w.sizeScale) <= budget) { best = pre.size(); lo = mid + 1; }
                    else { if (mid == 0) break; hi = mid - 1; }
                }
                if (best == 0) best = 1;
                TextState::MdRun part;
                part.text = w.text.substr(0, best);
                part.weight = w.weight; part.italic = w.italic; part.code = w.code; part.link = w.link;
                part.sizeScale = w.sizeScale;
                part.x = curX + (cur.empty() ? 0 : pendingSpace);
                part.w = meas(part.text, w.weight, w.italic, baseFs * w.sizeScale);
                cur.push_back(part);
                w.text = w.text.substr(best);
                flushLine(false);
                ww = wordW(w);
            }
            if (w.text.empty()) continue;
            TextState::MdRun run;
            run.text = w.text; run.weight = w.weight; run.italic = w.italic; run.code = w.code; run.link = w.link;
            run.sizeScale = w.sizeScale;
            run.x = curX + (cur.empty() ? 0 : pendingSpace);
            run.w = ww;
            curX = run.x + ww;
            cur.push_back(run);
            pendingSpace = meas(" ", w.weight, w.italic, baseFs * w.sizeScale);
        }
        if (!cur.empty()) flushLine(true);
    };

    bool inCode = false;
    for (auto& raw : rawLines) {
        std::string stripped = trim(raw);
        if (startsWith(stripped, "```")) { inCode = !inCode; continue; }
        if (inCode) {
            TextState::MdLine ml;
            ml.kind = TextState::MdLine::Code;
            ml.codeText = raw;
            ml.height = baseFs * 1.5f;
            text_.mdTotalH += ml.height;
            text_.mdLines.push_back(std::move(ml));
            continue;
        }
        if (stripped.empty()) {
            TextState::MdLine ml;
            ml.kind = TextState::MdLine::Blank;
            ml.height = baseFs * 0.85f;
            text_.mdTotalH += ml.height;
            text_.mdLines.push_back(std::move(ml));
            continue;
        }
        bool isHr = stripped.size() >= 3;
        if (isHr) {
            for (char ch : stripped) if (ch != '-' && ch != '*' && ch != '_') isHr = false;
        }
        if (isHr) {
            TextState::MdLine ml;
            ml.kind = TextState::MdLine::Hr;
            ml.height = baseFs * 1.2f;
            text_.mdTotalH += ml.height;
            text_.mdLines.push_back(std::move(ml));
            continue;
        }
        // heading
        int hashes = 0;
        while (hashes < (int)stripped.size() && stripped[hashes] == '#') hashes++;
        if (hashes >= 1 && hashes <= 6 && hashes < (int)stripped.size() && stripped[hashes] == ' ') {
            auto kind = hashes == 1 ? TextState::MdLine::H1 : hashes == 2 ? TextState::MdLine::H2 : TextState::MdLine::H3;
            auto runs = parseInlineRuns(trim(stripped.substr(hashes + 1)), fw::semibold, 1.0f);
            wrapRuns(runs, kind, 0, 0);
            continue;
        }
        if (stripped[0] == '>') {
            std::string content = trim(stripped.substr(1));
            auto runs = parseInlineRuns(content, fw::regular, 1.0f);
            wrapRuns(runs, TextState::MdLine::Quote, 0, 24);
            continue;
        }
        if ((startsWith(stripped, "- ") || startsWith(stripped, "* "))) {
            auto runs = parseInlineRuns(trim(stripped.substr(2)), fw::regular, 1.0f);
            wrapRuns(runs, TextState::MdLine::List, 0, 36);
            continue;
        }
        {
            int num = 0;
            bool isNum = false;
            size_t p = 0;
            while (p < stripped.size() && isdigit((unsigned char)stripped[p])) { num = num * 10 + (stripped[p] - '0'); p++; }
            if (p > 0 && p + 1 < stripped.size() && stripped[p] == '.' && stripped[p + 1] == ' ') isNum = true;
            if (isNum) {
                auto runs = parseInlineRuns(trim(stripped.substr(p + 2)), fw::regular, 1.0f);
                wrapRuns(runs, TextState::MdLine::List, num, 44);
                continue;
            }
        }
        auto runs = parseInlineRuns(stripped, fw::regular, 1.0f);
        wrapRuns(runs, TextState::MdLine::Para, 0, 0);
    }
    text_.scrollT = std::max(0.0f, std::min(textMaxScroll(), text_.scrollT));
    text_.scroll = text_.scrollT;
}

void App::drawTextMarkdown(float cardX, float cardY0, float cardW, float cardY1) {
    float baseFs = textFontSize();
    float y = cardY0 + 20 - text_.scroll;
    for (auto& line : text_.mdLines) {
        float lh = line.height;
        if (y + lh < cardY0 || y > cardY1) { y += lh; continue; }
        float lx = cardX + 24;
        if (line.kind == TextState::MdLine::Hr) {
            rend_.drawRect(cardX + 24, y + lh * 0.5f, cardW - 48, 1.5f, theme_.separator);
        } else if (line.kind == TextState::MdLine::Code) {
            float tw = rend_.measure(fw::regular, baseFs * 0.92f, line.codeText);
            float bw2 = std::min(cardW - 48, tw + 20);
            rend_.drawRR(lx - 6, y + 2, bw2, lh - 4, 6, theme_.panelAlt);
            rend_.drawText(line.codeText, lx + 4, y + (lh - baseFs * 0.92f) * 0.5f, fw::regular, baseFs * 0.92f,
                           theme_.labelSecondary, 0, cardW - 56);
        } else if (line.kind != TextState::MdLine::Blank) {
            float textX = lx;
            if (line.kind == TextState::MdLine::List) {
                if (line.listNum > 0) {
                    std::string num = std::to_string(line.listNum) + ".";
                    rend_.drawText(num, lx, y + 2, fw::semibold, baseFs, theme_.accent);
                } else {
                    rend_.drawCircleFill(lx + 8, y + lh * 0.38f, 4, theme_.accent);
                }
                textX = lx + 32;
            } else if (line.kind == TextState::MdLine::Quote) {
                rend_.drawRect(lx - 4, y + 3, 3.5f, lh - 10, theme_.accent.withAlpha(180));
                textX = lx + 14;
            }
            for (auto& run : line.runs) {
                float rx = textX + run.x;
                float rfs = baseFs * run.sizeScale;
                Color col = run.link ? theme_.accent : (run.code ? theme_.label : theme_.label);
                if (line.kind == TextState::MdLine::Quote && !run.link && !run.code) col = theme_.labelSecondary;
                if (run.code) {
                    rend_.drawRR(rx - 5, y + 2, run.w + 10, lh - 8, 6, theme_.bgTertiary);
                }
                rend_.drawText(run.text, rx, y + lh - rfs * 1.45f, run.weight, rfs, col, 0, 0, run.italic);
                if (run.link) {
                    rend_.drawRect(rx, y + rfs + 3, run.w, 1.5f, theme_.accent.withAlpha(170));
                }
            }
        }
        y += lh;
    }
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

// ================= JSON editor =================
static std::string jsonPathJoin(const std::string& base, const std::string& key) {
    if (base.empty()) return key;
    return base + std::string(1, '\x1f') + key;
}
static std::vector<std::string> jsonPathSplit(const std::string& path) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t sep = path.find('\x1f', pos);
        if (sep == std::string::npos) sep = path.size();
        out.push_back(path.substr(pos, sep - pos));
        if (sep == path.size()) break;
        pos = sep + 1;
    }
    return out;
}
Json* App::jsonFindPath(const std::string& path) {
    if (path.empty()) return &json_.root;
    Json* cur = &json_.root;
    for (auto& seg : jsonPathSplit(path)) {
        if (cur->type == Json::Obj) {
            Json* next = nullptr;
            for (auto& kv : cur->obj) if (kv.first == seg) { next = &kv.second; break; }
            if (!next) return nullptr;
            cur = next;
        } else if (cur->type == Json::Arr) {
            int idx = atoi(seg.c_str());
            if (idx < 0 || idx >= (int)cur->arr.size()) return nullptr;
            cur = &cur->arr[idx];
        } else return nullptr;
    }
    return cur;
}
static void buildRowsRec(JsonState& js, Json& node, const std::string& path, const std::string& key, int depth) {
    JsonState::Row row;
    row.depth = depth;
    row.key = key;
    row.path = path;
    row.kind = (int)node.type;
    if (node.type == Json::Obj) {
        row.hasChildren = !node.obj.empty();
        row.count = (long long)node.obj.size();
        row.collapsed = js.collapsed.count(path) > 0;
    } else if (node.type == Json::Arr) {
        row.hasChildren = !node.arr.empty();
        row.count = (long long)node.arr.size();
        row.collapsed = js.collapsed.count(path) > 0;
    }
    js.rows.push_back(row);
    if (row.collapsed || !row.hasChildren) return;
    if (node.type == Json::Obj) {
        for (auto& kv : node.obj)
            buildRowsRec(js, kv.second, jsonPathJoin(path, kv.first), kv.first, depth + 1);
    } else if (node.type == Json::Arr) {
        for (size_t i = 0; i < node.arr.size(); i++) {
            std::string k = std::to_string(i);
            buildRowsRec(js, node.arr[i], jsonPathJoin(path, k), k, depth + 1);
        }
    }
}
void App::buildJsonRows() {
    json_.rows.clear();
    if (!json_.rootValid) return;
    buildRowsRec(json_, json_.root, "", json_.root.type == Json::Obj || json_.root.type == Json::Arr ? "" : "(root)", 0);
}
void App::openJsonEditor(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    if (p.loc.src == Src::Trash) { openProperties(paneIdx, viewIdx); return; }
    Entry cur = *e;
    std::string localPath; bool isTemp = false; std::string content; std::string err;
    toast(tr("Opening…"));
    if (!readLocalOrFtp(*this, p.loc, cur, store_, localPath, isTemp, content, err)) {
        toast(err.empty() ? tr("Could not open file") : err);
        return;
    }
    Json parsed = jsonParse(content);
    if (parsed.type == Json::Null) {
        // Distinguish truly-empty/null document from parse failure.
        std::string trimmed = trim(content);
        if (trimmed != "null") {
            if (isTemp) unlink(localPath.c_str());
            toast(tr("Invalid JSON"));
            return;
        }
    }
    closeTextViewer();
    json_.loc = p.loc;
    json_.entry = cur;
    json_.localPath = localPath;
    json_.isTemp = isTemp;
    json_.root = parsed;
    json_.rootValid = true;
    json_.dirty = false;
    json_.collapsed.clear();
    json_.scroll = json_.scrollT = 0;
    json_.open = true;
    json_.closing = false;
    json_.anim.snap(0);
    json_.anim.set(1);
    viewer_.open = false;
    buildJsonRows();
}
void App::closeJsonEditor(bool discard) {
    (void)discard;
    if (!json_.open || json_.closing) return;
    json_.closing = true;
    json_.anim.set(0);
}
void App::finishCloseJson() {
    if (json_.isTemp && !json_.localPath.empty()) unlink(json_.localPath.c_str());
    json_.open = false;
    json_.closing = false;
    json_.root = Json();
    json_.rootValid = false;
    json_.rows.clear();
    json_.collapsed.clear();
    json_.dirty = false;
    json_.isTemp = false;
}
void App::requestCloseJson() {
    if (json_.closing) return;
    if (sheet_.kind != SheetNone) return;
    if (json_.dirty) {
        openConfirm(tr("Discard Changes?"), tr("This JSON file has unsaved changes. Discard them?"),
                    "Discard", true, 9103, json_.loc, {}, activePane_);
    } else {
        closeJsonEditor(true);
    }
}
float App::jsonMaxScroll() const {
    float viewport = rend_.designH() - 56 - 44 - 16;
    float total = (float)json_.rows.size() * 40.0f;
    return std::max(0.0f, total - viewport);
}
void App::jsonScrollBy(float dy) {
    json_.scrollT = rubberizeScroll(json_.scrollT + dy, jsonMaxScroll());
    json_.lastScrollInput = timeSec_;
}
static std::string jsonValueText(const Json& v) {
    switch (v.type) {
        case Json::Str: return "\"" + v.s + "\"";
        case Json::Num: {
            if (v.n == (long long)v.n) return std::to_string((long long)v.n);
            char buf[32]; snprintf(buf, sizeof(buf), "%g", v.n); return buf;
        }
        case Json::Bool: return v.b ? tr("true") : tr("false");
        case Json::Obj: return "{ " + std::to_string(v.obj.size()) + " }";
        case Json::Arr: return "[ " + std::to_string(v.arr.size()) + " ]";
        default: return "null";
    }
}
void App::jsonActivateRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= (int)json_.rows.size()) return;
    JsonState::Row row = json_.rows[rowIdx];
    Json* node = jsonFindPath(row.path);
    if (!node) return;
    if (row.hasChildren) {
        if (json_.collapsed.count(row.path)) json_.collapsed.erase(row.path);
        else json_.collapsed.insert(row.path);
        buildJsonRows();
        return;
    }
    if (node->type == Json::Bool) {
        node->b = !node->b;
        json_.dirty = true;
        buildJsonRows();
        return;
    }
    if (node->type == Json::Str) {
        std::string out;
        if (showSwkbd(node->s, out, row.key.empty() ? tr("Value") : row.key, false, false, 1024, 0)) {
            node->s = out;
            json_.dirty = true;
            buildJsonRows();
        }
        return;
    }
    if (node->type == Json::Num) {
        std::string init = jsonValueText(*node);
        std::string out;
        if (showSwkbd(init, out, row.key.empty() ? tr("Value") : row.key, false, false, 64, 1)) {
            char* endp = nullptr;
            double v = strtod(out.c_str(), &endp);
            if (endp && *endp == '\0') {
                node->n = v;
                json_.dirty = true;
                buildJsonRows();
            } else {
                toast(tr("Not a valid number"));
            }
        }
        return;
    }
}
void App::jsonSave() {
    std::string pretty = jsonStringifyPretty(json_.root);
    std::string err;
    bool ok = false;
    if (json_.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(json_.loc.conn);
        if (c && writeTextFile(json_.localPath, pretty)) {
            ok = providerForConn(*c)->upload(*c, store_.decryptPass(*c), json_.localPath, json_.entry.path, err, nullptr);
        } else if (!c) err = "Connection not found.";
    } else {
        ok = writeTextFile(json_.localPath, pretty);
        if (!ok) err = "Could not write file.";
    }
    if (ok) {
        json_.dirty = false;
        toast(tr("Saved"));
    } else {
        toast(err.empty() ? tr("Save failed") : err);
    }
}
void App::drawJsonEditor() {
    float W = rend_.designW(), H = rend_.designH();
    rend_.drawRect(0, 0, W, H, theme_.bgSecondary);
    rend_.drawRect(0, 0, W, 56, theme_.material);
    rend_.drawRect(0, 55, W, 1, theme_.separator);
    json_.backRect = {12, 8, 40, 40};
    rend_.drawRR(json_.backRect.x, json_.backRect.y, 40, 40, rad::medium, theme_.panelAlt);
    rend_.drawIcon(Icon::Back, json_.backRect.x + 20, 28, 20, theme_.label);
    float tfs = type::headline * textFactor_;
    rend_.drawText(json_.entry.name, W * 0.5f, 28 - tfs * 0.5f - 1, fw::semibold, tfs, theme_.label, 1, W * 0.45f);
    // save button
    {
        float bw = 92, bh = 38;
        json_.saveRect = {W - 12 - bw, 9, bw, bh};
        Color bgc = json_.dirty ? theme_.accent : theme_.bgTertiary;
        rend_.drawRR(json_.saveRect.x, json_.saveRect.y, bw, bh, rad::pill, bgc);
        float fs2 = type::label * textFactor_;
        rend_.drawText(tr("Save"), W - 12 - bw * 0.5f, 9 + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2,
                       json_.dirty ? Color(255,255,255) : theme_.labelSecondary, 1);
    }
    float bodyY0 = 56, bodyY1 = H - 44;
    rend_.setClip(0, bodyY0, W, bodyY1 - bodyY0);
    float rowH = 40;
    float y = bodyY0 + 12 - json_.scroll;
    float kfs = type::body * textFactor_;
    for (size_t i = 0; i < json_.rows.size(); i++) {
        if (y + rowH < bodyY0 || y > bodyY1) { y += rowH; continue; }
        const auto& row = json_.rows[i];
        Json* node = jsonFindPath(row.path);
        float x = 24 + row.depth * 28;
        if (row.hasChildren) {
            rend_.drawIcon(row.collapsed ? Icon::ChevronRight : Icon::ChevronDown, x + 10, y + rowH * 0.5f, 16, theme_.labelSecondary);
            x += 28;
        } else {
            x += 28;
        }
        float keyW = 0;
        if (!row.key.empty()) {
            keyW = rend_.drawText(row.key, x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::semibold, kfs, theme_.label, 0, 260);
            x += keyW;
            rend_.drawText(":", x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::regular, kfs, theme_.labelTertiary);
            x += rend_.measure(fw::regular, kfs, ":") + 8;
        }
        if (node) {
            if (node->type == Json::Bool) {
                float bw = 76, bh = 26;
                float by = y + (rowH - bh) * 0.5f;
                rend_.drawRR(x, by, bw, bh, rad::pill, node->b ? theme_.accent : theme_.bgTertiary);
                rend_.drawText(node->b ? tr("true") : tr("false"), x + bw * 0.5f, by + bh * 0.5f - kfs * 0.5f - 1,
                               fw::semibold, kfs, node->b ? Color(255,255,255) : theme_.labelSecondary, 1);
            } else {
                Color vc = theme_.label;
                if (node->type == Json::Str) vc = theme_.success;
                else if (node->type == Json::Num) vc = theme_.accent;
                else if (node->type == Json::Null) vc = theme_.labelTertiary;
                else vc = theme_.labelSecondary;
                rend_.drawText(jsonValueText(*node), x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::regular, kfs, vc, 0, W - x - 48);
            }
        }
        y += rowH;
    }
    rend_.clearClip();
    float maxS = jsonMaxScroll();
    if (maxS > 0.5f) {
        float trackH = bodyY1 - bodyY0 - 24;
        float thumbH = std::max(36.0f, trackH * (trackH / (trackH + maxS)));
        float thumbY = bodyY0 + 12 + (trackH - thumbH) * (json_.scroll / maxS);
        rend_.drawRR(W - 18, bodyY0 + 12, 6, trackH, 3, theme_.bgTertiary.withAlpha(140));
        rend_.drawRR(W - 18, thumbY, 6, thumbH, 3, theme_.accent.withAlpha(170));
    }
    rend_.drawRect(0, H - 44, W, 44, theme_.material);
    rend_.drawRect(0, H - 44, W, 1, theme_.separator);
    float hfs = type::caption * textFactor_;
    std::string hint = lastInput_ == LastInput::Pad ? "[A] toggle / edit    [B] back    D-Pad scroll"
                         : lastInput_ == LastInput::Touch ? "Tap values to edit · drag to scroll"
                         : "Click values to edit · wheel to scroll";
    rend_.drawText(hint, 16, H - 22 - hfs * 0.5f, fw::medium, hfs, theme_.labelSecondary);
    float fa = std::max(0.0f, std::min(1.0f, json_.anim.x));
    if (fa < 0.999f) rend_.drawRect(0, 0, W, H, theme_.bg.withAlpha((uint8_t)((1.0f - fa) * 255.0f)));
}

// ================= extract =================
void App::enqueueExtract(const Loc& src, const Entry& entry) {
    if (extOf(entry.name) != "zip") {
        toast(tr("Only ZIP archives can be extracted"));
        return;
    }
    auto job = std::make_shared<Job>();
    job->kind = Job::Extract;
    job->srcLoc = src;
    job->items = {entry};
    job->cacheDir = store_.cacheDir();
    job->trashDir = store_.trashDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
        job->extractDest = uniquePath(store_.baseDir() + "extracted/" + entry.name.substr(0, entry.name.size() - 4));
    } else {
        job->extractZip = entry.path;
        std::string stem = entry.name.substr(0, entry.name.size() - 4);
        job->extractDest = uniquePath(joinPath(dirNameOf(entry.path), stem));
    }
    job->title = "Extracting " + entry.name;
    jobs_.enqueue(job);
    toast(job->title + "…");
}

} // namespace fx
