#include "app.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Top-level frame composition for the browser window.

void App::draw() {
    rend_.beginFrame();
    // Snapshot last frame's focused header button (the list is rebuilt below)
    // so drawPathBar can draw the controller focus ring as it redraws.
    headerFocusId_.clear();
    headerFocusPane_ = -1;
    if (zone_ == Zone::Header) {
        auto hb = headerBtnsForPane(activePane_);
        if (!hb.empty()) {
            headerFocus_ = std::max(0, std::min(headerFocus_, (int)hb.size() - 1));
            if (!hb[headerFocus_].enabled) {
                int found = -1;
                for (int k = headerFocus_ + 1; k < (int)hb.size() && found < 0; k++) if (hb[k].enabled) found = k;
                for (int k = headerFocus_ - 1; k >= 0 && found < 0; k--) if (hb[k].enabled) found = k;
                if (found >= 0) headerFocus_ = found;
            }
            if (hb[headerFocus_].enabled) {
                headerFocusId_ = hb[headerFocus_].id;
                headerFocusPane_ = activePane_;
            }
        }
    }
    headerBtns_.clear();
    toastRects_.clear();

    rend_.clear(theme_.bg);

    rebuildSideRows();

    if (player_.open) {
        drawAudioPlayer();
    } else if (viewer_.open) {
        drawViewer();
    } else if (text_.open) {
        drawTextViewer();
    } else if (json_.open) {
        drawJsonEditor();
    } else {
        if (sidebarXS_.x > 1) drawSidebar();
        drawToolbar();
        for (int i = 0; i < splitCount_; i++) drawPane(i);
        // dividers
        for (int di = 0; di < splitCount_ - 1; di++) {
            float dx = paneRects_[di].x + paneRects_[di].w;
            bool focused = zone_ == Zone::Divider && dividerFocus_ == di;
            bool dragging = dividerDown_ && dividerDragIdx_ == di;
            rend_.drawRect(dx - 0.5f, contentTop_, 1, contentBottom_ - contentTop_, theme_.separator);
            bool hovDiv = lastInput_ == LastInput::Mouse && std::abs(mouseX_ - dx) <= 14;
            float gw = (dragging || focused) ? 14 : (hovDiv ? 12 : 10);
            float gh = 58;
            float gx = dx - gw * 0.5f, gy = (contentTop_ + contentBottom_) * 0.5f - gh * 0.5f;
            rend_.drawRR(gx, gy, gw, gh, gw * 0.5f, focused || dragging ? theme_.accent : (hovDiv ? theme_.accentSoft : theme_.bgTertiary));
        }
        drawPromptBar();
    }

    if (drag_.active) drawDragGhost();
    if (sheet_.kind != SheetNone) drawSheet();
    drawToasts();
    if (locked_) drawLock();
    else if (!viewer_.open || true) drawCursor();

    // job completion toasts: poll lazily here (cheap, runs per frame but guarded by static set)
    {
        static std::set<int> announced;
        auto snap = jobs_.snapshot();
        for (auto& j : snap) {
            if (j->done && !j->failed && !announced.count(j->id)) {
                announced.insert(j->id);
                if (j->kind == platform::Job::Update) {
                    updateReady_ = true;
                    toast(tr("Update downloaded"), tr("Restart"), 9204);
                    continue;
                }
                toast(j->title + tr(" — done"));
                for (int i = 0; i < splitCount_; i++) refreshPane(i);
            } else if (j->done && j->failed && !announced.count(j->id)) {
                announced.insert(j->id);
                toast(j->title + tr(" failed: ") + j->error);
                for (int i = 0; i < splitCount_; i++) refreshPane(i);
            }
        }
        if (announced.size() > 200) announced.clear();
    }
}

} // namespace fx
