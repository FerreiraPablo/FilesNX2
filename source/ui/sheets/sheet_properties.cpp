#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace platform;

// Properties sheet component.

void App::openProperties(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    sheet_.kind = SheetProperties;
    sheet_.title = cur.name;
    sheet_.propLines.clear();
    sheet_.propLines.push_back({tr("Kind"), kindLabel(cur.kind)});
    if (cur.dir && p.loc.src == Src::Local) sheet_.propLines.push_back({tr("Size"), formatSize(localTotalSize(cur.path)) + tr(" (contents)")});
    else if (!cur.dir) sheet_.propLines.push_back({tr("Size"), formatSize(cur.size)});
    sheet_.propLines.push_back({tr("Modified"), formatDateTime((time_t)cur.mtime)});
    sheet_.propLines.push_back({tr("Location"), p.loc.src == Src::Remote ? cur.path : cur.path});
    if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) {
            sheet_.propLines.push_back({tr("Server"), c->host + ":" + std::to_string(c->port)});
            sheet_.propLines.push_back({tr("Connection"), c->title});
        }
    }
    if (p.loc.src == Src::Trash) {
        TrashMetaInfo meta;
        if (trashReadMeta(store_.trashDir(), cur.path, meta))
            sheet_.propLines.push_back({tr("Original"), meta.originalPath});
    }
    sheet_.focusIdx = 0;
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

void App::drawPropertiesSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 500;
    float ph = 172 + (float)sheet_.propLines.size() * 38;
    float x = W * 0.5f - pw * 0.5f, y = H * 0.5f - ph * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 22);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText(sheet_.title, x + sp::s32, y + sp::s24, fw::semibold, tfs, theme_.label, 0, pw - sp::s64);
    float ly = y + sp::s24 + tfs + sp::s20;
    for (auto& kv : sheet_.propLines) {
        float fs = type::label * textFactor_;
        rend_.drawText(kv.first, x + sp::s32, ly, fw::medium, fs, theme_.labelSecondary);
        float vs = type::body * textFactor_;
        rend_.drawText(kv.second, x + pw * 0.45f, ly - 1, fw::regular, vs, theme_.label, 0, pw * 0.5f - sp::s32);
        ly += 38;
    }
    float bw = 130, bh = 42;
    float bx = x + pw - sp::s32 - bw, by = y + ph - bh - sp::s32;
    RectF br{bx, by, bw, bh};
    bool focused = sheet_.focusIdx == 0;
    rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.accent);
    if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
    float fs2 = type::body * textFactor_;
    rend_.drawText(tr("Done"), bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2,
                   focused ? theme_.accent : Color(255,255,255), 1);
    if (clicked && br.contains(clickX, clickY)) closeSheet();
}

} // namespace fx
