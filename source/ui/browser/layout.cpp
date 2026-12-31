#include "app.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Browser layout: pane rects/splitter springs and item geometry.

// ---------------- layout ----------------
void App::computeLayout(float dt) {
    float targetSide = 0;
    if (splitCount_ == 1) targetSide = sidebarCollapsed_ ? lay::sidebarRailW : lay::sidebarW;
    sidebarXS_.target = targetSide;
    sidebarXS_.update(dt); // Spring snaps instantly when g_reduceMotion
    barAnim_.target = (float)(splitCount_ - 1);
    barAnim_.update(dt);

    float areaX = sidebarXS_.x;
    float areaW = rend_.designW() - areaX;
    contentTop_ = lay::toolbarH;
    contentBottom_ = rend_.designH() - lay::promptBarH;

    // target pane rects
    struct TR { float x, w; };
    TR targets[3] = {{areaX, areaW}, {areaX, areaW}, {areaX, areaW}};
    float minFrac = areaW > 0 ? std::min(0.3f, 300.0f / areaW) : 0.2f;
    if (splitCount_ == 2) {
        float d = std::max(minFrac, std::min(1.0f - minFrac, divider1_));
        targets[0] = {areaX, areaW * d};
        targets[1] = {areaX + areaW * d, areaW * (1 - d)};
    } else if (splitCount_ == 3) {
        float d1 = std::max(minFrac, std::min(1.0f - 2 * minFrac, divider1_));
        float d2 = std::max(d1 + minFrac, std::min(1.0f - minFrac, divider2_));
        targets[0] = {areaX, areaW * d1};
        targets[1] = {areaX + areaW * d1, areaW * (d2 - d1)};
        targets[2] = {areaX + areaW * d2, areaW * (1 - d2)};
    }

    paneRects_.assign(3, PaneRect());
    for (int i = 0; i < 3; i++) {
        auto& sx = paneSpringsX_[i];
        auto& sw = paneSpringsW_[i];
        if (sw.x == 0 && sx.x == 0 && i < splitCount_) { sx.snap(targets[i].x); sw.snap(targets[i].w); }
        sx.target = targets[i].x;
        sw.target = targets[i].w;
        sx.update(dt); sw.update(dt); // Springs snap instantly when g_reduceMotion
        paneRects_[i] = {sx.x, sw.x, contentTop_, contentBottom_ - contentTop_};
    }

    // sidebar scroll smoothing
    if (g_reduceMotion) sideScroll_ = sideScrollT_;
    else sideScroll_ += (sideScrollT_ - sideScroll_) * std::min(1.0f, dt * 14.0f);
    if (std::abs(sideScrollT_ - sideScroll_) < 0.5f) sideScroll_ = sideScrollT_;
    sideScrollT_ = std::max(0.0f, sideScrollT_);

    for (int i = 0; i < (int)panes_.size(); i++) {
        Pane& p = panes_[i];
        p.originX = paneRects_[i].x;
        p.originY = contentTop_ + lay::pathbarH;
        if (g_reduceMotion) p.scroll = p.scrollTarget;
        else p.scroll += (p.scrollTarget - p.scroll) * std::min(1.0f, dt * 16.0f);
        if (std::abs(p.scrollTarget - p.scroll) < 0.5f) p.scroll = p.scrollTarget;
        // Overscroll bounce-back: after input ends, spring target to bounds.
        {
            float viewportH = (contentBottom_ - contentTop_) - lay::pathbarH;
            float maxS = std::max(0.0f, p.contentH - viewportH);
            if ((p.scrollTarget < 0 || p.scrollTarget > maxS) && timeSec_ - p.lastScrollInput > 0.15)
                p.scrollTarget = std::max(0.0f, std::min(maxS, p.scrollTarget));
        }
        if (g_reduceMotion) p.navShift = 0;
        else {
            p.navShift *= std::pow(0.001f, dt); // decay ~ fast
            if (std::abs(p.navShift) < 0.3f) p.navShift = 0;
        }
        computePaneItems(p, paneRects_[i].w);
    }
}

float App::paneContentW(int i) const {
    if (i < 0 || i >= (int)paneRects_.size()) return rend_.designW();
    return paneRects_[i].w;
}

void App::computePaneItems(Pane& p, float paneW) {
    float margin = sp::s16;
    float gap = sp::s12;
    float availW = std::max(80.0f, paneW - margin * 2);
    p.itemRects.clear();
    float viewportH = (contentBottom_ - contentTop_) - lay::pathbarH;
    if (p.viewMode == 0) {
        float ideal = paneW >= 900 ? 176.0f : (paneW >= 520 ? 168.0f : 148.0f);
        int cols = std::max(1, (int)((availW + gap) / (ideal + gap)));
        float cellW = (availW - (cols - 1) * gap) / std::max(1, cols);
        float thumbH = cellW * 0.70f;
        float cellH = thumbH + 46;
        p.cols = cols; p.cellW = cellW; p.cellH = cellH;
        float totalH = margin;
        for (int i = 0; i < (int)p.view.size(); i++) {
            int col = i % cols, row = i / cols;
            float x = p.originX + margin + col * (cellW + gap);
            float y = p.originY + margin + row * (cellH + gap) - p.scroll;
            p.itemRects.push_back({x, y, cellW, cellH});
            totalH = margin + (row + 1) * (cellH + gap);
        }
        p.contentH = totalH;
    } else {
        float rowH = 56;
        p.cols = 1; p.cellW = availW; p.cellH = rowH;
        for (int i = 0; i < (int)p.view.size(); i++) {
            float x = p.originX + margin;
            float y = p.originY + margin + i * (rowH + sp::s8) - p.scroll;
            p.itemRects.push_back({x, y, availW, rowH});
        }
        p.contentH = margin * 2 + (int)p.view.size() * (rowH + sp::s8);
    }
    (void)viewportH;
}

} // namespace fx
