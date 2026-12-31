#include "app.h"
#include <algorithm>
#include <cctype>
#include <cmath>

// Markdown renderer component: parses the text reader's content into
// styled lines and draws them. Plain-text wrapping is viewer_text.cpp.

namespace fx {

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

} // namespace fx
