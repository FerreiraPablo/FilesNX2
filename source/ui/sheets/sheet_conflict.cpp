#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Conflict dialog sheet: shows the incoming item and the existing
// destination item side by side (stacked detail blocks) with per-item
// actions — Replace/Merge, Rename (auto-numbered), Cancel — plus a
// "Do this for all items" check that repeats the decision across the
// whole transaction. Focus: 0 primary, 1 rename, 2 cancel, 3 apply-all.

void App::drawConflictSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    auto& c = sheet_.conflict;
    float tfs = type::title * textFactor_;
    float mfs = type::body * textFactor_;
    float lfs = type::label * textFactor_;
    float cfs = type::caption * textFactor_;
    float fsBtn = type::headline * textFactor_;

    const char* primaryLabel = c.isDir ? tr("Merge") : tr("Replace");
    float bwPrimary = std::max(150.0f, rend_.measure(fw::semibold, fsBtn, primaryLabel) + 52);
    float bwRename = std::max(150.0f, rend_.measure(fw::semibold, fsBtn, tr("Rename")) + 52);
    float bwCancel = std::max(150.0f, rend_.measure(fw::semibold, fsBtn, tr("Cancel")) + 52);
    float pw = std::max(600.0f, bwPrimary + bwRename + bwCancel + sp::s12 * 2 + sp::s64);
    if (pw > W - 32) pw = W - 32;
    float bh = 44;
    float innerW = pw - sp::s64;

    // Message wrapped to the panel width (long translations must fit).
    std::vector<std::string> lines;
    {
        std::string msg = tr("An item with the same name already exists in the destination.");
        std::string line;
        size_t pos = 0;
        while (pos < msg.size()) {
            size_t sp2 = msg.find(' ', pos);
            if (sp2 == string::npos) sp2 = msg.size();
            std::string word = msg.substr(pos, sp2 - pos);
            std::string trial = line.empty() ? word : line + " " + word;
            if (rend_.measure(fw::regular, mfs, trial) > innerW && !line.empty()) { lines.push_back(line); line = word; }
            else line = trial;
            pos = sp2 + 1;
            if (lines.size() > 3) break;
        }
        if (!line.empty() && lines.size() <= 3) lines.push_back(line);
    }

    float blockH = lfs * 1.35f + 4 + mfs * 1.35f + 2 + cfs * 1.35f + 2 + cfs * 1.35f;
    float progH = c.total > 1 ? cfs * 1.35f + 8 : 0;
    float checkH = c.remaining > 1 ? 44 : 0;
    float ph = sp::s24 + tfs + 10 + progH + (float)lines.size() * (mfs + 6) + sp::s20
             + blockH + sp::s16 + blockH + (checkH > 0 ? 8 + checkH : 0)
             + sp::s32 + bh + sp::s32;
    if (ph > H - 40) ph = H - 40;
    float x = W * 0.5f - pw * 0.5f, y = H * 0.5f - ph * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 22);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    rend_.drawText(sheet_.title, x + pw * 0.5f, y + sp::s24, fw::semibold, tfs, theme_.label, 1, pw - 48);

    float ly = y + sp::s24 + tfs + 10;
    if (c.total > 1) {
        rend_.drawText(trf("%d of %d", c.total - c.remaining + 1, c.total), x + pw * 0.5f, ly,
                       fw::regular, cfs, theme_.labelSecondary, 1);
        ly += progH;
    }
    for (auto& ln : lines) {
        rend_.drawText(ln, x + pw * 0.5f, ly, fw::regular, mfs, theme_.labelSecondary, 1, innerW);
        ly += mfs + 6;
    }
    ly += sp::s20;

    auto drawBlock = [&](const char* label, const Entry& e, const std::string& path) {
        float bx = x + sp::s32;
        rend_.drawIcon(iconFor(e), bx + 14, ly + blockH * 0.5f, 26, theme_.labelSecondary);
        float tx = bx + 40;
        rend_.drawText(label, tx, ly, fw::semibold, lfs, theme_.labelSecondary, 0, innerW - 40);
        ly += lfs * 1.35f + 4;
        rend_.drawText(e.name, tx, ly, fw::semibold, mfs, theme_.label, 0, innerW - 40);
        ly += mfs * 1.35f + 2;
        rend_.drawText(path, tx, ly, fw::regular, cfs, theme_.labelSecondary, 0, innerW - 40);
        ly += cfs * 1.35f + 2;
        std::string meta = e.dir ? string(kindLabel(e.kind))
                                 : formatSize(e.size) + " · " + formatDateTime((time_t)e.mtime);
        rend_.drawText(meta, tx, ly, fw::regular, cfs, theme_.labelTertiary, 0, innerW - 40);
        ly += cfs * 1.35f;
    };
    drawBlock(tr("New item"), c.srcEntry, c.srcPath);
    ly += sp::s16;
    drawBlock(tr("Existing item"), c.dstEntry, c.dstPath);

    float by = y + ph - bh - sp::s32;
    if (c.remaining > 1) {
        ly += 8;
        float rowY = ly;
        float checkX = x + sp::s32;
        RectF checkRect{checkX, rowY, 24, 24};
        bool focused = sheet_.focusIdx == 3;
        rend_.drawRR(checkRect.x, checkRect.y, 24, 24, 6, c.applyAll ? theme_.accent : theme_.panelAlt);
        if (c.applyAll)
            rend_.drawIcon(Icon::Check, checkRect.x + 12, checkRect.y + 12, 15, Color(255,255,255));
        float labelW = rend_.measure(fw::medium, mfs, tr("Do this for all items"));
        rend_.drawText(tr("Do this for all items"), checkX + 34, rowY + 12 - mfs * 0.5f - 1,
                       fw::medium, mfs, theme_.label, 0, innerW - 34);
        if (focused)
            rend_.drawRROutline(checkX - 3, rowY - 3, 30 + labelW + 6, 30, 8, theme_.accent, 2.5f);
        RectF rowRect{checkX, rowY, 30 + labelW, 24};
        if (clicked && rowRect.contains(clickX, clickY)) {
            sheet_.focusIdx = 3;
            sheet_.conflict.applyAll = !sheet_.conflict.applyAll;
            return;
        }
    }

    float totalBtnW = bwPrimary + bwRename + bwCancel + sp::s12 * 2;
    float bx0 = x + pw * 0.5f - totalBtnW * 0.5f;
    auto button = [&](float bx, float bw, const char* label, int idx, const Color& bg, const Color& fg) {
        RectF br{bx, by, bw, bh};
        bool focused = sheet_.focusIdx == idx;
        rend_.drawRR(bx, by, bw, bh, rad::pill, bg);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        rend_.drawText(label, bx + bw * 0.5f, by + bh * 0.5f - fsBtn * 0.5f - 1, fw::semibold, fsBtn, fg, 1, bw - sp::s24);
        return clicked && br.contains(clickX, clickY);
    };
    if (button(bx0, bwPrimary, primaryLabel, 0, c.isDir ? theme_.accent : theme_.danger, Color(255,255,255))) {
        sheet_.focusIdx = 0; resolveConflict(0); return;
    }
    if (button(bx0 + bwPrimary + sp::s12, bwRename, tr("Rename"), 1,
               sheet_.focusIdx == 1 ? theme_.accentSoft : theme_.panelAlt, theme_.label)) {
        sheet_.focusIdx = 1; resolveConflict(1); return;
    }
    if (button(bx0 + bwPrimary + bwRename + sp::s12 * 2, bwCancel, tr("Cancel"), 2,
               sheet_.focusIdx == 2 ? theme_.accentSoft : theme_.panelAlt, theme_.label)) {
        sheet_.focusIdx = 2; resolveConflict(2); return;
    }
    (void)slide;
}

} // namespace fx
