#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Settings sheet: tabbed full-screen panel (Appearance/Browsing/Security/Connections/App).

void App::drawSettingsSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    auto& s = store_.settings;
    // Full-screen settings panel with a category sidebar. Slides in from
    // the right with the sheet animation (snapped under Reduce Motion).
    float x = slide * 4.0f;
    rend_.drawRect(x, 0, W, H, theme_.panel);
    const float sbW = 320;
    rend_.drawRect(x, 0, sbW, H, theme_.bgSecondary);
    rend_.drawRect(x + sbW - 1, 0, 1, H, theme_.separator);
    float tfs = type::title * textFactor_;
    rend_.drawText(tr("Settings"), x + sp::s32, sp::s32, fw::semibold, tfs, theme_.label);

    struct Tab { const char* label; Icon icon; const char* sub; };
    const Tab kTabs[] = { // not static: tr() must re-evaluate on language switch
        {tr("Appearance"), Icon::Eye, tr("Theme, accent, text size and motion")},
        {tr("Browsing"), Icon::Folder, tr("Hidden files, app titles and grid sizes")},
        {tr("Security"), Icon::Lock, tr("PIN protection for saved passwords")},
        {tr("Connections"), Icon::Globe, tr("Saved FTP servers")},
        {tr("App"), Icon::Gear, tr("About and quitting")},
    };
    float tabY = sp::s32 + tfs + sp::s48;
    // Sliding selection pill (Spring; snaps under Reduce Motion) + content
    // transition trigger when the active tab changes.
    {
        float activeY = tabY + sheet_.settingsTab * (60 + sp::s12);
        if (!sheet_.tabPillInit) { sheet_.tabPill.setCurve(0.35f, 0.9f); sheet_.tabPill.snap(activeY); sheet_.tabPillInit = true; }
        sheet_.tabPill.target = activeY;
        sheet_.tabPill.update(lastDt_ > 0 ? lastDt_ : 0.016f);
        rend_.drawRR(x + sp::s16, sheet_.tabPill.x, sbW - sp::s32, 60, rad::medium, theme_.selectionFill);
        if (sheet_.settingsTab != sheet_.settingsTabShown) {
            sheet_.tabAnimDir = sheet_.settingsTab > sheet_.settingsTabShown ? 1 : -1;
            sheet_.tabAnimT = 0.0f;
            sheet_.settingsTabShown = sheet_.settingsTab;
        }
    }
    for (int i = 0; i < 5; i++) {
        float rowH = 60;
        RectF rr{x + sp::s16, tabY, sbW - sp::s32, rowH};
        bool active = sheet_.settingsTab == i;
        rend_.drawIcon(kTabs[i].icon, rr.x + 24, rr.y + rowH * 0.5f, 22,
                       active ? theme_.accent : theme_.labelSecondary);
        float fs = type::body * textFactor_;
        rend_.drawText(kTabs[i].label, rr.x + 44, rr.y + rowH * 0.5f - fs * 0.5f - 1, fw::semibold, fs,
                       active ? theme_.label : theme_.labelSecondary);
        if (sheet_.focusIdx == i)
            rend_.drawRROutline(rr.x - 2, rr.y - 2, rr.w + 4, rr.h + 4, rad::medium + 2, theme_.accent, 2.5f);
        tabY += rowH + sp::s12;
        if (clicked && rr.contains(clickX, clickY)) {
            sheet_.focusIdx = i;
            sheetActivateFocused();
            return;
        }
    }
    // Content column for the active tab. Focus indices: tabs 0..4, then this
    // tab's controls starting at 5, then Done (last). New tab content slides
    // in from the direction of travel (snapped under Reduce Motion).
    float slideOff = 0;
    if (sheet_.tabAnimT < 1.0f) {
        float dt = lastDt_ > 0 ? lastDt_ : 0.016f;
        if (g_reduceMotion) sheet_.tabAnimT = 1.0f;
        else sheet_.tabAnimT = std::min(1.0f, sheet_.tabAnimT + dt / 0.28f);
        float e = 1.0f - std::pow(1.0f - sheet_.tabAnimT, 3.0f);
        slideOff = (1.0f - e) * 40.0f * (float)sheet_.tabAnimDir;
    }
    float cx0 = x + sbW + sp::s32 + slideOff;
    float cw = W - sbW - sp::s64;
    rend_.drawText(kTabs[sheet_.settingsTab].label, cx0, sp::s32, fw::semibold, tfs, theme_.label);
    float sfs = type::caption * textFactor_;
    rend_.drawText(kTabs[sheet_.settingsTab].sub, cx0, sp::s32 + tfs + 12, fw::regular, sfs, theme_.labelSecondary);
    float cy = sp::s32 + tfs + sfs + sp::s64;

    auto rowLabel = [&](const char* label, const char* sub) {
        float fs = type::body * textFactor_;
        rend_.drawText(label, cx0, cy, fw::semibold, fs, theme_.label);
        if (sub) {
            float ss = type::caption * textFactor_;
            rend_.drawText(sub, cx0, cy + fs + 6, fw::regular, ss, theme_.labelSecondary);
        }
        return cy + fs + (sub ? 24 : 16) + sp::s16;
    };
    auto focusRing = [&](const RectF& rr, int fi) {
        if (sheet_.focusIdx == fi) rend_.drawRROutline(rr.x - 3, rr.y - 3, rr.w + 6, rr.h + 6, rad::large + 3, theme_.accent, 2.5f);
    };
    auto segmented = [&](const std::vector<std::string>& opts, int current, int fi) {
        float segH = 38;
        float segW = cw / (float)opts.size();
        RectF area{cx0, cy, cw, segH};
        rend_.drawRR(area.x, area.y, area.w, area.h, rad::pill, theme_.bgTertiary.withAlpha(170));
        rend_.drawRR(area.x + current * segW + 3, area.y + 3, segW - 6, segH - 6, rad::pill, theme_.panel);
        float fs = type::label * textFactor_;
        for (int i = 0; i < (int)opts.size(); i++) {
            rend_.drawText(opts[i], area.x + segW * i + segW * 0.5f, area.y + segH * 0.5f - fs * 0.5f - 1,
                           fw::semibold, fs, i == current ? theme_.label : theme_.labelSecondary, 1);
        }
        focusRing(area, fi);
        cy += segH + sp::s20;
        if (clicked && area.contains(clickX, clickY)) {
            int oi = std::min((int)opts.size() - 1, std::max(0, (int)((clickX - area.x) / segW)));
            sheet_.focusIdx = fi;
            if (fi == 5) { s.themeMode = oi; applyTheme(); }
            else if (fi == 7) { s.textScale = oi; applyTheme(); }
            else if (fi == 9) { s.language = oi; setLanguage(oi); }
            store_.save();
            return true;
        }
        return false;
    };
    auto toggleRow = [&](const char* label, bool val, int fi, const char* sub = nullptr) {
        float rowH = sub ? 62 : 44;
        RectF rr{cx0, cy, cw, rowH};
        float fs2 = type::body * textFactor_;
        float labelY = sub ? rr.y + sp::s8 : rr.y + rowH * 0.5f - fs2 * 0.5f - 1;
        rend_.drawText(label, rr.x + sp::s8, labelY, fw::regular, fs2, theme_.label);
        if (sub) {
            float cfs2 = type::caption * textFactor_;
            rend_.drawText(sub, rr.x + sp::s8, labelY + fs2 * 1.35f + 2, fw::regular, cfs2, theme_.labelSecondary, 0, rr.w - 90);
        }
        float sw2 = 52, sh = 30;
        float sx = rr.x + rr.w - sw2 - sp::s8, sy = rr.y + (rowH - sh) * 0.5f;
        rend_.drawRR(sx, sy, sw2, sh, rad::pill, val ? theme_.success : theme_.bgTertiary);
        rend_.drawCircleFill(sx + (val ? sw2 - 15 : 15), sy + sh * 0.5f, 12, Color(255,255,255));
        focusRing(rr, fi);
        cy += rowH + sp::s12;
        if (clicked && rr.contains(clickX, clickY)) {
            sheet_.focusIdx = fi;
            sheetActivateFocused();
            return true;
        }
        return false;
    };
    auto actionRow = [&](const char* label, int fi, bool danger = false, const char* sub = nullptr) {
        float rowH = 44;
        RectF rr{cx0, cy, cw, rowH};
        float fs2 = type::body * textFactor_;
        rend_.drawText(label, rr.x + sp::s8, rr.y + rowH * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, danger ? theme_.danger : theme_.label);
        if (sub) {
            float tw = rend_.measure(fw::regular, type::caption * textFactor_, sub);
            rend_.drawText(sub, rr.x + rr.w - sp::s8 - tw, rr.y + rowH * 0.5f - type::caption * textFactor_ * 0.5f - 1,
                           fw::regular, type::caption * textFactor_, theme_.labelSecondary);
        }
        focusRing(rr, fi);
        cy += rowH + sp::s12;
        if (clicked && rr.contains(clickX, clickY)) {
            sheet_.focusIdx = fi;
            sheetActivateFocused();
            return true;
        }
        return false;
    };

    if (sheet_.settingsTab == 0) {
        cy = rowLabel(tr("Appearance"), tr("Light, dark, or follow the console theme"));
        if (segmented({tr("Auto"), tr("Light"), tr("Dark")}, s.themeMode, 5)) return;
        cy = rowLabel(tr("Accent Color"), nullptr);
        {
            float cyRow = cy;
            float d = 20;
            for (int i = 0; i < kAccentCount; i++) {
                float ccx = cx0 + sp::s32 + d + i * (d * 2 + sp::s16);
                Color ac = accentColor(i, darkNow_);
                rend_.drawCircleFill(ccx, cyRow + d, d, ac);
                if (s.accent == i) rend_.drawCircleRing(ccx, cyRow + d, d + 4, theme_.label, 2);
                if (clicked && std::hypot(clickX - ccx, clickY - (cyRow + d)) < d + 6) {
                    s.accent = i; applyTheme(); store_.save();
                    sheet_.focusIdx = 6;
                    return;
                }
            }
            RectF area{cx0, cyRow - 4, cw, 48};
            focusRing(area, 6);
            cy = cyRow + d * 2 + sp::s16;
        }
        cy = rowLabel(tr("Text Size"), nullptr);
        if (segmented({tr("Small"), tr("Medium"), tr("Large"), tr("Extra Large")}, s.textScale, 7)) return;
        if (toggleRow(tr("Reduce Motion"), s.reduceMotion, 8)) return;
        cy = rowLabel(tr("Language"), nullptr);
        if (segmented({"English", "Español", "Français", "Português"}, s.language, 9)) return;
    } else if (sheet_.settingsTab == 1) {
        if (toggleRow(tr("Show Hidden Files"), s.showHidden, 5,
                      tr("Also show files and folders whose names start with a dot."))) return;
        if (toggleRow(tr("Show App Titles (.nro)"), s.showNroTitles, 6,
                      tr("Show the app's own name instead of the .nro filename in listings."))) return;
        if (toggleRow(tr("Show File Size (Grid)"), s.showGridSize, 7,
                      tr("Show each file's size under its name in grid view."))) return;
        if (toggleRow(tr("Open Items with Double Tap on Touch"), s.openDoubleTap, 8,
                      tr("Single tap selects; double-tap opens. Turn off to open with a single tap."))) return;
        if (toggleRow(tr("Select on long press only"), s.selectLongPressOnly, 9,
                      tr("Drag anywhere to scroll. Press and hold still to select or drag items."))) return;
        if (toggleRow(tr("Delete permanently, skip Trash"), s.skipTrash, 10,
                      tr("Items bypass Trash and are erased right away. They can't be restored later."))) return;
    } else if (sheet_.settingsTab == 2) {
        if (actionRow(store_.hasPin() ? tr("Change PIN") : tr("Set PIN"), 5, false,
                      store_.hasPin() ? tr("Unlocked") : tr("Protect saved passwords"))) return;
        if (store_.hasPin()) {
            if (actionRow(tr("Remove PIN"), 6, true)) return;
            if (actionRow(tr("Lock Now"), 7)) return;
        }
    } else if (sheet_.settingsTab == 3) {
        auto& conns = s.conns;
        if (conns.empty()) {
            float fs = type::body * textFactor_;
            rend_.drawText(tr("No connections yet"), cx0, cy, fw::regular, fs, theme_.labelSecondary, 0);
            cy += fs + sp::s24;
        } else {
            if (sheet_.connSel >= (int)conns.size()) sheet_.connSel = (int)conns.size() - 1;
            if (sheet_.connSel < 0) sheet_.connSel = 0;
            if (sheet_.focusIdx >= 5 && sheet_.focusIdx < 5 + (int)conns.size())
                sheet_.connSel = sheet_.focusIdx - 5;
            // Windowed list (max 4 visible rows) so many connections cannot
            // overflow into the buttons/Done below; window follows selection.
            const int kVisible = 4;
            int nc = (int)conns.size();
            int start = std::max(0, std::min(sheet_.connSel, std::max(0, nc - kVisible)));
            if (sheet_.connSel >= start + kVisible) start = sheet_.connSel - kVisible + 1;
            int end = std::min(nc, start + kVisible);
            float fs = type::body * textFactor_;
            float sfs2 = type::caption * textFactor_;
            for (int i = start; i < end; i++) {
                float rowH = 64;
                RectF rr{cx0, cy, cw, rowH};
                if (i == sheet_.connSel)
                    rend_.drawRR(rr.x, rr.y, rr.w, rr.h, rad::medium, theme_.selectionFill);
                // Center the title/subtitle block vertically in the row.
                float blockH = fs + 6 + sfs2;
                float ty = rr.y + (rowH - blockH) * 0.5f;
                string ttl = conns[i].title.empty() ? conns[i].host : conns[i].title;
                rend_.drawText(ttl, rr.x + sp::s16, ty, fw::semibold, fs, theme_.label, 0, rr.w - sp::s32);
                string sub = conns[i].host + ":" + std::to_string(conns[i].port) +
                             (conns[i].user.empty() ? string() : " · " + conns[i].user);
                rend_.drawText(sub, rr.x + sp::s16, ty + fs + 6, fw::regular, sfs2, theme_.labelSecondary, 0, rr.w - sp::s32);
                focusRing(rr, 5 + i);
                cy += rowH + sp::s12;
                if (clicked && rr.contains(clickX, clickY)) {
                    sheet_.focusIdx = 5 + i;
                    sheet_.connSel = i;
                    return;
                }
            }
            if (end < nc) {
                rend_.drawText(trf("+%d more", nc - end), cx0, cy + 2, fw::regular, sfs2, theme_.labelSecondary, 0);
                cy += sfs2 + sp::s8;
            }
            cy += sp::s8;
        }
        int base = 5 + (int)conns.size();
        if (!conns.empty()) {
            if (actionRow(tr("Edit"), base, false, conns[sheet_.connSel].title.empty() ? nullptr : conns[sheet_.connSel].title.c_str())) return;
            if (actionRow(tr("Delete"), base + 1, true)) return;
            base += 2;
        }
        if (actionRow(tr("Add Connection"), base, false)) return;
    } else {
        // Update center: the whole flow lives on this row (no toasts).
        std::string verSub = trf("Current version %s", platform::currentAppVersion().c_str());
        std::string lbl, sub;
        switch (updateUiState_) {
            case UpdateUiState::Checking:
                lbl = tr("Checking for updates…"); sub = verSub; break;
            case UpdateUiState::Available:
                lbl = trf("Update available: %s", lastUpdate_.version.c_str()); sub = verSub; break;
            case UpdateUiState::Downloading:
                lbl = trf("Downloading update %s", lastUpdate_.version.c_str());
                sub = trf("%d%%", updatePct_);
                break;
            case UpdateUiState::Downloaded:
                lbl = trf("Update ready: %s", lastUpdate_.version.c_str());
                sub = tr("Tap to restart and install");
                break;
            case UpdateUiState::Failed:
                lbl = tr("Check for Updates");
                sub = updateFailStage_ == UpdateFailStage::Install ? string(tr("Couldn't install the update"))
                    : updateFailStage_ == UpdateFailStage::Download ? string(tr("Download failed."))
                    : string(tr("Couldn't check for updates"));
                break;
            default:
                lbl = tr("Check for Updates");
                sub = updateUpToDate_ ? string(tr("You're up to date")) : verSub;
                break;
        }
        if (actionRow(lbl.c_str(), 5, false, sub.c_str())) return;
        if (actionRow(tr("Quit Files"), 6, true, tr("Return to homebrew menu"))) return;
    }

    // close button bottom-right
    {
        float bw = 130, bh = 42;
        float bx = x + W - sp::s32 - bw, by = H - bh - sp::s32;
        RectF br{bx, by, bw, bh};
        int fi = sheetFocusableCount() - 1;
        bool focused = sheet_.focusIdx == fi;
        rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs2 = type::body * textFactor_;
        rend_.drawText(tr("Done"), bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, theme_.label, 1);
        if (clicked && br.contains(clickX, clickY)) closeSheet();
    }
}

} // namespace fx
