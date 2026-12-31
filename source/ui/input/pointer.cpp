#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

using namespace platform;

// Touch/mouse pointer handling: tap, double-tap, rubber-band, wheel.

void App::pointerDown(float x, float y, bool touch, int id, int button) {
    lastInput_ = touch ? LastInput::Touch : LastInput::Mouse;
    // locked overlay: digits handled by drawLock hit areas computed there; store click
    if (locked_) {
        sheetClickX_ = x; sheetClickY_ = y; sheetClickQueued_ = true;
        return;
    }
    if (sheet_.kind != SheetNone) {
        sheetClickX_ = x; sheetClickY_ = y; sheetClickQueued_ = true;
        zone_ = Zone::Sheet;
        return;
    }
    if (player_.open) {
        if (player_.closing) return;
        if (!touch) {
            ptr_.down = true; ptr_.touch = false; ptr_.id = id;
            ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
            playerPointer(0, x, y);
        }
        return;
    }
    if (viewer_.open) {
        if (viewer_.closing) return;
        if (!touch) {
            ptr_.down = true; ptr_.touch = false; ptr_.id = id;
            ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
            viewerPointer(0, x, y);
        }
        return;
    }
    if (text_.open) {
        if (text_.closing) return;
        if (text_.backRect.contains(x, y)) { closeTextViewer(); return; }
        if (text_.fontMinusRect.contains(x, y)) { if (text_.fontIdx > 0) { text_.fontIdx--; rewrapText(); } return; }
        if (text_.fontPlusRect.contains(x, y)) { if (text_.fontIdx < 3) { text_.fontIdx++; rewrapText(); } return; }
        ptr_.down = true; ptr_.touch = touch; ptr_.id = id;
        ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y; ptr_.t0 = timeSec_;
        text_.dragging = true;
        return;
    }
    if (json_.open) {
        if (json_.closing) return;
        if (json_.backRect.contains(x, y)) { requestCloseJson(); return; }
        if (json_.saveRect.contains(x, y)) { if (json_.dirty) jsonSave(); return; }
        ptr_.down = true; ptr_.touch = touch; ptr_.id = id;
        ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y; ptr_.t0 = timeSec_;
        json_.dragging = true;
        json_.dragStartY = y;
        json_.dragStartScroll = json_.scrollT;
        json_.dragMoved = false;
        return;
    }
    if (drag_.active) return; // second pointer ignored during drag

    // toast action buttons
    for (auto& tr : toastRects_) {
        if (tr.first.contains(x, y)) {
            if (tr.second == 9201) {
                bool any = false;
                // entry.path for a trashed local item is unknown until job runs; restore by sidecar scan:
                // find trash items whose original is a deleted path (one listing + one sidecar pass).
                vector<Entry> bin; string e2;
                if (trashList(store_.trashDir(), bin, e2)) {
                    std::set<string> want;
                    for (auto& it : lastDeletedItems_) want.insert(it.path);
                    for (auto& b : bin) {
                        TrashMetaInfo meta;
                        if (!trashReadMeta(store_.trashDir(), b.path, meta)) continue;
                        if (!want.count(meta.originalPath)) continue;
                        string err;
                        if (trashRestore(store_.trashDir(), b.path, err)) any = true;
                    }
                }
                toast(any ? fx::tr("Restored") : fx::tr("Undo is no longer available"));
                refreshPane(activePane_);
            } else if (tr.second == 9202) {
                openConfirm(fx::tr("Update Available"),
                            fx::trf("Version %s is available. Download now?", lastUpdate_.version.c_str()),
                            fx::tr("Download"), false, 9203, Loc{}, {}, activePane_);
            } else if (tr.second == 9204) {
                openConfirm(fx::tr("Update Ready"), fx::tr("Restart Files to install the downloaded update?"),
                            fx::tr("Restart"), false, 9205, Loc{}, {}, activePane_);
            }
            return;
        }
    }

    float sideW = sidebarXS_.x;
    bool inSidebar = splitCount_ == 1 && x < sideW;
    float toolbarBottom = lay::toolbarH;

    // toolbar
    if (y < toolbarBottom) {
        zone_ = Zone::Toolbar;
        for (int i = 0; i < (int)toolbarBtns_.size(); i++) {
            if (toolbarBtns_[i].rect.contains(x, y)) {
                toolbarFocus_ = i;
                if (toolbarBtns_[i].enabled) handleToolbarId(toolbarBtns_[i].id, activePane_);
                return;
            }
        }
        return;
    }

    // sidebar
    if (inSidebar && y >= toolbarBottom) {
        zone_ = Zone::Sidebar;
        for (int i = 0; i < (int)sideRows_.size(); i++) {
            if (sideRows_[i].rect.contains(x, y)) {
                sidebarFocus_ = i;
                if (button == 3) { // right click on ftp row -> menu
                    if (sideRows_[i].connId >= 0) {
                        sheet_.payloadLoc.src = Src::Remote;
                        sheet_.payloadLoc.conn = sideRows_[i].connId;
                        sheet_.payloadLoc.path = "/";
                        openMenu(x, y, {
                            {"Edit Connection…", Icon::Gear, ActEditConnection, false, false},
                            {"Delete Connection", Icon::Trash, ActDeleteConnection, true, false},
                        });
                    }
                } else if (button == 1) {
                    activateSideRow(i);
                }
                return;
            }
        }
        return;
    }

    // divider hit?
    if (splitCount_ > 1) {
        for (int di = 0; di < splitCount_ - 1; di++) {
            float dx = paneRects_[di].x + paneRects_[di].w;
            float hitTol = touch ? 20.0f : 12.0f;
            if (std::abs(x - dx) <= hitTol && y >= contentTop_ && y <= contentBottom_) {
                zone_ = Zone::Divider;
                dividerFocus_ = di;
                dividerDragIdx_ = di;
                dividerDown_ = true;
                dividerStartX_ = x;
                dividerStartRatio_ = di == 0 ? divider1_ : divider2_;
                ptr_.down = true; ptr_.id = id; ptr_.touch = touch;
                ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
                return;
            }
        }
    }

    // pathbar / header buttons of a pane
    if (y >= contentTop_ && y < contentTop_ + lay::pathbarH) {
        int pi = paneAt(x, y);
        if (pi >= 0) {
            activePane_ = pi;
            zone_ = Zone::Pane;
            // header buttons first
            for (auto& hb : headerBtns_) {
                if (hb.pane == pi && hb.rect.contains(x, y)) {
                    handleHeaderId(hb.id, pi);
                    return;
                }
            }
            // path segments (indices stored per pane)
            if (pi < (int)pathSegs_.size()) {
                auto& segs = pathSegs_[pi];
                for (auto& sg : segs) {
                    if (sg.first.contains(x, y)) {
                        navigate(pi, sg.second);
                        return;
                    }
                }
            }
            // Only an empty part of the URL field opens manual editing.
            // Taps on the bar outside the field (or on a segment, handled
            // above) must not summon the keyboard.
            if (pi < (int)pathFields_.size() && pathFields_[pi].contains(x, y)) {
                Pane& p = panes_[pi];
                if (!p.search.empty()) handleHeaderId("search", pi);
                else searchPathEdit(pi);
            }
            return;
        }
    }

    // floating header buttons (retry / clear-search / selection chip)
    for (auto& hb : headerBtns_) {
        if (hb.rect.contains(x, y)) {
            handleHeaderId(hb.id, hb.pane >= 0 ? hb.pane : activePane_);
            return;
        }
    }

    // pane content
    int pi = paneAt(x, y);
    if (pi < 0) return;
    activePane_ = pi;
    zone_ = Zone::Pane;
    Pane& p = panes_[pi];
    int vi = viewIdxAt(pi, x, y);
    // Touch: only the thumbnail/icon zone counts as an item hit for drags;
    // starting a drag on labels/padding/gaps scrolls (or rubber-bands after
    // long-press) even in dense folders. A tap (no drag) anywhere on the
    // cell still activates it (recorded in tapViewIdx).
    ptr_.tapViewIdx = -1;
    if (touch && store_.settings.selectLongPressOnly && vi >= 0) {
        // Dragging anywhere (icons included) scrolls; selection/file-drag
        // starts only from a stationary long-press (promoted in app.cpp).
        ptr_.tapViewIdx = vi;
        vi = -1;
    } else if (touch && vi >= 0 && viewIdxAtThumb(pi, x, y) < 0) {
        const Entry* under = entryAt(pi, vi);
        bool underSelected = under && p.selected.count(under->path) > 0;
        if (!underSelected) {
            // Drag from label/padding scrolls; a tap there still activates
            // the cell (tapViewIdx). Dragging a *selected* item from anywhere
            // on its cell picks up the whole selection group.
            ptr_.tapViewIdx = vi;
            vi = -1;
        }
    }

    ptr_.down = true;
    ptr_.id = id;
    ptr_.touch = touch;
    ptr_.x = ptr_.sx = ptr_.lx = x;
    ptr_.y = ptr_.sy = ptr_.ly = y;
    ptr_.t0 = timeSec_;
    ptr_.longPressed = false;
    ptr_.moved = false;
    ptr_.maxMove = 0;
    ptr_.candidateDrag = false;
    ptr_.rubber = false;
    ptr_.rubberCandidate = false;
    ptr_.downPane = pi;
    ptr_.downViewIdx = vi;
    ptr_.downButton = button;
    ptr_.ctrlHeld = (SDL_GetModState() & KMOD_CTRL) != 0;
    ptr_.shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;

    if (button == 3) { // right click
        openContextMenu(pi, vi, x, y);
        ptr_.down = false;
        return;
    }

    if (vi >= 0) {
        p.focusIdx = vi;
        const Entry* e = entryAt(pi, vi);
        if (!e) return;
        if (ptr_.ctrlHeld) {
            if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path);
            enterSelecting(pi, !p.selected.empty()); // unselecting the last item exits selecting mode
            ptr_.candidateDrag = true;
        } else if (ptr_.shiftHeld && !p.selected.empty()) {
            // range from nearest selected index to vi
            int anchor = vi;
            for (int i = 0; i < (int)p.view.size(); i++) {
                const Entry* ae = entryAt(pi, i);
                if (ae && p.selected.count(ae->path) && std::abs(i - vi) < std::abs(anchor - vi)) anchor = i;
            }
            int lo = std::min(anchor, vi), hi = std::max(anchor, vi);
            for (int i = lo; i <= hi; i++) {
                const Entry* re = entryAt(pi, i);
                if (re) p.selected.insert(re->path);
            }
            ptr_.candidateDrag = true;
        } else if (p.selecting) {
            // Do NOT toggle on press: a press that turns into a drag must
            // keep the whole selection group. Toggle happens on tap-release.
            ptr_.candidateDrag = true;
        } else {
            // normal: mouse selects, touch waits for tap/drag/long-press
            if (!touch) {
                bool wasSel = p.selected.count(e->path) > 0 && p.selected.size() == 1;
                if (!wasSel) { p.selected.clear(); p.selected.insert(e->path); }
            }
            ptr_.candidateDrag = true;
        }
        // double-click / double-tap open (mouse): check timing
        if (!touch && button == 1) {
            if (ptr_.lastClickPane == pi && ptr_.lastClickIdx == vi &&
                timeSec_ - ptr_.lastClickT < 0.4) {
                ptr_.lastClickT = 0;
                openEntry(pi, vi);
                ptr_.down = false;
            } else {
                ptr_.lastClickPane = pi; ptr_.lastClickIdx = vi; ptr_.lastClickT = timeSec_;
            }
        }
    } else {
        // empty space: rubber-band candidate. Touch: plain drag scrolls the
        // view; rubber band only after long-press (see pointerMove).
        ptr_.rubberCandidate = true;
        ptr_.rubberPane = pi;
        ptr_.rbX0 = x; ptr_.rbY0 = y; ptr_.rbX1 = x; ptr_.rbY1 = y;
        ptr_.rbBase = p.selected;
        ptr_.scrollStart = p.scrollTarget;
    }
}

