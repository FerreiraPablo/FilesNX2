#include "app.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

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

// ---------------- sidebar model ----------------
static Icon iconForLocKind(const Loc& l) {
    (void)l;
    return Icon::Folder;
}

void App::rebuildSideRows() {
    sideRows_.clear();
    auto head = [&](const std::string& t) {
        SideRow r; r.kind = SideRow::SectionHead; r.label = t; r.icon = Icon::Folder;
        sideRows_.push_back(r);
    };
    auto row = [&](Icon ic, const std::string& label, const Loc& loc) {
        SideRow r; r.kind = SideRow::Nav; r.icon = ic; r.label = label; r.loc = loc;
        r.active = (panes_[activePane_].loc == loc);
        sideRows_.push_back(r);
    };
    bool rail = sidebarXS_.x < 140 && sidebarXS_.x > 8;

    head(tr("Favorites"));
    for (auto& enc : store_.settings.favorites) {
        Loc l; if (!locDecode(enc, l)) continue;
        std::string title;
        if (l.src == Src::Remote) { const FtpConn* c = store_.findConn(l.conn); title = c ? c->title : ""; }
        row(Icon::Star, locDisplayName(l, title), l);
        sideRows_.back().icon = iconForLocKind(l) == Icon::Folder && !enc.empty() && enc[0] == 'F' ? Icon::Globe : Icon::Star;
    }
    if (!rail) {
        head(tr("Recents"));
        int shown = 0;
        for (auto& enc : store_.settings.recents) {
            if (shown++ >= 5) break;
            Loc l; if (!locDecode(enc, l)) continue;
            std::string title;
            if (l.src == Src::Remote) { const FtpConn* c = store_.findConn(l.conn); if (!c) continue; title = c->title; }
            row(Icon::Clock, locDisplayName(l, title), l);
        }
    }
    head(tr("Locations"));
    row(Icon::Home, tr("SD Card"), effectiveHome());
    head(tr("Network"));
    for (auto& c : store_.settings.conns) {
        Loc l; l.src = Src::Remote; l.conn = c.id; l.path = c.startPath.empty() ? "/" : c.startPath;
        row(Icon::Globe, c.title.empty() ? c.host : c.title, l);
        SideRow& r = sideRows_.back();
        r.connId = c.id;
        r.status = connBusyIds_.count(c.id) ? "busy" : "";
    }
    {
        SideRow r; r.kind = SideRow::AddConn; r.icon = Icon::Plus; r.label = tr("Add Connection");
        Loc l; l.src = Src::Remote; l.path = "/";
        r.loc = l;
        sideRows_.push_back(r);
    }
    // Trash pinned row (becomes bottom area via spacer in draw when not rail)
    {
        SideRow r; r.kind = SideRow::TrashRow; r.icon = Icon::Trash; r.label = tr("Trash");
        r.loc.src = Src::Trash; r.loc.path = "";
        r.active = panes_[activePane_].loc.src == Src::Trash;
        sideRows_.push_back(r);
    }
    {
        SideRow r; r.kind = SideRow::SettingsRow; r.icon = Icon::Gear; r.label = tr("Settings");
        sideRows_.push_back(r);
    }
    // assign rects (full mode)
    float x0 = 0, w = sidebarXS_.x;
    float railW = sidebarXS_.x;
    float y = lay::toolbarH + sp::s12 - sideScroll_;
    bool isRail = railW < lay::sidebarW * 0.5f;
    for (auto& r : sideRows_) {
        if (r.kind == SideRow::SectionHead) {
            r.rect = {x0, y, w, 30};
            y += 30 + sp::s4;
        } else {
            float h = isRail ? 48 : 40;
            r.rect = {x0 + (isRail ? (w - 48) * 0.5f : sp::s12), y, isRail ? 48 : w - sp::s24, h};
            y += h + sp::s4;
            if (r.kind == SideRow::TrashRow) y += sp::s8;
        }
    }
}

void App::activateSideRow(int idx) {
    if (idx < 0 || idx >= (int)sideRows_.size()) return;
    const SideRow r = sideRows_[idx];
    if (r.kind == SideRow::AddConn) { openFtpForm(-1); return; }
    if (r.kind == SideRow::SettingsRow) {
        sheet_.kind = SheetSettings; sheet_.anim.snap(0); sheet_.anim.set(1); sheet_.focusIdx = 0; sheet_.settingsTab = 0; sheet_.settingsTabShown = 0; sheet_.tabAnimT = 1.0f; sheet_.tabPillInit = false; zone_ = Zone::Sheet;
        return;
    }
    if (r.kind == SideRow::TrashRow) {
        Loc t; t.src = Src::Trash; t.path = "";
        navigate(activePane_, t);
        zone_ = Zone::Pane;
        return;
    }
    if (r.kind != SideRow::Nav) return;
    if (r.loc.src == Src::Remote && store_.hasPin() && !store_.unlocked) {
        toast(tr("Unlock with your PIN first"));
        locked_ = true;
        return;
    }
    navigate(activePane_, r.loc);
    zone_ = Zone::Pane;
}

// ---------------- toolbar ----------------
std::vector<ToolbarBtn> App::buildToolbarButtons(float toolbarWidth) {
    (void)toolbarWidth;
    std::vector<ToolbarBtn> btns;
    float y = (lay::toolbarH - 40) * 0.5f;
    float x = rend_.designW() - sp::s12;
    auto addRight = [&](const std::string& id, Icon ic, const std::string& label, bool enabled, bool accent = false, float w = 40) {
        x -= w;
        ToolbarBtn b; b.id = id; b.icon = ic; b.label = label; b.rect = {x, y, w, 40};
        b.enabled = enabled; b.accent = accent;
        btns.push_back(b);
        x -= sp::s8;
    };
    Pane& ap = panes_[activePane_];
    addRight("settings", Icon::Gear, tr("Settings"), true);
    // jobs badge handled in draw via button rect lookup
    addRight("jobs", Icon::Download, "Transfers", true);
    bool hasSel = !ap.selected.empty();
    addRight("trash", Icon::Trash, "Delete to Trash", hasSel);
    if (ap.loc.src == Src::Trash)
        addRight("emptytrash", Icon::Trash, "Empty Trash", !ap.entries.empty());
    // Sort + Grid/List live on the pathbar (per-pane) and are redundant in the
    // toolbar in single-pane mode — but split panes are narrower and the
    // pathbar hides its right cluster there, so show the toolbar copies
    // whenever split view is on. ZL/ZR pad shortcuts always work.
    if (splitCount_ > 1) {
        addRight("sort", Icon::ChevronDown, "Sort", true, false, 92);
        addRight("view", ap.viewMode == 0 ? Icon::List : Icon::Grid, ap.viewMode == 0 ? "List" : "Grid", true, false, 84);
    }
    addRight("paste", Icon::File, "Paste", clip_.valid);
    addRight("newfolder", Icon::FolderPlus, "New Folder", ap.loc.src != Src::Trash);
    addRight("editpath", Icon::File, "Edit Path", ap.loc.src != Src::Trash);
    addRight("search", Icon::Search, "Search", true);
    addRight("back", Icon::ChevronLeft, tr("Back"), !ap.histBack.empty());
    // select button lives at far right end of left group in toolbar draw (separate)
    return btns;
}

void App::handleToolbarId(const std::string& id, int paneIdx) {
    (void)paneIdx;
    lastInput_ = lastInput_; // unchanged
    if (id == "sidebar") {
        if (splitCount_ == 1) sidebarCollapsed_ = !sidebarCollapsed_;
        return;
    }
    if (id == "split1" || id == "split2" || id == "split3") {
        int n = id.back() - '0';
        if (n == splitCount_) return;
        {
            char buf[64];
            snprintf(buf, sizeof(buf), "split -> %d (pane locs restored)", n);
            bootLog(buf);
        }
        splitCount_ = n;
        if (n == 2) divider1_ = 0.5f;
        if (n == 3) { divider1_ = 1.0f / 3.0f; divider2_ = 2.0f / 3.0f; }
        store_.settings.splitCount = n;
        rebuildSideRows();
        for (int i = 0; i < n; i++) {
            if (panes_[i].entries.empty() && !panes_[i].loading) refreshPane(i);
        }
        persistPanes();
        toast(n == 1 ? tr("Single pane") : n == 2 ? tr("Split — 2 panes") : tr("Split — 3 panes"));
        return;
    }
    if (id == "settings") {
        sheet_.kind = SheetSettings; sheet_.anim.snap(0); sheet_.anim.set(1); sheet_.focusIdx = 0; sheet_.settingsTab = 0; sheet_.settingsTabShown = 0; sheet_.tabAnimT = 1.0f; sheet_.tabPillInit = false; zone_ = Zone::Sheet;
        return;
    }
    if (id == "jobs") {
        sheet_.kind = SheetJobs; sheet_.anim.snap(0); sheet_.anim.set(1); sheet_.focusIdx = 0; zone_ = Zone::Sheet;
        return;
    }
    if (id == "newfolder") { newFolderIn(activePane_); return; }
    if (id == "paste") { pasteClipboard(activePane_); return; }
    if (id == "trash") {
        auto sel = selectedEntries(activePane_);
        if (!sel.empty()) requestDelete(panes_[activePane_].loc, sel, panes_[activePane_].loc.src == Src::Trash);
        return;
    }
    if (id == "emptytrash") { requestEmptyTrash(); return; }
    if (id == "sort") {
        Pane& p = panes_[activePane_];
        p.sortMode = (p.sortMode + 1) % 4;
        rebuildView(p); persistPanes();
        const char* names[] = {"Name", "Date Modified", "Size", "Kind"};
        toast(trf("Sort by %s", tr(names[p.sortMode])));
        return;
    }
    if (id == "view") {
        Pane& p = panes_[activePane_];
        p.viewMode = p.viewMode == 0 ? 1 : 0;
        computePaneItems(p, paneContentW(activePane_));
        persistPanes();
        return;
    }
    if (id == "select") {
        Pane& p = panes_[activePane_];
        enterSelecting(activePane_, !p.selecting);
        return;
    }
    if (id == "back") { goBack(activePane_); return; }
    if (id == "search") { handleHeaderId("search", activePane_); return; }
    if (id == "editpath") { handleHeaderId("editpath", activePane_); return; }
}

