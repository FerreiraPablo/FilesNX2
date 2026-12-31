#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace platform;

// Jobs sheet (background transfers/transcodes).

void App::drawJobsSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 620, ph = 640;
    if (ph > H - 40) ph = H - 40;
    float x = W * 0.5f - pw * 0.5f, y = (H - ph) * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 24);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText(tr("Transfers"), x + sp::s32, y + sp::s24, fw::semibold, tfs, theme_.label);
    auto snap = jobs_.snapshot();
    float cy = y + sp::s24 + tfs + sp::s20;
    if (snap.empty()) {
        float fs = type::body * textFactor_;
        rend_.drawIcon(Icon::Download, x + pw * 0.5f, cy + 60, 44, theme_.labelTertiary);
        rend_.drawText(tr("No transfers yet"), x + pw * 0.5f, cy + 100, fw::semibold, fs, theme_.label, 1);
        rend_.drawText(tr("Copy, move, upload and download jobs appear here."),
                       x + pw * 0.5f, cy + 128, fw::regular, type::label * textFactor_, theme_.labelSecondary, 1);
    }
    // Display order: active jobs first (snapshot order, matching the cancel
    // focus mapping), then most recently finished. Overflow is summarized
    // with "+N more" instead of silently hiding rows behind the Done button.
    std::vector<std::shared_ptr<Job>> disp;
    for (auto& j : snap) if (!j->done) disp.push_back(j);
    for (int i = (int)snap.size() - 1; i >= 0; i--) if (snap[i]->done) disp.push_back(snap[i]);
    int focusSeen = -1;
    int shownJobs = 0;
    for (auto& j : disp) {
        float rowH = 76;
        if (cy + rowH > y + ph - 92) break;
        float fs = type::body * textFactor_;
        rend_.drawText(j->title, x + sp::s32, cy, fw::semibold, fs, theme_.label, 0, pw - 180);
        std::string status = j->status;
        if (!j->done && j->pct >= 0) { char buf[48]; snprintf(buf, sizeof(buf), "%s · %d%%", status.c_str(), (int)(j->pct * 100)); status = buf; }
        float sfs = type::caption * textFactor_;
        rend_.drawText(status, x + sp::s32, cy + fs + 4, fw::regular, sfs,
                       j->failed ? theme_.danger : theme_.labelSecondary, 0, pw - 180);
        // progress track
        float trackX = x + sp::s32, trackY = cy + fs + sfs + 10;
        float trackW = pw - sp::s64 - 110;
        rend_.drawRR(trackX, trackY, trackW, 7, rad::pill, theme_.bgTertiary);
        float pct = j->done ? 1.0f : std::max(0.0f, j->pct);
        if (j->pct >= 0 || j->done) rend_.drawRR(trackX, trackY, std::max(12.0f, trackW * pct), 7, rad::pill, j->failed ? theme_.danger : theme_.accent);
        if (!j->done) {
            focusSeen++;
            float bw = 92, bh = 34;
            float bx = x + pw - sp::s32 - bw, by = cy + 6;
            RectF br{bx, by, bw, bh};
            bool focused = sheet_.focusIdx == focusSeen;
            rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
            if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
            float bfs = type::label * textFactor_;
            rend_.drawText(tr("Cancel"), bx + bw * 0.5f, by + bh * 0.5f - bfs * 0.5f - 1, fw::semibold, bfs, theme_.danger, 1);
            if (clicked && br.contains(clickX, clickY)) { j->cancel = true; return; }
        }
        cy += rowH + sp::s12;
        shownJobs++;
    }
    if ((int)disp.size() > shownJobs) {
        char mb[32];
        snprintf(mb, sizeof(mb), "+%d more", (int)disp.size() - shownJobs);
        rend_.drawText(mb, x + sp::s32, cy + 2, fw::regular, type::caption * textFactor_, theme_.labelSecondary, 0);
    }
    // close
    float bw = 130, bh = 42;
    float bx = x + pw - sp::s32 - bw, by = y + ph - bh - sp::s32;
    RectF br{bx, by, bw, bh};
    rend_.drawRR(bx, by, bw, bh, rad::pill, theme_.panelAlt);
    float fs2 = type::body * textFactor_;
    rend_.drawText(tr("Done"), bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, theme_.label, 1);
    if (clicked && br.contains(clickX, clickY)) closeSheet();
}

} // namespace fx