void App::pointerMove(float x, float y) {
    if (!ptr_.down) return;
    if (player_.open && !ptr_.touch) {
        playerPointer(1, x, y);
        ptr_.x = x; ptr_.y = y;
        return;
    }
    if (viewer_.open && !ptr_.touch) {
        viewerPointer(1, x, y);
        ptr_.x = x; ptr_.y = y;
        return;
    }
    if (text_.open && ptr_.down) {
        textScrollBy(-(y - ptr_.y));
        ptr_.y = y;
        return;
    }
    if (json_.open && ptr_.down) {
        if (std::abs(y - json_.dragStartY) > 10) json_.dragMoved = true;
        float ns = json_.dragStartScroll - (y - json_.dragStartY);
        json_.scrollT = std::max(0.0f, std::min(jsonMaxScroll(), ns));
        ptr_.y = y;
        return;
    }
    float dx = x - ptr_.sx, dy = y - ptr_.sy;
    float d2 = dx * dx + dy * dy;
    if (d2 > 10 * 10) ptr_.moved = true;
    float disp = sqrtf(d2);
    if (disp > ptr_.maxMove) ptr_.maxMove = disp;
    ptr_.x = x; ptr_.y = y;

    // divider drag
    if (dividerDown_ && dividerDragIdx_ >= 0) {
        float areaX = paneRects_[0].x;
        float areaW = paneRects_[splitCount_ - 1].x + paneRects_[splitCount_ - 1].w - areaX;
        if (areaW > 0) {
            float ratio = (x - areaX) / areaW;
            // convert global ratio to per-divider stored ratio approximately:
            // divider1 is fraction of total split width for 2 panes; for 3 panes both are fractions of total.
            ratio = std::max(0.12f, std::min(0.88f, ratio));
            if (dividerDragIdx_ == 0) divider1_ = ratio;
            else divider2_ = ratio;
        }
        return;
    }

    // rubber band (touch: only after long-press; plain touch-drag scrolls)
    if (ptr_.rubberCandidate && ptr_.downPane >= 0) {
        int rpi = ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane;
        if (ptr_.touch && !ptr_.longPressed) {
            Pane& rp = panes_[rpi];
            float viewportH = (contentBottom_ - contentTop_) - lay::pathbarH;
            float maxS = std::max(0.0f, rp.contentH - viewportH);
            rp.scrollTarget = rubberizeScroll(ptr_.scrollStart - (y - ptr_.sy), maxS);
            rp.lastScrollInput = timeSec_;
            return;
        }
        if (!ptr_.rubber && d2 > 8 * 8) {
            ptr_.rubber = true;
            enterSelecting(ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane, true);
        }
        if (ptr_.rubber) {
            ptr_.rbX1 = x; ptr_.rbY1 = y;
            int pi = ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane;
            Pane& p = panes_[pi];
            float rx0 = std::min(ptr_.rbX0, ptr_.rbX1), rx1 = std::max(ptr_.rbX0, ptr_.rbX1);
            float ry0 = std::min(ptr_.rbY0, ptr_.rbY1), ry1 = std::max(ptr_.rbY0, ptr_.rbY1);
            p.selected = ptr_.rbBase;
            for (int i = 0; i < (int)p.itemRects.size(); i++) {
                const RectF& r = p.itemRects[i];
                if (r.x < rx1 && r.x + r.w > rx0 && r.y < ry1 && r.y + r.h > ry0) {
                    const Entry* e = entryAt(pi, i);
                    if (e) p.selected.insert(e->path);
                }
            }
        }
        return;
    }

    // item drag start
    if (ptr_.candidateDrag && !drag_.active && d2 > 14 * 14 && ptr_.downViewIdx >= 0) {
        startDragIfNeeded(x, y);
    }
    if (drag_.active) {
        drag_.x.target = x - drag_.grabDX;
        drag_.y.target = y - drag_.grabDY;
    }
}