void App::handleHeaderId(const std::string& id, int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (id == "back") { goBack(paneIdx); return; }
    if (id == "fwd") { goForward(paneIdx); return; }
    if (id == "up") {
        Loc parent = parentLocOf(p.loc);
        if (!(parent == p.loc)) navigate(paneIdx, parent, true, false);
        return;
    }
    if (id == "search") {
        std::string q;
        bool ok = showSwkbd(p.search, q, "Search this folder", false, false, 128, 0);
        if (ok) { p.search = trim(q); rebuildView(p); }
        return;
    }
    if (id == "clearsearch") { p.search.clear(); rebuildView(p); return; }
    if (id == "editpath") { searchPathEdit(paneIdx); return; }
    if (id == "viewgrid") { p.viewMode = 0; computePaneItems(p, paneContentW(paneIdx)); persistPanes(); return; }
    if (id == "viewlist") { p.viewMode = 1; computePaneItems(p, paneContentW(paneIdx)); persistPanes(); return; }
    if (id == "sort") {
        p.sortMode = (p.sortMode + 1) % 4;
        rebuildView(p); persistPanes();
        const char* names[] = {"Name", "Date Modified", "Size", "Kind"};
        toast(trf("Sort by %s", tr(names[p.sortMode])));
        return;
    }
    if (id == "favorite") { toggleFavoriteHere(paneIdx); return; }
    if (id == "retry") { refreshPane(paneIdx); return; }
    if (id == "doneSelecting") { enterSelecting(paneIdx, false); return; }
}

void App::searchPathEdit(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.loc.src == Src::Trash) { toast(tr("Trash has no path to edit")); return; }
    std::string initial = p.loc.path;
    std::string out;
    bool ok = showSwkbd(initial, out, p.loc.src == Src::Remote ? "Remote Path" : "Path", false, false, 512, 1);
    if (!ok || out.empty()) return;
    out = trim(out);
    if (p.loc.src == Src::Local) {
        Entry e;
        if (localStat(out, e)) {
            Loc target;
            if (e.dir) { target = p.loc; target.path = out; navigate(paneIdx, target); }
            else {
                target = p.loc; target.path = dirNameOf(out);
                navigate(paneIdx, target);
                if (e.kind == EntryKind::Image) {
                    // open after navigate: find index
                    for (int i = 0; i < (int)p.view.size(); i++) {
                        const Entry* ve = entryAt(paneIdx, i);
                        if (ve && ve->path == out) { openViewer(paneIdx, i); break; }
                    }
                }
            }
        } else toast(tr("That path doesn't exist"));
        return;
    }
    // FTP
    if (out.empty() || out[0] != '/') out = "/" + out;
    Loc target = p.loc; target.path = out;
    navigate(paneIdx, target);
}

// ---------------- drawing helpers ----------------
Icon App::iconFor(const Entry& e) const {
    switch (e.kind) {
        case EntryKind::Folder: return Icon::Folder;
        case EntryKind::Image: return Icon::Image;
        case EntryKind::Video: return Icon::Video;
        case EntryKind::Audio: return Icon::Music;
        case EntryKind::Archive: return Icon::Archive;
        case EntryKind::Code: return Icon::Code;
        case EntryKind::App: return Icon::App;
        default: return Icon::File;
    }
}

// Header (pathbar) buttons for one pane, in visual left-to-right order.
// headerBtns_ is rebuilt every frame during drawing, so callers between
// frames navigate last frame's complete list.
std::vector<App::HeaderBtn> App::headerBtnsForPane(int pane) const {
    std::vector<HeaderBtn> out;
    for (auto& hb : headerBtns_) if (hb.pane == pane && hb.focusable) out.push_back(hb);
    std::stable_sort(out.begin(), out.end(),
                     [](const HeaderBtn& a, const HeaderBtn& b) { return a.rect.x < b.rect.x; });
    return out;
}

std::string App::promptFor(const std::string& action, const std::string& device) const {
    // returns asset base name (without .png)
    if (device == "s2") {
        if (action == "open") return "s2_button_a";
        if (action == "select") return "s2_button_y";
        if (action == "menu") return "s2_button_x";
        if (action == "back") return "s2_button_b";
        if (action == "drop") return "s2_button_a";
        if (action == "cancel") return "s2_button_b";
        if (action == "nav") return "s2_buttons_vertical";
        if (action == "rotateL") return "s2_button_l";
        if (action == "rotateR") return "s2_button_r";
        if (action == "out") return "s2_button_minus";
        if (action == "in") return "s2_button_plus";
        if (action == "sidebar") return "s2_button_minus";
        if (action == "quit") return "s2_button_plus";
    } else if (device == "touch") {
        if (action == "open") return "touch_tap";
        if (action == "select") return "touch_tap_hold";
        if (action == "menu") return "touch_hand_open";
        if (action == "back") return "touch_swipe_right";
        if (action == "drop") return "touch_hand_closed";
        if (action == "cancel") return "touch_swipe_move";
        if (action == "nav") return "touch_swipe_vertical";
        if (action == "rotateL") return "touch_rotate_left";
        if (action == "rotateR") return "touch_rotate_right";
        if (action == "out") return "touch_zoom_out";
        if (action == "in") return "touch_zoom_in";
    } else {
        if (action == "open") return "mouse_left";
        if (action == "select") return "keyboard_ctrl";
        if (action == "menu") return "mouse_right";
        if (action == "back") return "keyboard_escape";
        if (action == "drop") return "mouse_left";
        if (action == "cancel") return "keyboard_escape";
        if (action == "nav") return "keyboard_arrow_up";
        if (action == "rotateL") return "keyboard_delete";
        if (action == "rotateR") return "keyboard_enter";
        if (action == "out") return "mouse_scroll";
        if (action == "in") return "mouse_scroll";
        if (action == "quit") return "keyboard_ctrl";
    }
    return "";
}

void App::drawPromptItem(float x, float y, const std::string& device, const std::string& name,
                         const std::string& label, float& advanceX) {
    float h = 22;
    TexPtr t = rend_.promptTex(device, name);
    float w = h;
    if (t) {
        int tw, th; rend_.texSize(t, tw, th);
        if (th > 0) w = h * (float)tw / (float)th;
        // Kenney glyphs are white silhouettes: tint muted so they read on
        // both light and dark bars without going pure black. Prescaled
        // (float bilinear, cached) for smooth edges at small sizes.
        int pw = std::max(8, (int)lround(w * 1.5f));
        int ph = std::max(8, (int)lround(h * 1.5f));
        int qw = std::max(8, ((pw + 3) / 4) * 4);
        int qh = std::max(8, ((ph + 3) / 4) * 4);
        TexPtr pt = rend_.prescale(t, qw, qh);
        if (pt) rend_.drawTex(pt, x, y - h * 0.5f, qw / 1.5f, qh / 1.5f, theme_.labelSecondary);
        else rend_.drawTex(t, x, y - h * 0.5f, w, h, theme_.labelSecondary);
    }
    float lw = rend_.measure(fw::medium, type::caption * textFactor_, label);
    rend_.drawText(label, x + w + sp::s8, y - type::caption * textFactor_ * 0.5f - 1,
                   fw::medium, type::caption * textFactor_, theme_.labelSecondary);
    advanceX = x + w + sp::s8 + lw + sp::s20;
}

// ---------------- top-level draw ----------------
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

