#include "app.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace platform;

// Toolbar + per-pane header buttons: model, actions, and drawing.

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

std::vector<App::HeaderBtn> App::headerBtnsForPane(int pane) const {
    std::vector<HeaderBtn> out;
    for (auto& hb : headerBtns_) if (hb.pane == pane && hb.focusable) out.push_back(hb);
    std::stable_sort(out.begin(), out.end(),
                     [](const HeaderBtn& a, const HeaderBtn& b) { return a.rect.x < b.rect.x; });
    return out;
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

} // namespace fx