void App::pointerUp(float x, float y, bool touch, int id, int button) {
    if (player_.open) { if (!touch) { playerPointer(2, x, y); ptr_.down = false; } return; }
    if (viewer_.open) { if (!touch) { viewerPointer(2, x, y); ptr_.down = false; } return; }
    if (text_.open) { ptr_.down = false; text_.dragging = false; return; }
    if (json_.open) {
        bool wasDown = ptr_.down;
        ptr_.down = false;
        json_.dragging = false;
        if (wasDown && !json_.dragMoved && sheet_.kind == SheetNone) {
            float firstRowY = 56.0f + 12.0f - json_.scroll;
            int idx = (int)floorf((y - firstRowY) / 40.0f);
            jsonActivateRow(idx);
        }
        return;
    }
    if (locked_ || sheet_.kind != SheetNone) return;
    if (!ptr_.down) return;
    if (touch && ptr_.id != id) return;

    bool wasDivider = dividerDown_;
    dividerDown_ = false;
    dividerDragIdx_ = -1;
    if (wasDivider) {
        persistPanes();
        ptr_.down = false;
        return;
    }

    if (drag_.active) {
        dropDrag();
        ptr_.down = false;
        return;
    }

    // Tap on empty area (no rubber-band drag) clears the pane selection.
    if (ptr_.downPane >= 0 && ptr_.downViewIdx < 0 && ptr_.tapViewIdx < 0 && ptr_.rubberCandidate && !ptr_.rubber && !ptr_.moved) {
        Pane& p = panes_[ptr_.downPane];
        if (!p.selected.empty() || p.selecting) {
            p.selected.clear();
            enterSelecting(ptr_.downPane, false);
        }
        ptr_.lastClickT = 0; // empty tap also resets any pending double-tap
        ptr_.down = false;
        ptr_.rubberCandidate = false;
        ptr_.downPane = -1;
        return;
    }

    // Mouse tap in selecting mode toggles the item (press alone must not,
    // or dragging a selected group would deselect the grabbed item first).
    if (!touch && ptr_.downPane >= 0 && ptr_.downViewIdx >= 0 && !ptr_.moved && !drag_.active) {
        Pane& p = panes_[ptr_.downPane];
        if (p.selecting && !ptr_.ctrlHeld && !ptr_.shiftHeld) {
            const Entry* e = entryAt(ptr_.downPane, ptr_.downViewIdx);
            if (e) {
                if (p.selected.count(e->path)) p.selected.erase(e->path);
                else p.selected.insert(e->path);
                if (p.selected.empty()) enterSelecting(ptr_.downPane, false);
            }
        }
    }

    // Tap (touch): opens directly, or — with the double-tap setting (the
    // default, mirroring mouse click-to-select / double-click-to-open) —
    // first tap selects/focuses, second tap within 0.4s on the same item
    // opens it. In selecting mode a tap toggles selection as before.
    int tapIdx = ptr_.downViewIdx >= 0 ? ptr_.downViewIdx : ptr_.tapViewIdx;
    if (touch && ptr_.downPane >= 0 && tapIdx >= 0 && !ptr_.moved && !ptr_.rubber && !ptr_.longPressed) {
        int pi = ptr_.downPane, vi = tapIdx;
        double dt = timeSec_ - ptr_.t0;
        Pane& p = panes_[pi];
        if (dt < 0.35) {
            if (p.selecting) {
                const Entry* e = entryAt(pi, vi);
                if (e) { if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path); }
                if (p.selected.empty()) enterSelecting(pi, false);
            } else if (store_.settings.openDoubleTap) {
                bool dbl = ptr_.lastClickPane == pi && ptr_.lastClickIdx == vi &&
                           timeSec_ - ptr_.lastClickT < 0.5;
                if (dbl) {
                    ptr_.lastClickT = 0;
                    openEntry(pi, vi);
                } else {
                    ptr_.lastClickPane = pi; ptr_.lastClickIdx = vi; ptr_.lastClickT = timeSec_;
                    const Entry* e = entryAt(pi, vi);
                    p.focusIdx = vi;
                    if (e && !e->path.empty()) { p.selected.clear(); p.selected.insert(e->path); }
                }
            } else {
                openEntry(pi, vi);
            }
        }
    }

    ptr_.down = false;
    ptr_.candidateDrag = false;
    ptr_.rubber = false;
    ptr_.rubberCandidate = false;
    ptr_.downPane = -1;
    ptr_.downViewIdx = -1;
}