void App::drawToolbar() {
    float W = rend_.designW();
    // material bar
    rend_.drawRect(0, 0, W, lay::toolbarH, theme_.material);
    rend_.drawRect(0, lay::toolbarH - 1, W, 1, theme_.separator);

    float cy = lay::toolbarH * 0.5f;
    auto tbFocused = [&](const char* id) {
        return zone_ == Zone::Toolbar && toolbarFocus_ >= 0 && toolbarFocus_ < (int)toolbarBtns_.size() &&
               toolbarBtns_[toolbarFocus_].id == id;
    };
    auto tbHover = [&](const RectF& r) {
        return lastInput_ == LastInput::Mouse && r.contains(mouseX_, mouseY_);
    };
    // sidebar toggle
    {
        RectF r{sp::s12, cy - 20, 40, 40};
        bool dis = splitCount_ > 1;
        bool foc = !dis && tbFocused("sidebar");
        bool hov = !dis && tbHover(r);
        Color ic = dis ? theme_.labelTertiary : (foc || hov ? theme_.accent : theme_.label);
        if (!dis) rend_.drawRR(r.x, r.y, r.w, r.h, rad::medium, foc ? theme_.accentSoft : (hov ? theme_.bgTertiary : theme_.panelAlt));
        rend_.drawIcon(Icon::Sidebar, r.x + 20, cy, 22, ic);
        if (foc) rend_.drawRROutline(r.x - 2, r.y - 2, r.w + 4, r.h + 4, rad::medium + 2, theme_.accent, 2.5f);
        // register as pseudo button at front of toolbarBtns_ (handled by index -1 via rect check in draw order)
        // We store it as first button manually:
        if (toolbarBtns_.empty() || toolbarBtns_[0].id != "sidebar") {
            ToolbarBtn b; b.id = "sidebar"; b.icon = Icon::Sidebar; b.rect = r; b.enabled = !dis;
            toolbarBtns_.insert(toolbarBtns_.begin(), b);
        } else {
            toolbarBtns_[0].rect = r; toolbarBtns_[0].enabled = !dis;
        }
    }

    // split segmented
    {
        float segW = 52, segH = 34;
        float x = sp::s12 + 48;
        float y = cy - segH * 0.5f;
        rend_.drawRR(x, y, segW * 3, segH, rad::pill, theme_.bgTertiary.withAlpha(150));
        float thumbX = x + (barAnim_.x) * segW;
        rend_.drawRR(thumbX + 2, y + 2, segW - 4, segH - 4, rad::pill, theme_.panel);
        {
            static const Icon splitIcons[3] = {Icon::Split1, Icon::Split, Icon::Split3};
            for (int i = 0; i < 3; i++) {
                float cx = x + segW * i + segW * 0.5f;
                char fid[16];
                snprintf(fid, sizeof(fid), "split%d", i + 1);
                bool foc = tbFocused(fid);
                bool hov = tbHover({x + segW * i, y, segW, segH});
                Color ic = (splitCount_ == i + 1 || foc || hov) ? theme_.accent : theme_.labelSecondary;
                rend_.drawIcon(splitIcons[i], cx, cy, 26, ic);
                if (foc) rend_.drawRROutline(x + segW * i - 1, y - 1, segW + 2, segH + 2, rad::pill, theme_.accent, 2.5f);
            }
        }
        // register buttons (replace if present)
        const char* ids[3] = {"split1", "split2", "split3"};
        for (int i = 0; i < 3; i++) {
            RectF r{x + segW * i, y, segW, segH};
            bool found = false;
            for (auto& b : toolbarBtns_) if (b.id == ids[i]) { b.rect = r; found = true; break; }
            if (!found) { ToolbarBtn b; b.id = ids[i]; b.icon = Icon::Split; b.rect = r; toolbarBtns_.push_back(b); }
        }
    }

    // select toggle (active pane selecting) next to split
    {
        Pane& p = panes_[activePane_];
        float x = sp::s12 + 48 + 52 * 3 + sp::s12;
        float y = cy - 17;
        const char* lbl = p.selecting ? tr("Done") : tr("Select");
        float w = rend_.measure(fw::semibold, type::label * textFactor_, lbl) + sp::s24;
        bool isSel = p.selecting;
        bool focSel = tbFocused("select");
        bool hovSel = tbHover({x, y, w, 34});
        rend_.drawRR(x, y, w, 34, rad::pill, isSel ? theme_.accent : (focSel ? theme_.accentSoft : (hovSel ? theme_.bgTertiary : theme_.panelAlt)));
        rend_.drawText(lbl, x + w * 0.5f, y + 34 * 0.5f - type::label * textFactor_ * 0.5f - 1,
                       fw::semibold, type::label * textFactor_, isSel ? Color(255,255,255) : (focSel ? theme_.accent : theme_.label), 1);
        if (focSel) rend_.drawRROutline(x - 2, y - 2, w + 4, 38, rad::pill, theme_.accent, 2.5f);
        bool found = false;
        for (auto& b : toolbarBtns_) if (b.id == "select") { b.rect = {x, y, w, 34}; found = true; break; }
        if (!found) { ToolbarBtn b; b.id = "select"; b.icon = Icon::Check; b.rect = {x, y, w, 34}; toolbarBtns_.push_back(b); }
    }

    // right buttons
    auto btns = buildToolbarButtons(W);
    // merge: keep sidebar/split/select entries already present, replace right group
    // simplest: rebuild toolbarBtns_ entirely each frame:
    {
        std::vector<ToolbarBtn> merged;
        for (auto& b : toolbarBtns_) {
            if (b.id == "sidebar" || b.id == "split1" || b.id == "split2" || b.id == "split3" || b.id == "select")
                merged.push_back(b);
        }
        for (auto& b : btns) merged.push_back(b);
        toolbarBtns_ = merged;
        // Focus navigation must follow visual left-to-right order (the right
        // group is registered right-to-left during layout).
        std::stable_sort(toolbarBtns_.begin(), toolbarBtns_.end(),
                         [](const ToolbarBtn& a, const ToolbarBtn& b) { return a.rect.x < b.rect.x; });
    }

    int activeJobs = 0;
    for (auto& j : jobs_.snapshot()) if (!j->done) activeJobs++;

    for (auto& b : toolbarBtns_) {
        if (b.id == "sidebar" || b.id.rfind("split", 0) == 0 || b.id == "select") continue; // drawn above
        RectF r = b.rect;
        bool focused = zone_ == Zone::Toolbar && toolbarFocus_ >= 0 && toolbarFocus_ < (int)toolbarBtns_.size() && toolbarBtns_[toolbarFocus_].id == b.id;
        bool hovered = b.enabled && lastInput_ == LastInput::Mouse && r.contains(mouseX_, mouseY_);
        Color bgc = focused ? theme_.accentSoft : (hovered ? theme_.bgTertiary : theme_.panelAlt);
        if (!b.enabled) bgc = theme_.panelAlt.withAlpha(120);
        rend_.drawRR(r.x, r.y, r.w, r.h, rad::medium, bgc);
        Color ic = !b.enabled ? theme_.labelTertiary : (focused || hovered ? theme_.accent : theme_.label);
        if (b.label == "Sort" || b.label == "Grid" || b.label == "List") {
            // labelled pill buttons
            rend_.drawIcon(b.icon, r.x + 20, cy, 19, ic);
            float fs = type::label * textFactor_;
            rend_.drawText(b.label, r.x + 34, cy - fs * 0.5f - 1, fw::semibold, fs, ic);
        } else {
            rend_.drawIcon(b.icon, r.x + r.w * 0.5f, cy, 21, ic);
            if (b.id == "jobs" && activeJobs > 0) {
                float bx = r.x + r.w - 6, by2 = r.y + 6;
                rend_.drawCircleFill(bx, by2, 9, theme_.accent);
                char buf[16]; snprintf(buf, sizeof(buf), "%d", activeJobs);
                rend_.drawText(buf, bx, by2 - 6, fw::bold, 11, Color(255,255,255), 1);
            }
        }
        if (focused) rend_.drawRROutline(r.x - 2, r.y - 2, r.w + 4, r.h + 4, rad::medium + 2, theme_.accent, 2);
    }

    // app title (only when room: single pane shows it subtly at left after split? keep minimal: skip)
    (void)cy;
}

void App::drawSidebar() {
    float w = sidebarXS_.x;
    if (w < 2) return;
    bool rail = w < lay::sidebarW * 0.5f;
    rend_.drawRect(0, 0, w, rend_.designH(), theme_.material);
    rend_.drawRect(w - 1, 0, 1, rend_.designH(), theme_.separator);

    float bottomLimit = contentBottom_;
    rend_.setClip(0, lay::toolbarH, w, bottomLimit - lay::toolbarH);
    int idx = 0;
    for (auto& r : sideRows_) {
        RectF rc = r.rect;
        if (rc.y + rc.h < lay::toolbarH || rc.y > bottomLimit) { idx++; continue; }
        if (r.kind == SideRow::SectionHead) {
            if (!rail) {
                float fs = (type::caption + 1) * textFactor_;
                std::string up;
                for (char ch : r.label) up += (char)toupper((unsigned char)ch);
                rend_.drawText(up, rc.x + sp::s16, rc.y + 8, fw::semibold, fs, theme_.labelTertiary);
            }
            idx++; continue;
        }
        bool hoverDrop = drag_.active && drag_.hoverSideIdx == idx;
        bool focused = zone_ == Zone::Sidebar && sidebarFocus_ == idx;
        bool hoverMouse = lastInput_ == LastInput::Mouse && rc.contains(mouseX_, mouseY_);
        Color bgc = theme_.bgTertiary.withAlpha(0);
        if (r.active && !hoverDrop) bgc = theme_.selectionFill;
        else if (hoverMouse && !hoverDrop) bgc = focused ? theme_.accentSoft : theme_.accentSoft.withAlpha(90);
        if (hoverDrop) bgc = r.kind == SideRow::TrashRow ? theme_.danger.withAlpha(46) : theme_.accentSoft;
        if (bgc.a > 0) rend_.drawRR(rc.x, rc.y, rc.w, rc.h, rad::medium, bgc);
        if (hoverDrop) rend_.drawRROutline(rc.x, rc.y, rc.w, rc.h, rad::medium,
                                           r.kind == SideRow::TrashRow ? theme_.danger : theme_.accent, 2);
        if (focused) rend_.drawRROutline(rc.x - 2, rc.y - 2, rc.w + 4, rc.h + 4, rad::medium + 2, theme_.accent, 2);

        float icx = rail ? rc.x + rc.w * 0.5f : rc.x + 22;
        float icy = rc.y + rc.h * 0.5f;
        Color ic = r.active ? theme_.accent : theme_.labelSecondary;
        if (hoverDrop && r.kind == SideRow::TrashRow) ic = theme_.danger;
        rend_.drawIcon(r.icon, icx, icy, rail ? 24 : 20, ic);
        if (!rail) {
            float fs = type::label * textFactor_;
            Color lc = r.active ? theme_.label : theme_.label;
            rend_.drawText(r.label, rc.x + 42, icy - fs * 0.5f - 1, r.active ? fw::semibold : fw::medium, fs, lc, 0, rc.w - 76);
            if (!r.status.empty()) {
                rend_.drawCircleFill(rc.x + rc.w - 20, icy, 4.5f, r.status == "busy" ? theme_.warning : theme_.labelTertiary);
            }
        }
        idx++;
    }
    rend_.clearClip();
}

