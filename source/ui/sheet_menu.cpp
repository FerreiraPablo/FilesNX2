#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

// Menu sheet component (contract: formats/formats.h sheet dispatch in sheet_core.cpp).

void App::openMenu(float x, float y, const std::vector<MenuItem>& items) {
    sheet_.kind = SheetMenu;
    sheet_.menu = items;
    sheet_.anchorX = x; sheet_.anchorY = y;
    sheet_.focusIdx = 0;
    for (int i = 0; i < (int)items.size(); i++) if (!items[i].disabled) { sheet_.focusIdx = i; break; }
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

void App::drawMenuSheet(bool clicked, float clickX, float clickY, float slide, float alpha) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 300, rowH = 46;
    float ph = (float)sheet_.menu.size() * rowH + sp::s16;
    float x = sheet_.anchorX, y = sheet_.anchorY + slide;
    if (x + pw > W - 8) x = W - pw - 8;
    if (x < 8) x = 8;
    if (y + ph > H - 60) y = H - ph - 60;
    if (y < lay::toolbarH + 4) y = lay::toolbarH + 4;
    rend_.drawShadow(x, y, pw, ph, rad::large, theme_.shadowCol.withAlpha((uint8_t)(130 * alpha)), 20);
    rend_.drawRR(x, y, pw, ph, rad::large, theme_.material.withAlpha((uint8_t)(250 * alpha)));
    if (sheet_.menu.size() > 1) rend_.drawRROutline(x, y, pw, ph, rad::large, theme_.separator, 1);

    bool outside = clicked && !(clickX >= x && clickX < x + pw && clickY >= y && clickY < y + ph);
    if (outside) { closeSheet(); return; }

    for (int i = 0; i < (int)sheet_.menu.size(); i++) {
        auto& mi = sheet_.menu[i];
        float ry = y + sp::s8 + i * rowH;
        RectF rr{x + sp::s8, ry, pw - sp::s16, rowH - 4};
        bool focused = i == sheet_.focusIdx && !mi.disabled;
        if (focused) rend_.drawRR(rr.x, rr.y, rr.w, rr.h, rad::medium, theme_.accentSoft);
        Color ic = mi.disabled ? theme_.labelTertiary : mi.danger ? theme_.danger : theme_.labelSecondary;
        Color lc = mi.disabled ? theme_.labelTertiary : mi.danger ? theme_.danger : theme_.label;
        rend_.drawIcon(mi.icon, rr.x + 24, ry + rowH * 0.5f - 2, 20, ic);
        float fs = type::body * textFactor_;
        rend_.drawText(mi.label, rr.x + 48, ry + rowH * 0.5f - 2 - fs * 0.5f, fw::medium, fs, lc, 0, rr.w - 56);
        if (clicked && rr.contains(clickX, clickY) && !mi.disabled) {
            sheet_.focusIdx = i;
            sheetActivateFocused();
            return;
        }
    }
}

} // namespace fx