void App::pointerWheel(float dy) {
    if (player_.open) { audioSeek(audioPosition() + (dy > 0 ? 10.0 : -10.0)); return; }
    if (sheet_.kind == SheetNone && text_.open) { textScrollBy(-dy * 90.0f); return; }
    if (sheet_.kind == SheetNone && json_.open) { jsonScrollBy(-dy * 90.0f); return; }
    if (sheet_.kind != SheetNone || viewer_.open || locked_) {
        if (viewer_.open) viewer_.zoomT = std::max(0.05f, std::min(12.0f, viewer_.zoomT * (dy > 0 ? 1.15f : 0.87f)));
        return;
    }
    float x = mouseX_, y = mouseY_;
    if (splitCount_ == 1 && x < sidebarXS_.x) {
        sideScrollT_ -= dy * 48;
        sideScrollT_ = std::max(0.0f, sideScrollT_);
        return;
    }
    int pi = paneAt(x, y);
    if (pi < 0) pi = activePane_;
    Pane& p = panes_[pi];
    float step = dy * 90.0f;
    float maxScroll = std::max(0.0f, p.contentH - (contentBottom_ - contentTop_ - lay::pathbarH));
    p.scrollTarget = rubberizeScroll(p.scrollTarget - step, maxScroll);
    p.lastScrollInput = timeSec_;
}

} // namespace fx