void App::drawPane(int i) {
    Pane& p = panes_[i];
    const PaneRect& pr = paneRects_[i];
    float x = pr.x, w = pr.w;
    bool isActive = (i == activePane_);

    // pane background
    rend_.drawRect(x, contentTop_, w, contentBottom_ - contentTop_, theme_.bg);

    drawPathbar(i, {x, contentTop_, w, lay::pathbarH});

    float cy0 = contentTop_ + lay::pathbarH;
    float ch = contentBottom_ - cy0;
    rend_.setClip(x, cy0, w, ch);

    float shift = p.navShift;
    rend_.setClip(x, cy0, w, ch);

    if (p.loading) {
        float cx = x + w * 0.5f, cyy = cy0 + ch * 0.5f;
        float a0 = (float)fmod(timeSec_ * 2.4, 6.28318);
        std::vector<std::pair<float,float>> pts;
        for (int k = 0; k <= 14; k++) {
            float a = a0 + k / 14.0f * 4.2f;
            pts.push_back({cx + cosf(a) * 18, cyy + sinf(a) * 18});
        }
        rend_.drawPolyline(pts, theme_.accent, 3);
        rend_.drawText(tr("Loading…"), cx, cyy + 32, fw::medium, type::body * textFactor_, theme_.labelSecondary, 1);
    } else if (!p.loadErr.empty()) {
        float cx = x + w * 0.5f, cyy = cy0 + ch * 0.42f;
        rend_.drawIcon(Icon::Info, cx, cyy - 24, 40, theme_.labelTertiary);
        // wrap message to lines
        std::string words = p.loadErr;
        float maxW = std::min(w - 80, 520.0f);
        std::vector<std::string> lines;
        std::string line;
        size_t pos = 0;
        while (pos < words.size()) {
            size_t sp2 = words.find(' ', pos);
            if (sp2 == string::npos) sp2 = words.size();
            std::string word = words.substr(pos, sp2 - pos);
            std::string trial = line.empty() ? word : line + " " + word;
            if (rend_.measure(fw::regular, type::body * textFactor_, trial) > maxW && !line.empty()) {
                lines.push_back(line); line = word;
            } else line = trial;
            pos = sp2 + 1;
            if (lines.size() > 4) break;
        }
        if (!line.empty() && lines.size() < 5) lines.push_back(line);
        float ly = cyy + 8;
        for (auto& ln : lines) {
            rend_.drawText(ln, cx, ly, fw::regular, type::body * textFactor_, theme_.label, 1);
            ly += 22;
        }
        // retry button
        float bw = 130, bh = 38;
        RectF br{cx - bw * 0.5f, ly + 12, bw, bh};
        rend_.drawRR(br.x, br.y, br.w, br.h, rad::pill, theme_.accent);
        rend_.drawText(tr("Retry"), cx, br.y + bh * 0.5f - type::label * textFactor_ * 0.5f - 1,
                       fw::semibold, type::label * textFactor_, Color(255,255,255), 1);
        headerBtns_.push_back({"retry", br, i});
    } else if (p.view.empty()) {
        float cx = x + w * 0.5f, cyy = cy0 + ch * 0.42f;
        rend_.drawIcon(Icon::Folder, cx, cyy - 20, 48, theme_.labelTertiary);
        std::string msg = !p.search.empty() ? tr("No Results") : (p.loc.src == Src::Trash ? tr("Trash is Empty") : tr("No Items"));
        rend_.drawText(msg, cx, cyy + 18, fw::semibold, type::headline * textFactor_, theme_.label, 1);
        std::string sub = !p.search.empty() ? trf("Nothing matches \"%s\"", p.search.c_str()) :
                          (p.loc.src == Src::Trash ? string(tr("Deleted items will appear here.")) : string(tr("This folder is empty.")));
        rend_.drawText(sub, cx, cyy + 46, fw::regular, type::body * textFactor_, theme_.labelSecondary, 1);
        if (!p.search.empty()) {
            float bw = 150;
            RectF br{cx - bw * 0.5f, cyy + 74, bw, 36};
            rend_.drawRR(br.x, br.y, br.w, br.h, rad::pill, theme_.panelAlt);
            rend_.drawText(tr("Clear Search"), cx, br.y + 18 - type::label * textFactor_ * 0.5f - 1,
                           fw::semibold, type::label * textFactor_, theme_.accent, 1);
            headerBtns_.push_back({"clearsearch", br, i});
        }
    } else {
        for (int vi = 0; vi < (int)p.view.size(); vi++) {
            if (vi >= (int)p.itemRects.size()) break;
            const RectF& r = p.itemRects[vi];
            if (r.y + r.h < cy0 || r.y > contentBottom_) continue;
            RectF rr2 = r;
            rr2.x += shift;
            bool focused = isActive && zone_ == Zone::Pane && p.focusIdx == vi;
            bool hoverDrop = drag_.active && drag_.hoverPane == i && drag_.hoverViewIdx == vi;
            if (p.viewMode == 0) drawGridItem(i, vi, rr2, focused, hoverDrop);
            else drawListItem(i, vi, rr2, focused, hoverDrop);
        }
    }
    rend_.clearClip();

    // rubber band overlay
    if (ptr_.rubber && ptr_.rubberPane == i) {
        float x0 = std::min(ptr_.rbX0, ptr_.rbX1), x1 = std::max(ptr_.rbX0, ptr_.rbX1);
        float y0 = std::min(ptr_.rbY0, ptr_.rbY1), y1 = std::max(ptr_.rbY0, ptr_.rbY1);
        rend_.drawRR(x0, y0, x1 - x0, y1 - y0, 8, theme_.accent.withAlpha(38));
        rend_.drawRROutline(x0, y0, x1 - x0, y1 - y0, 8, theme_.accent, 1.5f);
    }

    // scrollbar
    if (p.contentH > ch && !p.view.empty()) {
        float trackX = x + w - 10;
        float trackH = ch - 16;
        float thumbH = std::max(28.0f, trackH * ch / p.contentH);
        float maxScroll = std::max(1.0f, p.contentH - ch);
        float thumbY = cy0 + 8 + (trackH - thumbH) * (p.scroll / maxScroll);
        rend_.drawRR(trackX, cy0 + 8, 5, trackH, 2.5f, theme_.bgTertiary.withAlpha(120));
        rend_.drawRR(trackX, thumbY, 5, thumbH, 2.5f, theme_.labelTertiary.withAlpha(160));
    }

    // selection chip
    if (p.selecting && !p.selected.empty()) {
        char buf[48];
        snprintf(buf, sizeof(buf), "%d selected", (int)p.selected.size());
        float tw = rend_.measure(fw::semibold, type::label * textFactor_, buf);
        float bw2 = tw + sp::s32;
        float bx = x + w * 0.5f - bw2 * 0.5f;
        float by = contentBottom_ - 52;
        rend_.drawShadow(bx, by, bw2, 36, rad::pill, theme_.shadowCol, 10);
        rend_.drawRR(bx, by, bw2, 36, rad::pill, theme_.material);
        rend_.drawText(buf, bx + bw2 * 0.5f, by + 18 - type::label * textFactor_ * 0.5f - 1,
                       fw::semibold, type::label * textFactor_, theme_.label, 1);
        headerBtns_.push_back({"doneSelecting", {bx, by, bw2, 36}, i});
        // (tapping chip finishes selection; keep simple)
    }
}

