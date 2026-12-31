#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Confirm dialog sheet.

void App::drawConfirmSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float tfs = type::title * textFactor_;
    float mfs = type::body * textFactor_;
    // Buttons size to their (possibly long) translated labels; the panel
    // widens to fit both instead of clipping text.
    float fsBtn = type::headline * textFactor_;
    float bwCancel = std::max(150.0f, rend_.measure(fw::semibold, fsBtn, tr("Cancel")) + 52);
    float bwConfirm = std::max(150.0f, rend_.measure(fw::semibold, fsBtn, sheet_.confirmLabel) + 52);
    float pw = std::max(460.0f, bwCancel + bwConfirm + sp::s16 + sp::s64);
    if (pw > W - 32) pw = W - 32;
    // Message wrapped first: the panel height fits the actual line count
    // (longer translations must never be truncated or hit the buttons).
    std::vector<std::string> lines;
    {
        std::string msg = sheet_.message, line;
        size_t pos = 0;
        while (pos < msg.size()) {
            size_t sp2 = msg.find(' ', pos);
            if (sp2 == string::npos) sp2 = msg.size();
            std::string word = msg.substr(pos, sp2 - pos);
            std::string trial = line.empty() ? word : line + " " + word;
            if (rend_.measure(fw::regular, mfs, trial) > pw - 56 && !line.empty()) { lines.push_back(line); line = word; }
            else line = trial;
            pos = sp2 + 1;
            if (lines.size() > 6) break;
        }
        if (!line.empty() && lines.size() <= 6) lines.push_back(line);
    }
    float bh = 44;
    float ph = sp::s24 + tfs + sp::s16 + (float)lines.size() * (mfs + 6) + sp::s32 + bh + sp::s32;
    if (ph > H - 40) ph = H - 40;
    float x = W * 0.5f - pw * 0.5f, y = H * 0.5f - ph * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 22);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    rend_.drawText(sheet_.title, x + pw * 0.5f, y + sp::s24, fw::semibold, tfs, theme_.label, 1, pw - 48);
    float ly = y + sp::s24 + tfs + sp::s16;
    for (auto& ln : lines) { rend_.drawText(ln, x + pw * 0.5f, ly, fw::regular, mfs, theme_.labelSecondary, 1); ly += mfs + 6; }
    float by = y + ph - bh - sp::s32;
    // Cancel
    {
        float bx = x + pw * 0.5f - bwCancel - sp::s8;
        RectF br{bx, by, bwCancel, bh};
        bool focused = sheet_.focusIdx == 0;
        rend_.drawRR(bx, by, bwCancel, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bwCancel + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs = type::headline * textFactor_;
        rend_.drawText(tr("Cancel"), bx + bwCancel * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs, theme_.label, 1, bwCancel - sp::s24);
        if (clicked && br.contains(clickX, clickY)) { closeSheet(); return; }
    }
    // Confirm
    {
        float bx = x + pw * 0.5f + sp::s8;
        RectF br{bx, by, bwConfirm, bh};
        bool focused = sheet_.focusIdx == 1;
        Color bgc = sheet_.destructive ? theme_.danger : theme_.accent;
        rend_.drawRR(bx, by, bwConfirm, bh, rad::pill, bgc);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bwConfirm + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs = type::headline * textFactor_;
        rend_.drawText(sheet_.confirmLabel, bx + bwConfirm * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs, Color(255,255,255), 1, bwConfirm - sp::s24);
        if (clicked && br.contains(clickX, clickY)) { sheet_.focusIdx = 1; sheetActivateFocused(); return; }
    }
    (void)slide;
}

} // namespace fx
