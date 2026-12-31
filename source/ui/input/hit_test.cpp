#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

// Pane hit-testing (design coords) + parent-location navigation helper.

Loc App::parentLocOf(const Loc& l) const {
    if (l.src == Src::Local) {
        Loc out = l;
        string parent = dirNameOf(l.path);
        if (parent.empty() || parent == "sdmc:") parent = "sdmc:/";
        out.path = parent;
        return out;
    }
    if (l.src == Src::Remote) {
        Loc out = l;
        string parent = dirNameOf(l.path);
        if (parent.empty()) parent = "/";
        out.path = parent;
        return out;
    }
    return l;
}

int App::paneAt(float x, float y) const {
    if (y < contentTop_ || y > contentBottom_) return -1;
    for (int i = 0; i < splitCount_ && i < (int)paneRects_.size(); i++) {
        const auto& r = paneRects_[i];
        if (x >= r.x && x < r.x + r.w) return i;
    }
    return -1;
}

int App::viewIdxAt(int pane, float x, float y) const {
    if (pane < 0 || pane >= (int)panes_.size()) return -1;
    const Pane& p = panes_[pane];
    for (int i = 0; i < (int)p.itemRects.size(); i++) {
        const RectF& r = p.itemRects[i];
        float ax = r.x, ay = r.y; // itemRects stored in absolute design coords (see computePaneItems)
        if (x >= ax && x < ax + r.w && y >= ay && y < ay + r.h) return i;
    }
    return -1;
}

int App::viewIdxAtThumb(int pane, float x, float y) const {
    int vi = viewIdxAt(pane, x, y);
    if (vi < 0) return -1;
    const Pane& p = panes_[pane];
    const RectF& r = p.itemRects[vi];
    if (p.viewMode == 0) {
        // grid: thumbnail zone only (labels/padding below count as empty)
        float thumbH = r.h - 46;
        if (x >= r.x + sp::s8 && x < r.x + r.w - sp::s8 && y >= r.y + sp::s4 && y < r.y + sp::s4 + thumbH)
            return vi;
        return -1;
    }
    // list: icon box only
    float iconX = r.x + sp::s12 + (p.selecting ? 36 : 0);
    if (x >= iconX && x < iconX + 44 && y >= r.y + 6 && y < r.y + r.h - 6)
        return vi;
    return -1;
}

} // namespace fx