void App::drawPathbar(int i, const RectF& r) {
    Pane& p = panes_[i];
    bool isActive = (i == activePane_);
    Color barBg = isActive ? theme_.material : theme_.bgSecondary.withAlpha(200);
    rend_.drawRect(r.x, r.y, r.w, r.h, barBg);
    rend_.drawRect(r.x, r.y + r.h - 1, r.w, 1, theme_.separator);

    float cy = r.y + r.h * 0.5f;
    float x = r.x + sp::s12;

    // Controller focus ring for header buttons (identity snapshotted in draw()).
    // Every header item is pill-shaped, so the ring is a pill too (radius is
    // clamped to half the smaller side by the renderer).
    auto hdrRing = [&](const RectF& rr, const char* id) {
        if (zone_ == Zone::Header && headerFocusPane_ == i && headerFocusId_ == id)
            rend_.drawRROutline(rr.x - 2, rr.y - 2, rr.w + 4, rr.h + 4, rad::pill, theme_.accent, 2);
    };

    auto navBtn = [&](const std::string& id, Icon ic, bool enabled) {
        float sz = 34;
        RectF br{x, cy - sz * 0.5f, sz, sz};
        bool hov = enabled && lastInput_ == LastInput::Mouse && br.contains(mouseX_, mouseY_);
        Color icc = !enabled ? theme_.labelTertiary : (hov ? theme_.accent : theme_.label);
        if (hov) rend_.drawRR(br.x - 2, br.y - 2, sz + 4, sz + 4, rad::pill, theme_.accentSoft);
        hdrRing(br, id.c_str());
        rend_.drawIcon(ic, br.x + sz * 0.5f, cy, 18, icc);
        headerBtns_.push_back({id, br, i, enabled, true});
        x += sz + sp::s4;
    };
    navBtn("back", Icon::ChevronLeft, !p.histBack.empty());
    navBtn("fwd", Icon::ChevronRight, !p.histFwd.empty());
    Loc parent = parentLocOf(p.loc);
    navBtn("up", Icon::ChevronUp, !(parent == p.loc) && p.loc.src != Src::Trash);

    // Favorite toggle for the current directory (filled = favorited).
    {
        float sz = 34;
        RectF br{x, cy - sz * 0.5f, sz, sz};
        bool favEnabled = p.loc.src != Src::Trash;
        bool fav = favEnabled && isFavorite(p.loc);
        bool hov = favEnabled && lastInput_ == LastInput::Mouse && br.contains(mouseX_, mouseY_);
        Color icc = !favEnabled ? theme_.labelTertiary : (fav || hov ? theme_.accent : theme_.labelSecondary);
        if (hov) rend_.drawRR(br.x - 2, br.y - 2, sz + 4, sz + 4, rad::pill, theme_.accentSoft);
        hdrRing(br, "favorite");
        rend_.drawIcon(fav ? Icon::Star : Icon::StarOutline, br.x + sz * 0.5f, cy, 19, icc);
        headerBtns_.push_back({"favorite", br, i, favEnabled, true});
        x += sz + sp::s4;
    }

    // field
    float fieldX = x + sp::s4;
    float segW = 78, sortW = 86, iconBtnW = 36;
    // Compact-pane tiers for the right cluster (avoid overflow off-pane).
    bool showSortEdit = r.w >= 560;
    bool showSearch = r.w >= 430;
    float rightW = segW + sp::s16;
    if (showSortEdit) rightW += sp::s8 + sortW;
    if (showSearch) rightW += sp::s8 + iconBtnW;
    if (showSortEdit) rightW += sp::s8 + iconBtnW;
    float fieldW = std::max(60.0f, r.w - (fieldX - r.x) - rightW - sp::s12);
    RectF field{fieldX, cy - 19, fieldW, 38};
    rend_.drawRR(field.x, field.y, field.w, field.h, rad::medium, theme_.bgTertiary.withAlpha(isActive ? 160 : 110));

    if (i >= (int)pathSegs_.size()) pathSegs_.assign(panes_.size(), {});
    pathSegs_[i].clear();
    if (i >= (int)pathFields_.size()) pathFields_.assign(panes_.size(), RectF{0, 0, 0, 0});
    pathFields_[i] = field;

    float fs = type::label * textFactor_;
    if (!p.search.empty()) {
        rend_.drawIcon(Icon::Search, field.x + 22, cy, 17, theme_.labelSecondary);
        std::string txt = "Search: " + p.search;
        rend_.drawText(txt, field.x + 42, cy - fs * 0.5f - 1, fw::medium, fs, theme_.label, 0, field.w - 84);
        // clear X
        RectF xr{field.x + field.w - 36, cy - 17, 34, 34};
        rend_.drawIcon(Icon::X, xr.x + 17, cy, 14, theme_.labelSecondary);
        hdrRing(xr, "clearsearch");
        headerBtns_.push_back({"clearsearch", xr, i, true, true});
    } else {
        // breadcrumb segments
        struct Seg { std::string text; Loc loc; };
        std::vector<Seg> segs;
        if (p.loc.src == Src::Trash) {
            segs.push_back({tr("Trash"), p.loc});
        } else if (p.loc.src == Src::Remote) {
            const FtpConn* c = store_.findConn(p.loc.conn);
            std::string rootName = c ? (c->title.empty() ? c->host : c->title) : std::string(tr("Network"));
            Loc root = p.loc; root.path = "/";
            segs.push_back({rootName, root});
            auto comps = pathComponents(p.loc.path);
            std::string acc;
            for (auto& comp : comps) {
                acc += "/" + comp;
                Loc l = p.loc; l.path = acc;
                segs.push_back({comp, l});
            }
        } else {
            segs.push_back({tr("SD Card"), Loc{Src::Local, -1, "sdmc:/"}});
            auto comps = pathComponents(p.loc.path);
            std::string acc = "sdmc:/";
            for (auto& comp : comps) {
                acc = joinPath(acc, comp);
                Loc l; l.src = Src::Local; l.conn = -1; l.path = acc;
                segs.push_back({comp, l});
            }
        }
        // fit: drop middle segments into ellipsis
        float avail = field.w - sp::s24;
        auto segWOf = [&](const Seg& s) {
            return rend_.measure(fw::semibold, fs, s.text) + sp::s16;
        };
        float total = 0;
        for (auto& s : segs) total += segWOf(s);
        total += (float)std::max(0, (int)segs.size() - 1) * 14;
        {
            bool ellInserted = false;
            int guard = 0;
            while (total > avail && segs.size() > 3 && guard++ < 64) {
                if (!ellInserted) {
                    Seg ell; ell.text = "…"; ell.loc = segs[0].loc;
                    segs.insert(segs.begin() + 1, ell);
                    ellInserted = true;
                }
                // remove the first real segment after the ellipsis (index 2)
                if (segs.size() > 3) segs.erase(segs.begin() + 2);
                total = 0;
                for (auto& s : segs) total += segWOf(s);
                total += (float)std::max(0, (int)segs.size() - 1) * 14;
            }
        }
        // Lay out displayed segments first so hit spans can partition the
        // gaps between them (midpoint split) at full pathbar height: finger
        // taps land on a segment instead of falling through to path editing.
        struct Disp { Seg seg; float sx; float tw; bool ell; };
        std::vector<Disp> disp;
        {
            float sx = field.x + sp::s12;
            for (size_t si = 0; si < segs.size(); si++) {
                if (sx > field.x + field.w - 24) break;
                auto& s = segs[si];
                float tw = rend_.measure(fw::semibold, fs, s.text);
                disp.push_back({s, sx, tw, s.text == "…"});
                sx += tw + sp::s16;
                if (si + 1 < segs.size()) sx += 4;
            }
        }
        for (size_t di = 0; di < disp.size(); di++) {
            auto& d = disp[di];
            bool isLast = di + 1 == disp.size();
            Color tc = isLast ? theme_.label : theme_.labelSecondary;
            float ownL = d.sx - sp::s8;
            float ownR = d.sx + d.tw + sp::s8;
            float hitL = ownL, hitR = ownR;
            if (di > 0) {
                auto& pv = disp[di - 1];
                hitL = (pv.sx + pv.tw + sp::s8 + ownL) * 0.5f;
            }
            if (!isLast) {
                auto& nx = disp[di + 1];
                hitR = (ownR + nx.sx - sp::s8) * 0.5f;
            }
            hitL = std::max(hitL, field.x);
            hitR = std::min(hitR, field.x + field.w);
            // Ellipsis gets no span: taps there (and on empty trailing field
            // space) fall through to manual path editing.
            if (!d.ell && hitR > hitL)
                pathSegs_[i].push_back({{hitL, r.y, hitR - hitL, r.h}, d.seg.loc});
            rend_.drawText(d.seg.text, d.sx, cy - fs * 0.5f - 1, fw::semibold, fs, tc, 0, field.x + field.w - d.sx - sp::s8);
            if (!isLast)
                rend_.drawText("›", d.sx + d.tw + sp::s16 - 10, cy - fs * 0.5f - 1, fw::regular, fs, theme_.labelTertiary);
        }
    }

    // right cluster: view segmented, sort, search, edit
    float rx = field.x + field.w + sp::s12;
    float segY = cy - 17;
    rend_.drawRR(rx, segY, segW, 34, rad::pill, theme_.bgTertiary.withAlpha(170));
    float thumbX = rx + (p.viewMode == 1 ? segW * 0.5f : 0);
    rend_.drawRR(thumbX + 2, segY + 2, segW * 0.5f - 4, 30, rad::pill, theme_.panel);
    hdrRing({rx, segY, segW * 0.5f, 34}, "viewgrid");
    hdrRing({rx + segW * 0.5f, segY, segW * 0.5f, 34}, "viewlist");
    rend_.drawIcon(Icon::Grid, rx + segW * 0.25f, cy, 18, p.viewMode == 0 ? theme_.accent : theme_.labelSecondary);
    rend_.drawIcon(Icon::List, rx + segW * 0.75f, cy, 18, p.viewMode == 1 ? theme_.accent : theme_.labelSecondary);
    headerBtns_.push_back({"viewgrid", {rx, segY, segW * 0.5f, 34}, i, true, true});
    headerBtns_.push_back({"viewlist", {rx + segW * 0.5f, segY, segW * 0.5f, 34}, i, true, true});
    rx += segW + sp::s8;

    const char* sortNames[] = {"Name", "Date", "Size", "Kind"};
    if (showSortEdit) {
        bool hovSort = lastInput_ == LastInput::Mouse && RectF{rx, segY, sortW, 34}.contains(mouseX_, mouseY_);
        rend_.drawRR(rx, segY, sortW, 34, rad::pill, hovSort ? theme_.accentSoft : theme_.bgTertiary.withAlpha(170));
        float sfs = type::label * textFactor_;
        // Chevron affordance: tapping cycles the sort mode.
        float tw2 = rend_.measure(fw::semibold, sfs, tr(sortNames[p.sortMode]));
        float tx2 = rx + (sortW - tw2 - 16) * 0.5f;
        rend_.drawIcon(Icon::ChevronDown, tx2 + 6, cy, 13, theme_.labelSecondary);
        rend_.drawText(tr(sortNames[p.sortMode]), tx2 + 16, cy - sfs * 0.5f - 1, fw::semibold, sfs, theme_.label);
        hdrRing({rx, segY, sortW, 34}, "sort");
        headerBtns_.push_back({"sort", {rx, segY, sortW, 34}, i, true, true});
        rx += sortW + sp::s8;
    }
    if (showSearch) {
        bool on = !p.search.empty();
        bool hovSearch = lastInput_ == LastInput::Mouse && RectF{rx, segY, iconBtnW, 34}.contains(mouseX_, mouseY_);
        rend_.drawRR(rx, segY, iconBtnW, 34, rad::pill, (on || hovSearch) ? theme_.accentSoft : theme_.bgTertiary.withAlpha(170));
        rend_.drawIcon(Icon::Search, rx + iconBtnW * 0.5f, cy, 17, on ? theme_.accent : theme_.label);
        hdrRing({rx, segY, iconBtnW, 34}, "search");
        headerBtns_.push_back({"search", {rx, segY, iconBtnW, 34}, i, true, true});
        rx += iconBtnW + sp::s8;
    }
    if (showSortEdit) {
        bool hovEdit = lastInput_ == LastInput::Mouse && RectF{rx, segY, iconBtnW, 34}.contains(mouseX_, mouseY_);
        rend_.drawRR(rx, segY, iconBtnW, 34, rad::pill, hovEdit ? theme_.accentSoft : theme_.bgTertiary.withAlpha(170));
        rend_.drawIcon(Icon::File, rx + iconBtnW * 0.5f, cy, 17, theme_.label);
        hdrRing({rx, segY, iconBtnW, 34}, "editpath");
        headerBtns_.push_back({"editpath", {rx, segY, iconBtnW, 34}, i, true, true});
        rx += iconBtnW + sp::s8;
    }
    (void)fs;
    (void)isActive;
}

