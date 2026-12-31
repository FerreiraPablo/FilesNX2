#include "app.h"
#include "connection.h"
#include "ftp_client.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fx {

using namespace platform::connections;

// FTP connection form sheet: fields, toggles, test/save/delete actions.

void App::openFtpForm(int connId) {
    sheet_.kind = SheetFtpForm;
    sheet_.editConnId = connId;
    sheet_.fields.clear();
    sheet_.formErr.clear(); sheet_.formStatus.clear();
    sheet_.focusIdx = 0;
    sheet_.activeField = -1;
    FtpConn* existing = connId >= 0 ? store_.findConn(connId) : nullptr;
    auto field = [&](const char* key, const char* label, const std::string& val, bool secret = false) {
        SheetState::Field f; f.key = key; f.label = label; f.value = val; f.secret = secret;
        sheet_.fields.push_back(f);
    };
    if (existing) {
        field("title", tr("Title"), existing->title);
        field("host", tr("Host"), existing->host);
        field("port", tr("Port"), std::to_string(existing->port));
        field("user", tr("Username"), existing->user);
        field("pass", tr("Password"), store_.decryptPass(*existing), true);
        field("start", tr("Start Path"), existing->startPath);
        sheet_.fPassive = existing->passive;
        sheet_.fFtps = existing->ftps;
        sheet_.fImplicit = existing->ftpsImplicit;
        sheet_.fVerify = existing->verify;
        sheet_.title = tr("Edit Connection");
    } else {
        field("title", tr("Title"), "");
        field("host", "", "");
        sheet_.fields.back().label = tr("Host");
        field("port", tr("Port"), "21");
        field("user", tr("Username"), "");
        field("pass", tr("Password"), "", true);
        field("start", tr("Start Path"), "/");
        sheet_.fPassive = true; sheet_.fFtps = false; sheet_.fImplicit = false; sheet_.fVerify = true;
        sheet_.title = tr("Add Connection");
    }
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

static std::string formField(SheetState& s, const char* key) {
    for (auto& f : s.fields) if (f.key == key) return f.value;
    return "";
}
static void setFormField(SheetState& s, const char* key, const std::string& v) {
    for (auto& f : s.fields) if (f.key == key) f.value = v;
}

void App::submitFtpForm(bool testOnly) {
    std::string title = trim(formField(sheet_, "title"));
    std::string host = trim(formField(sheet_, "host"));
    std::string user = trim(formField(sheet_, "user"));
    std::string pass = formField(sheet_, "pass");
    std::string start = trim(formField(sheet_, "start"));
    int port = atoi(formField(sheet_, "port").c_str());
    if (!testOnly) {
        if (title.empty()) { sheet_.formErr = tr("Give this connection a title."); return; }
        if (host.empty()) { sheet_.formErr = tr("Host is required."); return; }
        if (port < 1 || port > 65535) { sheet_.formErr = tr("Port must be 1-65535."); return; }
    } else {
        if (host.empty()) { sheet_.formErr = tr("Host is required for testing."); return; }
        if (port < 1 || port > 65535) port = sheet_.fFtps ? 990 : 21;
    }
    if (start.empty()) start = "/";
    if (start[0] != '/') start = "/" + start;

    FtpConn c;
    c.id = sheet_.editConnId;
    c.title = title; c.host = host; c.user = user;
    c.port = port;
    c.passive = sheet_.fPassive; c.ftps = sheet_.fFtps;
    c.ftpsImplicit = sheet_.fFtps && sheet_.fImplicit;
    c.verify = sheet_.fVerify;
    c.startPath = start;

    if (testOnly) {
        sheet_.testing = true;
        sheet_.formStatus = tr("Connecting…");
        sheet_.formErr.clear();
        auto pend = std::make_shared<PendingList>();
        ftpTestPend_ = pend;
        FtpConn cc = c; std::string pw = pass;
        if (cc.id >= 0) {
            const FtpConn* ex = store_.findConn(cc.id);
            if (ex && pw.empty()) pw = store_.decryptPass(*ex);
        }
        if (cc.resolvedIp.empty()) cc.resolvedIp = resolveHostIp(cc.host); // main thread (see platform/connections/ftp_network.cpp)
        std::thread([pend, cc, pw]() {
            std::string err;
            bool ok = providerForConn(cc)->test(cc, pw, err);
            std::lock_guard<std::mutex> lk(pend->m);
            pend->ok = ok; pend->err = err; pend->done = true;
        }).detach();
        return;
    }

    // Save
    if (sheet_.editConnId >= 0) {
        FtpConn* ex = store_.findConn(sheet_.editConnId);
        if (!ex) { sheet_.formErr = tr("Connection no longer exists."); return; }
        std::string oldEnc = ex->passEnc;
        *ex = c;
        ex->passEnc = pass.empty() ? oldEnc : store_.encryptPass(pass);
    } else {
        c.id = store_.nextConnId();
        c.passEnc = store_.encryptPass(pass);
        store_.settings.conns.push_back(c);
    }
    store_.save();
    rebuildSideRows();
    int savedId = c.id;
    closeSheet();
    // navigate to the new connection
    Loc dest; dest.src = Src::Remote; dest.conn = savedId; dest.path = start;
    navigate(activePane_, dest);
    toast(tr("Connection saved"));
}

void App::drawFtpFormSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 620;
    float ph = H - 16;
    if (ph > 704) ph = 704;
    float x = W * 0.5f - pw * 0.5f, y = (H - ph) * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 24);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText(sheet_.title, x + sp::s32, y + sp::s16, fw::semibold, tfs, theme_.label);
    float sfs = type::caption * textFactor_;
    rend_.drawText(tr("Saved in Settings · passwords encrypted"), x + sp::s32, y + sp::s16 + tfs * 1.3f + 2,
                   fw::regular, sfs, theme_.labelSecondary);

    float cy = y + sp::s16 + tfs * 1.3f + 2 + sfs * 1.3f + sp::s12;
    auto& fields = sheet_.fields;
    for (int i = 0; i < (int)fields.size(); i++) {
        auto& f = fields[i];
        float rowH = 62;
        RectF fieldR{x + sp::s32, cy, pw - sp::s64, rowH};
        bool focused = sheet_.focusIdx == i;
        bool editing = inlineEdit_ && sheet_.activeField == i;
        rend_.drawRR(fieldR.x, fieldR.y, fieldR.w, fieldR.h, rad::medium, theme_.fieldBg);
        if (focused || editing) rend_.drawRROutline(fieldR.x, fieldR.y, fieldR.w, fieldR.h, rad::medium, theme_.accent, focused ? 2.5f : 1.5f);
        float lfs = type::label * textFactor_;
        float vfs = type::body * textFactor_;
        // Center the label+value block vertically in the field so the text
        // never touches the borders (drawText boxes are ~1.3x font size).
        float blockH = lfs * 1.3f + 5 + vfs * 1.3f;
        float padTop = std::max(4.0f, (rowH - blockH) * 0.5f);
        rend_.drawText(f.label, fieldR.x + sp::s16, fieldR.y + padTop, fw::medium, lfs, theme_.labelSecondary);
        std::string shown = f.value;
        if (f.secret && !editing) { shown.clear(); for (size_t bi = 0; bi < f.value.size(); bi++) shown += "\xE2\x80\xA2"; }
        if (shown.empty()) shown = f.key == "start" ? "/" : "—";
        float maxW = fieldR.w - sp::s32;
        float valY = fieldR.y + padTop + lfs * 1.3f + 5;
        rend_.drawText(shown, fieldR.x + sp::s16, valY, fw::regular, vfs,
                       f.value.empty() ? theme_.labelTertiary : theme_.label, 0, maxW);
        if (editing) {
            float tw = rend_.measure(fw::regular, vfs, shown);
            float cx2 = fieldR.x + sp::s16 + tw + 3;
            float blink = g_reduceMotion ? 1.0f : (fmod(timeSec_, 1.0) < 0.6 ? 1.0f : 0.0f);
            if (blink) rend_.drawRect(cx2, valY, 2, 18, theme_.accent);
        }
        if (clicked && fieldR.contains(clickX, clickY)) {
            sheet_.focusIdx = i;
            sheetActivateFocused();
            return;
        }
        cy += rowH + sp::s4;
    }

    // toggles
    struct Tog { const char* label; bool* val; };
    Tog togs[4] = {
        {tr("Passive mode (recommended)"), &sheet_.fPassive},
        {tr("FTPS (encrypted)"), &sheet_.fFtps},
        {tr("Implicit FTPS (port 990)"), &sheet_.fImplicit},
        {tr("Verify certificates"), &sheet_.fVerify},
    };
    cy += sp::s4;
    {
        float colW = (pw - sp::s64 - sp::s16) * 0.5f;
        for (int ti = 0; ti < 4; ti++) {
            float rowH = 44;
            float tx = x + sp::s32 + (ti % 2) * (colW + sp::s16);
            float ty = cy + (ti / 2) * (rowH + sp::s12);
            RectF rr{tx, ty, colW, rowH};
            int fi = (int)fields.size() + ti;
            bool focused = sheet_.focusIdx == fi;
            if (focused) rend_.drawRR(rr.x, rr.y, rr.w, rr.h, rad::medium, theme_.accentSoft);
            float fs2 = type::label * textFactor_;
            rend_.drawText(togs[ti].label, rr.x + sp::s8, rr.y + rowH * 0.5f - fs2 * 0.5f - 1, fw::regular, fs2, theme_.label, 0, rr.w - 76);
            // switch
            float sw2 = 52, sh = 30;
            float sx = rr.x + rr.w - sw2 - sp::s8, sy = rr.y + (rowH - sh) * 0.5f;
            bool on = *togs[ti].val;
            rend_.drawRR(sx, sy, sw2, sh, rad::pill, on ? theme_.success : theme_.bgTertiary);
            rend_.drawCircleFill(sx + (on ? sw2 - 15 : 15), sy + sh * 0.5f, 12, Color(255,255,255));
            if (clicked && rr.contains(clickX, clickY)) {
                sheet_.focusIdx = fi;
                sheetActivateFocused();
                return;
            }
        }
        cy += 2 * (44 + sp::s12);
    }

    // Status slot: fixed height so the buttons below never jump/overlap.
    {
        float fs2 = type::label * textFactor_;
        if (!sheet_.formErr.empty())
            rend_.drawText(sheet_.formErr, x + sp::s32, cy, fw::medium, fs2, theme_.danger, 0, pw - sp::s64);
        else if (!sheet_.formStatus.empty())
            rend_.drawText(sheet_.formStatus, x + sp::s32, cy, fw::medium, fs2, theme_.success, 0, pw - sp::s64);
        cy += 20;
    }

    // buttons row (in flow, below the status slot)
    float bh = 46;
    float by = cy + sp::s12;
    int base = (int)fields.size() + 4;
    struct Btn { const char* label; int idx; bool primary; bool danger; };
    std::vector<Btn> btns;
    btns.push_back(Btn{tr("Test"), 0, false, false});
    btns.push_back(Btn{tr("Cancel"), 1, false, false});
    if (sheet_.editConnId >= 0) btns.push_back(Btn{tr("Delete"), 2, false, true});
    btns.push_back(Btn{tr("Save"), sheet_.editConnId >= 0 ? 3 : 2, true, false});
    float totalW = 0;
    for (auto& b : btns) totalW += rend_.measure(fw::semibold, type::body * textFactor_, b.label) + sp::s40 + sp::s12;
    float bx = x + pw - sp::s32 - totalW;
    for (auto& b : btns) {
        float bw = rend_.measure(fw::semibold, type::body * textFactor_, b.label) + sp::s40;
        RectF br{bx, by, bw, bh};
        int fi = base + b.idx;
        bool focused = sheet_.focusIdx == fi;
        Color bgc = b.primary ? theme_.accent : b.danger ? theme_.danger.withAlpha(30) : theme_.panelAlt;
        rend_.drawRR(bx, by, bw, bh, rad::pill, bgc);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs2 = type::body * textFactor_;
        Color tc = b.primary ? Color(255,255,255) : b.danger ? theme_.danger : theme_.label;
        rend_.drawText(b.label, bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, tc, 1);
        if (clicked && br.contains(clickX, clickY)) {
            sheet_.focusIdx = fi;
            sheetActivateFocused();
            return;
        }
        bx += bw + sp::s12;
    }
    (void)cy;
}

} // namespace fx
