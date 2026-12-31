#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

// Drag & drop: ghost tracking, hover targets, drop/cancel.

void App::startDragIfNeeded(float x, float y) {
    int pi = ptr_.downPane, vi = ptr_.downViewIdx;
    if (pi < 0 || vi < 0) return;
    Pane& p = panes_[pi];
    const Entry* e = entryAt(pi, vi);
    if (!e) return;
    if (!p.selected.count(e->path)) {
        p.selected.clear();
        p.selected.insert(e->path);
    }
    drag_.items.clear();
    for (auto& en : selectedEntries(pi)) drag_.items.push_back({p.loc, en});
    if (drag_.items.empty()) drag_.items.push_back({p.loc, *e});
    drag_.active = true;
    drag_.controllerGrab = false;
    drag_.sourcePane = pi;
    RectF r = (vi < (int)p.itemRects.size()) ? p.itemRects[vi] : RectF{x, y, 0, 0};
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    drag_.grabDX = x - cx;
    drag_.grabDY = y - cy;
    drag_.x.snap(cx);
    drag_.y.snap(cy);
    drag_.x.setCurve(0.22f, 0.75f);
    drag_.y.setCurve(0.22f, 0.75f);
    drag_.hoverPane = -1; drag_.hoverViewIdx = -1; drag_.hoverSideIdx = -1;
    lastInput_ = ptr_.touch ? LastInput::Touch : LastInput::Mouse;
}

void App::updateDragHover() {
    if (!drag_.active) return;
    float x = drag_.x.x, y = drag_.y.x;
    float px = drag_.controllerGrab ? x : ptr_.x;
    float py = drag_.controllerGrab ? y : ptr_.y;
    if (drag_.controllerGrab) {
        px = x; py = y;
    } else {
        px = ptr_.x; py = ptr_.y;
    }
    int newPane = -1, newVi = -1, newSide = -1;

    float sideW = sidebarXS_.x;
    if (splitCount_ == 1 && px < sideW && py >= lay::toolbarH) {
        for (int i = 0; i < (int)sideRows_.size(); i++) {
            if (sideRows_[i].rect.contains(px, py)) { newSide = i; break; }
        }
    } else {
        int pi = paneAt(px, py);
        if (pi >= 0) {
            newPane = pi;
            newVi = viewIdxAt(pi, px, py);
        }
    }
    if (newPane != drag_.hoverPane || newVi != drag_.hoverViewIdx || newSide != drag_.hoverSideIdx) {
        drag_.hoverPane = newPane;
        drag_.hoverViewIdx = newVi;
        drag_.hoverSideIdx = newSide;
        drag_.hoverSince = timeSec_;
    }
    (void)x; (void)y;
}

void App::cancelDrag() {
    drag_.active = false;
    drag_.items.clear();
    drag_.controllerGrab = false;
    drag_.hoverPane = drag_.hoverViewIdx = drag_.hoverSideIdx = -1;
}

void App::dropDrag() {
    if (!drag_.active || drag_.items.empty()) { cancelDrag(); return; }
    Loc srcLoc = drag_.items[0].src;
    int srcPane = drag_.sourcePane;
    std::vector<Entry> items;
    for (auto& di : drag_.items) items.push_back(di.entry);

    // sidebar targets
    if (drag_.hoverSideIdx >= 0 && drag_.hoverSideIdx < (int)sideRows_.size()) {
        const SideRow& row = sideRows_[drag_.hoverSideIdx];
        if (row.kind == SideRow::TrashRow) {
            drag_.active = false;
            bool permanent = srcLoc.src != Src::Local;
            requestDelete(srcLoc, items, permanent);
            drag_.items.clear();
            return;
        }
        if (row.kind == SideRow::Nav) {
            Loc dst = row.loc;
            if (dst.src == Src::Trash) {
                drag_.active = false;
                requestDelete(srcLoc, items, srcLoc.src != Src::Local);
                drag_.items.clear();
                return;
            }
            if (!(dst == srcLoc)) {
                enqueueTransfer(srcLoc, dst, items, true);
                if (srcPane >= 0) refreshPane(srcPane);
            }
            cancelDrag();
            return;
        }
        cancelDrag();
        return;
    }

    // pane targets
    if (drag_.hoverPane >= 0) {
        int hp = drag_.hoverPane;
        Loc dstLoc = panes_[hp].loc;
        if (drag_.hoverViewIdx >= 0) {
            const Entry* target = entryAt(hp, drag_.hoverViewIdx);
            if (target && target->dir) {
                dstLoc = childLoc(panes_[hp].loc, *target);
            }
        }
        if (dstLoc == srcLoc) { cancelDrag(); return; }
        if (dstLoc.src == Src::Trash) {
            drag_.active = false;
            requestDelete(srcLoc, items, srcLoc.src != Src::Local);
            drag_.items.clear();
            return;
        }
        enqueueTransfer(srcLoc, dstLoc, items, true);
        if (srcPane >= 0 && srcPane != hp) refreshPane(srcPane);
        refreshPane(hp);
        cancelDrag();
        return;
    }

    cancelDrag();
}

} // namespace fx