// File-type icons (extracted desktop-style set, romfs/assets/fileicons).
// Only folder-like icons are tinted: converted to grayscale and multiplied
// by the app accent (luminance-preserving, cached per accent). All other
// icons keep their original colors.
static TexPtr fileIconTex(Renderer& rend, const Entry& e, const Color& accent) {
    const char* name = "document";
    switch (e.kind) {
        case EntryKind::Folder: name = "folder"; break;
        case EntryKind::Image: name = "image"; break;
        case EntryKind::Video: name = "video"; break;
        case EntryKind::Audio: name = "audio"; break;
        case EntryKind::Text: name = (extOf(e.name) == "pdf") ? "pdf" : "document"; break;
        case EntryKind::Archive: name = "zip-archive"; break;
        case EntryKind::Code: name = "code-file"; break;
        case EntryKind::App: name = "executable-app"; break; // generic executable icon (rocket)
        default: name = "document"; break;
    }
    TexPtr src = rend.loadTex(std::string("romfs:/assets/fileicons/") + name + ".png");
    if (!src || src->w <= 0 || src->h <= 0) return src;
    // The generic app icon keeps its own colors (like embedded .nro icons).
    if (std::string(name) == "executable-app") return src;
    // Only folder-like icons get the grayscale -> accent tint.
    if (std::string(name) != "folder") return src;
    static std::map<std::string, TexPtr> tintCache;
    std::string key = std::string(name) + "|" + std::to_string(colorKey(accent));
    auto it = tintCache.find(key);
    if (it != tintCache.end()) return it->second;
    std::vector<uint8_t> px = src->px;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (px[i + 3] == 0) continue;
        int lum = (299 * px[i] + 587 * px[i + 1] + 114 * px[i + 2]) / 1000;
        px[i]     = (uint8_t)((accent.r * lum) / 255);
        px[i + 1] = (uint8_t)((accent.g * lum) / 255);
        px[i + 2] = (uint8_t)((accent.b * lum) / 255);
    }
    TexPtr tinted = rend.makeTexture(src->w, src->h, px.data());
    tintCache[key] = tinted;
    return tinted;
}
static void drawFileIconFit(Renderer& rend, TexPtr t, float cx, float cy, float maxW, float maxH, float alphaMul = 1.0f) {
    if (!t || t->w <= 0 || t->h <= 0) return;
    float sc = std::min(maxW / (float)t->w, maxH / (float)t->h);
    float w = t->w * sc, h = t->h * sc;
    if (alphaMul >= 0.999f) {
        // Pre-scale once per size bucket, then blit 1:1 (memcpy fast path).
        int pw = std::max(8, (int)lround(w * 1.5f));
        int ph = std::max(8, (int)lround(h * 1.5f));
        int qw = std::max(16, ((pw + 15) / 16) * 16);
        int qh = std::max(16, ((ph + 15) / 16) * 16);
        static std::map<std::string, TexPtr> scaledCache;
        char keybuf[96];
        snprintf(keybuf, sizeof(keybuf), "%p|%dx%d", (const void*)t.get(), qw, qh);
        std::string key = keybuf;
        auto it = scaledCache.find(key);
        TexPtr scaled;
        if (it != scaledCache.end()) scaled = it->second;
        else {
            scaled = rend.scaledCopy(t, qw, qh);
            if (scaledCache.size() > 48) scaledCache.clear();
            scaledCache[key] = scaled;
        }
        if (scaled) {
            float dw = qw / 1.5f, dh = qh / 1.5f;
            rend.drawTex(scaled, cx - dw * 0.5f, cy - dh * 0.5f, dw, dh, Color(255,255,255), alphaMul);
            return;
        }
    }
    rend.drawTex(t, cx - w * 0.5f, cy - h * 0.5f, w, h, Color(255,255,255), alphaMul);
}

void App::drawGridItem(int paneIdx, int viewIdx, const RectF& cell, bool isFocus, bool isHoverDrop) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    bool selected = p.selected.count(e->path) > 0;
    bool beingDragged = false;
    if (drag_.active && drag_.sourcePane == paneIdx) {
        for (auto& di : drag_.items) if (di.entry.path == e->path) beingDragged = true;
    }
    float alpha = beingDragged ? 0.35f : 1.0f;

    if (isHoverDrop) rend_.drawRR(cell.x, cell.y, cell.w, cell.h, rad::medium, theme_.accentSoft);
    if (selected && !isHoverDrop) rend_.drawRR(cell.x, cell.y, cell.w, cell.h, rad::medium, theme_.selectionFill);
    else if (!isHoverDrop && lastInput_ == LastInput::Mouse && cell.contains(mouseX_, mouseY_))
        rend_.drawRR(cell.x, cell.y, cell.w, cell.h, rad::medium, theme_.accentSoft.withAlpha(80));

    float thumbH = cell.h - 46;
    RectF thumb{cell.x + sp::s8, cell.y + sp::s4, cell.w - sp::s16, thumbH};
    TexPtr th = ((e->kind == EntryKind::Image || (e->kind == EntryKind::App && extOf(e->name) == "nro")) && p.loc.src == Src::Local) ? thumbFor(*e, p.loc) : nullptr;
    if (th) {
        // clip with rounded corners via drawImageRR (needs bg behind = selection or bg)
        Color behind = isHoverDrop ? theme_.accentSoft : (selected ? theme_.selectionFill : theme_.bg);
        // NOTE drawImageRR punches corners with behind colour; selectionFill is translucent on white — approximation fine.
        if (e->kind == EntryKind::App && extOf(e->name) == "nro") {
            // Homebrew icons are 1:1: contain-fit centered in the slot
            // instead of stretching to fill the rectangle.
            float s = std::min(thumb.w, thumb.h);
            rend_.drawImageRR(th, thumb.x + (thumb.w - s) * 0.5f, thumb.y + (thumb.h - s) * 0.5f, s, s, rad::medium, behind);
        } else {
            rend_.drawImageRR(th, thumb.x, thumb.y, thumb.w, thumb.h, rad::medium, behind);
        }
    } else {
        rend_.drawRR(thumb.x, thumb.y, thumb.w, thumb.h, rad::medium, theme_.thumbBg.withAlpha((uint8_t)(255 * alpha)));
        TexPtr fit = fileIconTex(rend_, *e, theme_.accent);
        float fcx = thumb.x + thumb.w * 0.5f, fcy = thumb.y + thumb.h * 0.5f;
        if (fit) {
            drawFileIconFit(rend_, fit, fcx, fcy, thumb.w * 0.68f, thumb.h * 0.94f, alpha);
        } else {
            Color ic = e->dir ? theme_.accent : theme_.labelSecondary;
            rend_.drawIcon(iconFor(*e), fcx, fcy, 46, ic.withAlpha((uint8_t)(255 * alpha)));
        }
    }

    // name (2 lines, middle ellipsis)
    float fs = type::label * textFactor_;
    float nameY = cell.y + thumbH + sp::s12;
    std::string name = (store_.settings.showNroTitles && !e->displayName.empty()) ? e->displayName : e->name;
    float maxW = cell.w - sp::s8;
    std::string l1 = rend_.measure(fw::medium, fs, name) <= maxW
                         ? name
                         : rend_.ellipsizeMiddle(name, fw::medium, fs, maxW);
    rend_.drawText(l1, cell.x + cell.w * 0.5f, nameY, fw::medium, fs,
                   beingDragged ? theme_.labelTertiary : theme_.label, 1, maxW);
    // Size line is consistent for every file (folders have none); it can be
    // turned off in Settings > Show File Size (Grid).
    if (store_.settings.showGridSize && !e->dir) {
        rend_.drawText(formatSize(e->size), cell.x + cell.w * 0.5f, nameY + fs + 2, fw::regular, (type::caption) * textFactor_,
                       theme_.labelTertiary, 1);
    }

    if (selected) {
        float bx = thumb.x + 12, by = thumb.y + 12;
        rend_.drawCircleFill(bx, by, 11, theme_.accent);
        rend_.drawIcon(Icon::Check, bx, by, 15, Color(255,255,255));
    }
    if (isFocus) {
        rend_.drawRROutline(cell.x - 2, cell.y - 2, cell.w + 4, cell.h + 4, rad::medium + 2, theme_.accent, 2.5f);
    }
}

