#include "app.h"
#include "file_icon.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace ui::browser;

// Pane content: pathbar + grid/list items.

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
    // Size line is consistent for every file (folders have none, and Trash
    // shows no sizes at all); it can be turned off in Settings > Show File
    // Size (Grid).
    if (store_.settings.showGridSize && !e->dir && p.loc.src != Src::Trash) {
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
    rend_.drawText((e->dir || p.loc.src == Src::Trash) ? std::string("—") : formatSize(e->size), sizeX, cy - cfs * 0.5f - 1, fw::regular, cfs, theme_.labelSecondary);
    float dateX = row.x + row.w - sp::s16;
    rend_.drawText(formatDate((time_t)e->mtime), dateX, cy - cfs * 0.5f - 1, fw::regular, cfs, theme_.labelSecondary, 2);
    if (isFocus) rend_.drawRROutline(row.x - 2, row.y - 2, row.w + 4, row.h + 4, rad::medium + 2, theme_.accent, 2.5f);
}

} // namespace fx
