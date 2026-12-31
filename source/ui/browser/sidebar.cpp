#include "app.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Sidebar model (rows) + drawing. Contract: navigation rows are rebuilt
// from Store state; activation routes through App navigation methods.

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

} // namespace fx