void App::drawListItem(int paneIdx, int viewIdx, const RectF& row, bool isFocus, bool isHoverDrop) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    bool selected = p.selected.count(e->path) > 0;
    if (isHoverDrop) rend_.drawRR(row.x, row.y, row.w, row.h, rad::medium, theme_.accentSoft);
    else if (selected) rend_.drawRR(row.x, row.y, row.w, row.h, rad::medium, theme_.selectionFill);
    else if (lastInput_ == LastInput::Mouse && row.contains(mouseX_, mouseY_))
        rend_.drawRR(row.x, row.y, row.w, row.h, rad::medium, theme_.accentSoft.withAlpha(90));
    else rend_.drawRR(row.x, row.y, row.w, row.h, rad::medium, theme_.panelAlt.withAlpha(120));

    float cy = row.y + row.h * 0.5f;
    float x = row.x + sp::s12;
    if (p.selecting || selected) {
        float ccx = x + 12, ccy = cy;
        if (selected) {
            rend_.drawCircleFill(ccx, ccy, 11, theme_.accent);
            rend_.drawIcon(Icon::Check, ccx, ccy, 15, Color(255,255,255));
        } else {
            rend_.drawCircleRing(ccx, ccy, 11, theme_.labelTertiary, 1.6f);
        }
        x += 36;
    }
    // icon / thumb
    TexPtr th = ((e->kind == EntryKind::Image || (e->kind == EntryKind::App && extOf(e->name) == "nro")) && p.loc.src == Src::Local) ? thumbFor(*e, p.loc) : nullptr;
    if (th) {
        rend_.drawImageRR(th, x, row.y + 8, 40, 40, 8, selected ? theme_.selectionFill : theme_.bg);
    } else {
        TexPtr fit = fileIconTex(rend_, *e, theme_.accent);
        if (fit) {
            drawFileIconFit(rend_, fit, x + 20, cy, 42, 42);
        } else {
            Color ic = e->dir ? theme_.accent : theme_.labelSecondary;
            rend_.drawIcon(iconFor(*e), x + 20, cy, 30, ic);
        }
    }
    x += 52;
    float fs = type::body * textFactor_;
    float nameW = std::max(120.0f, row.w * 0.42f);
    rend_.drawText((store_.settings.showNroTitles && !e->displayName.empty()) ? e->displayName : e->name, x, cy - fs * 0.5f - 1, fw::medium, fs, theme_.label, 0, nameW);
    float cfs = type::caption * textFactor_;
    float kindX = row.x + row.w * 0.58f;
    rend_.drawText(kindLabel(e->kind), kindX, cy - cfs * 0.5f - 1, fw::regular, cfs, theme_.labelSecondary);
    float sizeX = row.x + row.w * 0.74f;
    rend_.drawText(e->dir ? std::string("—") : formatSize(e->size), sizeX, cy - cfs * 0.5f - 1, fw::regular, cfs, theme_.labelSecondary);
    float dateX = row.x + row.w - sp::s16;
    rend_.drawText(formatDate((time_t)e->mtime), dateX, cy - cfs * 0.5f - 1, fw::regular, cfs, theme_.labelSecondary, 2);
    if (isFocus) rend_.drawRROutline(row.x - 2, row.y - 2, row.w + 4, row.h + 4, rad::medium + 2, theme_.accent, 2.5f);
}

void App::drawPromptBar() {
    float y0 = rend_.designH() - lay::promptBarH;
    rend_.drawRect(0, y0, rend_.designW(), lay::promptBarH, theme_.material);
    rend_.drawRect(0, y0, rend_.designW(), 1, theme_.separator);
    float cy = y0 + lay::promptBarH * 0.5f;

    std::string dev = lastInput_ == LastInput::Pad ? "s2" : lastInput_ == LastInput::Touch ? "touch" : "kbm";
    struct Pr { std::string act, label; };
    std::vector<Pr> prompts;
    if (drag_.active) {
        prompts = {{"drop", tr("Drop")}, {"cancel", tr("Cancel")}};
    } else if (zone_ == Zone::Sidebar) {
        prompts = {{"open", tr("Open")}, {"nav", tr("Move")}, {"back", lastInput_ == LastInput::Pad ? tr("Back") : tr("Close")}};
    } else if (zone_ == Zone::Toolbar || zone_ == Zone::Header) {
        prompts = {{"nav", tr("Move")}, {"open", tr("Activate")}, {"back", tr("Back")}};
    } else if (zone_ == Zone::Divider) {
        prompts = {{"nav", tr("Resize")}, {"back", tr("Done")}};
    } else {
        Pane& p = panes_[activePane_];
        if (p.selecting) prompts = {{"select", tr("Select")}, {"menu", tr("Actions")}, {"back", tr("Done")}};
        else prompts = {{"open", tr("Open")}, {"select", tr("Multi-select")}, {"menu", tr("Menu")}, {"back", tr("Back")}};
    }
    // Quit affordance (touch has no glyph mapping and is skipped; touch users
    // quit via Settings -> Quit Files).
    if (!drag_.active && zone_ != Zone::Divider)
        prompts.push_back({"quit", dev == "kbm" ? tr("Ctrl+Q Quit") : tr("Quit")});
    float x = sp::s16;
    float maxX = rend_.designW() - 320;
    for (auto& pr : prompts) {
        if (x > maxX) break;
        std::string asset = promptFor(pr.act, dev);
        if (asset.empty()) continue;
        float adv = 0;
        drawPromptItem(x, cy, dev, asset, pr.label, adv);
        x = adv;
    }

    // right status
    Pane& p = panes_[activePane_];
    char buf[160];
    std::string right;
    if (!p.selected.empty()) {
        snprintf(buf, sizeof(buf), tr("%d selected · "), (int)p.selected.size());
        right += buf;
    }
    snprintf(buf, sizeof(buf), tr("%d items"), (int)p.view.size());
    right += buf;
    if (p.loc.src == Src::Local) {
        long long fr = localFreeBytes(p.loc.path.empty() ? "sdmc:/" : p.loc.path);
        if (fr >= 0) { right += " · "; right += formatSize(fr); right += tr(" free"); }
    }
    {
        char fb[32];
        snprintf(fb, sizeof(fb), " \xC2\xB7 %.0f fps", (double)rend_.fps());
        right += fb;
    }
    float fs = type::caption * textFactor_;
    rend_.drawText(right, rend_.designW() - sp::s16, cy - fs * 0.5f - 1, fw::medium, fs, theme_.labelSecondary, 2);
}

void App::drawDragGhost() {
    int n = (int)drag_.items.size();
    if (n == 0) return;
    float cx = drag_.x.x, cy = drag_.y.x;
    const Entry& front = drag_.items.back().entry;

    auto drawCard = [&](int idx, float ox, float oy, float ang, float alpha) {
        float w = 150, h = 108;
        float x = cx + ox - w * 0.5f, y = cy + oy - h * 0.5f;
        rend_.drawShadow(x, y, w, h, rad::large, theme_.shadowCol.withAlpha((uint8_t)(120 * alpha)), 18);
        // rotated card: use CopyEx on a pre-rendered approach is complex; approximate with slight offsets only.
        rend_.drawRR(x, y, w, h, rad::large, theme_.panel.withAlpha((uint8_t)(248 * alpha)));
        TexPtr th = ((front.kind == EntryKind::Image || (front.kind == EntryKind::App && extOf(front.name) == "nro")) && drag_.items.back().src.src == Src::Local) ? thumbFor(front, drag_.items.back().src) : nullptr;
        const Entry& en = drag_.items[std::max(0, std::min(idx, n - 1))].entry;
        th = ((en.kind == EntryKind::Image || (en.kind == EntryKind::App && extOf(en.name) == "nro")) && drag_.items[std::max(0, std::min(idx, n - 1))].src.src == Src::Local) ? thumbFor(en, drag_.items[std::max(0, std::min(idx, n - 1))].src) : nullptr;
        if (th) {
            if (en.kind == EntryKind::App && extOf(en.name) == "nro") {
                float s = std::min(w - 20, h - 40);
                rend_.drawImageRR(th, x + 10 + (w - 20 - s) * 0.5f, y + 8 + (h - 40 - s) * 0.5f, s, s, rad::medium, theme_.panel);
            } else {
                rend_.drawImageRR(th, x + 10, y + 8, w - 20, h - 40, rad::medium, theme_.panel);
            }
        } else {
            TexPtr fit = fileIconTex(rend_, en, theme_.accent);
            if (fit) {
                drawFileIconFit(rend_, fit, x + w * 0.5f, y + (h - 24) * 0.5f, 72, 58, alpha);
            } else {
                Color ic = en.dir ? theme_.accent : theme_.labelSecondary;
                rend_.drawIcon(iconFor(en), x + w * 0.5f, y + (h - 24) * 0.5f, 44, ic.withAlpha((uint8_t)(255 * alpha)));
            }
        }
        float fs = type::caption * textFactor_;
        rend_.drawText((store_.settings.showNroTitles && !en.displayName.empty()) ? en.displayName : en.name, x + w * 0.5f, y + h - 24, fw::semibold, fs, theme_.label.withAlpha((uint8_t)(255 * alpha)), 1, w - 16);
        (void)ang;
    };
    if (n > 1) drawCard(0, -16, -12, -0.06f, 0.85f);
    if (n > 2) drawCard(1, 14, -8, 0.05f, 0.9f);
    drawCard(n - 1, 0, 0, 0, 1.0f);

    if (n > 1) {
        float bx = cx + 62, by = cy - 52;
        rend_.drawCircleFill(bx, by, 15, theme_.accent);
        char buf[16]; snprintf(buf, sizeof(buf), "%d", n);
        rend_.drawText(buf, bx, by - 7, fw::bold, 13 * textFactor_, Color(255,255,255), 1);
    }
}

void App::drawToasts() {
    float yTop = rend_.designH() - lay::promptBarH - 14;
    for (int ti = (int)toasts_.size() - 1; ti >= 0; ti--) {
        Toast& t = toasts_[ti];
        float a = std::max(0.0f, std::min(1.0f, t.anim));
        float fs = type::label * textFactor_;
        float tw = rend_.measure(fw::medium, fs, t.msg);
        float aw = 0;
        if (!t.actionLabel.empty()) aw = rend_.measure(fw::semibold, fs, t.actionLabel) + sp::s24;
        float bw = tw + aw + sp::s32;
        float bh = 40;
        float bx = rend_.designW() * 0.5f - bw * 0.5f;
        float by = yTop - bh - ( (int)toasts_.size() - 1 - ti) * (bh + 8) + (1 - a) * 12;
        yTop = by - 8;
        rend_.drawShadow(bx, by, bw, bh, rad::pill, theme_.shadowCol.withAlpha((uint8_t)(110 * a)), 12);
        rend_.drawRR(bx, by, bw, bh, rad::pill, theme_.material.withAlpha((uint8_t)(245 * a)));
        rend_.drawText(t.msg, bx + sp::s16, by + bh * 0.5f - fs * 0.5f - 1, fw::medium, fs,
                       theme_.label.withAlpha((uint8_t)(255 * a)));
        if (!t.actionLabel.empty()) {
            float ax = bx + bw - aw;
            rend_.drawText(t.actionLabel, ax + aw * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs,
                           theme_.accent.withAlpha((uint8_t)(255 * a)), 1);
            toastRects_.push_back({{ax, by, aw, bh}, t.action});
        }
    }
}

void App::drawCursor() {
    if (lastInput_ != LastInput::Mouse) return;
    if (locked_) return;
    std::string name = "pointer_a";
    if (drag_.active) name = "hand_closed";
    else if (zone_ == Zone::Divider && dividerFocus_ >= 0) {
        float dx = paneRects_[dividerFocus_].x + paneRects_[dividerFocus_].w;
        if (std::abs(mouseX_ - dx) <= 7) name = "resize_horizontal";
    }
    TexPtr t = rend_.cursorTex(name);
    if (!t) return;
    // hover states
    if (!drag_.active && name == "pointer_a") {
        int pi = paneAt(mouseX_, mouseY_);
        if (pi >= 0 && viewIdxAt(pi, mouseX_, mouseY_) >= 0) name = "hand_open";
        else if (mouseY_ < lay::toolbarH) name = "hand_point";
        t = rend_.cursorTex(name);
        if (!t) return;
    }
    float size = 30;
    int pw = std::max(8, (int)lround(size * 1.5f));
    int qw = std::max(8, ((pw + 7) / 8) * 8);
    TexPtr pt = rend_.prescale(t, qw, qw);
    if (pt) {
        float dw = qw / 1.5f;
        rend_.drawTex(pt, mouseX_ - 3, mouseY_ - 3, dw, dw, theme_.labelSecondary);
    } else {
        rend_.drawTex(t, mouseX_ - 3, mouseY_ - 3, size, size, theme_.labelSecondary);
    }
}

void App::drawLock() {
    float W = rend_.designW(), H = rend_.designH();
    rend_.drawRect(0, 0, W, H, theme_.bgSecondary);
    float cx = W * 0.5f;
    rend_.drawIcon(Icon::Lock, cx, H * 0.5f - 210, 44, theme_.accent);
    float fs = type::title * textFactor_;
    rend_.drawText(tr("Enter PIN"), cx, H * 0.5f - 160, fw::semibold, fs, theme_.label, 1);
    float sub = type::body * textFactor_;
    rend_.drawText(tr("Unlock File Explorer to access saved FTP passwords"), cx, H * 0.5f - 126,
                   fw::regular, sub, theme_.labelSecondary, 1);
    // dots
    float dy = H * 0.5f - 84;
    for (int i = 0; i < 6; i++) {
        float dx = cx + (i - 2.5f) * 26;
        bool filled = i < (int)lockPin_.size();
        rend_.drawCircleFill(dx, dy, 7, filled ? theme_.accent : theme_.labelTertiary.withAlpha(120));
    }
    if (!lockErr.empty()) {
        float efs = type::label * textFactor_;
        rend_.drawText(lockErr, cx, dy + 18, fw::medium, efs, theme_.danger, 1);
    }
    // keypad 3x4
    static const char* keys = "123456789C0D";
    float bw = 84, bh2 = 64, gap = 14;
    float totalW = bw * 3 + gap * 2;
    float x0 = cx - totalW * 0.5f;
    float y0 = dy + 48;
    if (sheetClickQueued_) {
        for (int i = 0; i < 12; i++) {
            float bx = x0 + (i % 3) * (bw + gap);
            float by = y0 + (i / 3) * (bh2 + gap);
            if (sheetClickX_ >= bx && sheetClickX_ < bx + bw && sheetClickY_ >= by && sheetClickY_ < by + bh2) {
                char kc = keys[i];
                if (kc == 'C') lockPin_.clear();
                else if (kc == 'D') {
                    if (store_.tryUnlock(lockPin_)) { locked_ = false; lockPin_.clear(); for (int i2 = 0; i2 < splitCount_; i2++) refreshPane(i2); }
                    else { lockErr = tr("Wrong PIN"); lockPin_.clear(); }
                } else if (lockPin_.size() < 8) { lockPin_ += kc; lockErr.clear(); }
                break;
            }
        }
        sheetClickQueued_ = false;
    }
    for (int i = 0; i < 12; i++) {
        float bx = x0 + (i % 3) * (bw + gap);
        float by = y0 + (i / 3) * (bh2 + gap);
        bool focused = lastInput_ == LastInput::Pad && lockFocus_ == i;
        rend_.drawRR(bx, by, bw, bh2, rad::pill, focused ? theme_.accentSoft : theme_.panel);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh2 + 4, rad::pill, theme_.accent, 2.5f);
        char kc = keys[i];
        if (kc == 'C') {
            rend_.drawText("⌫", bx + bw * 0.5f, by + bh2 * 0.5f - 11, fw::semibold, 22 * textFactor_, theme_.danger, 1);
        } else if (kc == 'D') {
            rend_.drawIcon(Icon::Check, bx + bw * 0.5f, by + bh2 * 0.5f, 24, theme_.accent);
        } else {
            char s[2] = {kc, 0};
            rend_.drawText(s, bx + bw * 0.5f, by + bh2 * 0.5f - 11, fw::semibold, 22 * textFactor_, theme_.label, 1);
        }
    }
    float hfs = type::caption * textFactor_;
    rend_.drawText(tr("PIN is stored hashed. Without it, saved passwords stay locked."), cx, y0 + 4 * (bh2 + gap) + 6,
                   fw::regular, hfs, theme_.labelTertiary, 1);
}

void App::drawJobsBadge(int, int) {}

} // namespace fx
