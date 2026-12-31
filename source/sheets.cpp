#include "app.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef __SWITCH__
extern "C" u32 __nx_applet_exit_mode; // defined in main.cpp; 0 = return via hbloader
#endif

namespace fx {

// ---------------- openers ----------------
void App::closeSheet() {
    if (sheet_.kind == SheetNone || sheet_.closing) return;
    sheet_.closing = true;
    sheet_.anim.set(0);
    sheet_.activeField = -1;
    if (inlineEdit_) { inlineEdit_ = false; inlineTarget_ = nullptr; SDL_StopTextInput(); }
}

void App::finishCloseSheet() {
    rend_.invalidateScrim();
    sheet_.kind = SheetNone;
    sheet_.closing = false;
    if (zone_ == Zone::Sheet) zone_ = Zone::Pane;
}

void App::openConfirm(const std::string& title, const std::string& msg, const std::string& confirmLabel,
                      bool destructive, int action, const Loc& loc, const std::vector<Entry>& items, int paneIdx) {
    sheet_.kind = SheetConfirm;
    sheet_.title = title;
    sheet_.message = msg;
    sheet_.confirmLabel = confirmLabel;
    sheet_.destructive = destructive;
    sheet_.confirmAction = action;
    sheet_.payloadLoc = loc;
    sheet_.payloadItems = items;
    sheet_.payloadPane = paneIdx;
    sheet_.focusIdx = 0; // Cancel (safe default)
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

// Quit confirm (action 9200): Plus (pad, homebrew standard), Ctrl+Q
// (keyboard), or the Settings sheet row (touch/mouse). Confirming sets
// quit_, which exits the main loop and returns control to hbmenu.
void App::requestQuit() {
    if (sheet_.closing) return;
    if (sheet_.kind != SheetNone && sheet_.kind != SheetSettings) return;
    openConfirm("Quit Files?", "Return to the homebrew menu.", "Quit", true, 9200, Loc{}, {}, activePane_);
}

void App::openMenu(float x, float y, const std::vector<MenuItem>& items) {
    sheet_.kind = SheetMenu;
    sheet_.menu = items;
    sheet_.anchorX = x; sheet_.anchorY = y;
    sheet_.focusIdx = 0;
    for (int i = 0; i < (int)items.size(); i++) if (!items[i].disabled) { sheet_.focusIdx = i; break; }
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

void App::openProperties(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    sheet_.kind = SheetProperties;
    sheet_.title = cur.name;
    sheet_.propLines.clear();
    sheet_.propLines.push_back({"Kind", kindLabel(cur.kind)});
    if (cur.dir && p.loc.src == Src::Local) sheet_.propLines.push_back({"Size", formatSize(localTotalSize(cur.path)) + " (contents)"});
    else if (!cur.dir) sheet_.propLines.push_back({"Size", formatSize(cur.size)});
    sheet_.propLines.push_back({"Modified", formatDateTime((time_t)cur.mtime)});
    sheet_.propLines.push_back({"Location", p.loc.src == Src::Ftp ? cur.path : cur.path});
    if (p.loc.src == Src::Ftp) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) {
            sheet_.propLines.push_back({"Server", c->host + ":" + std::to_string(c->port)});
            sheet_.propLines.push_back({"Connection", c->title});
        }
    }
    if (p.loc.src == Src::Trash) {
        TrashMetaInfo meta;
        if (trashReadMeta(store_.trashDir(), cur.path, meta))
            sheet_.propLines.push_back({"Original", meta.originalPath});
    }
    sheet_.focusIdx = 0;
    sheet_.anim.snap(0); sheet_.anim.set(1);
    zone_ = Zone::Sheet;
}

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
        field("title", "Title", existing->title);
        field("host", "Host", existing->host);
        field("port", "Port", std::to_string(existing->port));
        field("user", "Username", existing->user);
        field("pass", "Password", store_.decryptPass(*existing), true);
        field("start", "Start Path", existing->startPath);
        sheet_.fPassive = existing->passive;
        sheet_.fFtps = existing->ftps;
        sheet_.fImplicit = existing->ftpsImplicit;
        sheet_.fVerify = existing->verify;
        sheet_.title = "Edit Connection";
    } else {
        field("title", "Title", "");
        field("host", "", "");
        sheet_.fields.back().label = "Host";
        field("port", "Port", "21");
        field("user", "Username", "");
        field("pass", "Password", "", true);
        field("start", "Start Path", "/");
        sheet_.fPassive = true; sheet_.fFtps = false; sheet_.fImplicit = false; sheet_.fVerify = true;
        sheet_.title = "Add Connection";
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
        if (title.empty()) { sheet_.formErr = "Give this connection a title."; return; }
        if (host.empty()) { sheet_.formErr = "Host is required."; return; }
        if (port < 1 || port > 65535) { sheet_.formErr = "Port must be 1–65535."; return; }
    } else {
        if (host.empty()) { sheet_.formErr = "Host is required for testing."; return; }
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
        sheet_.formStatus = "Connecting…";
        sheet_.formErr.clear();
        auto pend = std::make_shared<PendingList>();
        ftpTestPend_ = pend;
        FtpConn cc = c; std::string pw = pass;
        if (cc.id >= 0) {
            const FtpConn* ex = store_.findConn(cc.id);
            if (ex && pw.empty()) pw = store_.decryptPass(*ex);
        }
        if (cc.resolvedIp.empty()) cc.resolvedIp = resolveHostIp(cc.host); // main thread (see fs.cpp)
        std::thread([pend, cc, pw]() {
            std::string err;
            bool ok = ftpTest(cc, pw, err);
            std::lock_guard<std::mutex> lk(pend->m);
            pend->ok = ok; pend->err = err; pend->done = true;
        }).detach();
        return;
    }

    // Save
    if (sheet_.editConnId >= 0) {
        FtpConn* ex = store_.findConn(sheet_.editConnId);
        if (!ex) { sheet_.formErr = "Connection no longer exists."; return; }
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
    Loc dest; dest.src = Src::Ftp; dest.conn = savedId; dest.path = start;
    navigate(activePane_, dest);
    toast("Connection saved");
}

// ---------------- focus / activation ----------------
int App::sheetFocusableCount() {
    switch (sheet_.kind) {
        case SheetConfirm: return 2;
        case SheetMenu: return (int)sheet_.menu.size();
        case SheetFtpForm: {
            int btns = sheet_.editConnId >= 0 ? 4 : 3; // Test Save Cancel (+Delete)
            return (int)sheet_.fields.size() + 4 + btns;
        }
        case SheetSettings: {
            // 4 category tabs, then the active tab's controls, then Done.
            int n = 4;
            switch (sheet_.settingsTab) {
                case 0: n += 4; break; // theme, accent, text, reduceMotion
                case 1: n += 4; break; // showHidden, showNroTitles, showGridSize, openDoubleTap
                case 2: n += store_.hasPin() ? 3 : 1; break; // pin actions
                default: n += 1; break; // quit
            }
            n += 1; // Done
            return n;
        }
        case SheetProperties: return 1;
        case SheetJobs: {
            int n = 0;
            for (auto& j : jobs_.snapshot()) if (!j->done) n++;
            return std::max(1, n);
        }
        default: return 0;
    }
}

void App::sheetActivateFocused() {
    int fi = sheet_.focusIdx;
    switch (sheet_.kind) {
        case SheetConfirm: {
            if (fi == 0) { closeSheet(); }
            else {
                int act = sheet_.confirmAction;
                closeSheet();
                if (act == 9001) confirmedDelete();
                else if (act == 9002) confirmedEmptyTrash();
                else if (act == 9103) closeJsonEditor(true);
                else if (act == 9200) {
                    persistPanes(); store_.save();
#ifdef __SWITCH__
                    __nx_applet_exit_mode = 0; // return via hbloader to the homebrew menu
#endif
                    quit_ = true;
                }
            }
            break;
        }
        case SheetMenu: {
            if (fi >= 0 && fi < (int)sheet_.menu.size() && !sheet_.menu[fi].disabled) {
                int action = sheet_.menu[fi].action;
                int pane = sheet_.payloadPane;
                int viewIdx = sheet_.confirmAction;
                closeSheet();
                if (pane >= 0 && pane < splitCount_) doMenuAction(action, pane, viewIdx);
                else doMenuAction(action, activePane_, viewIdx);
            }
            break;
        }
        case SheetFtpForm: {
            int nf = (int)sheet_.fields.size();
            if (fi < nf) {
                // activate editing of field fi
                sheet_.activeField = fi;
                SheetState::Field& f = sheet_.fields[fi];
                if (lastInput_ == LastInput::Keyboard) {
                    inlineEdit_ = true; inlineTarget_ = &f.value; inlineMax_ = 512;
                    SDL_StartTextInput();
                } else {
                    std::string out;
                    bool ok = showSwkbd(f.value, out, f.label, f.key == "port", f.secret, 512, 0);
                    if (ok) f.value = out;
                }
            } else if (fi < nf + 4) {
                int t = fi - nf;
                if (t == 0) sheet_.fPassive = !sheet_.fPassive;
                else if (t == 1) { sheet_.fFtps = !sheet_.fFtps; if (!sheet_.fFtps) sheet_.fImplicit = false; }
                else if (t == 2) sheet_.fImplicit = !sheet_.fImplicit;
                else sheet_.fVerify = !sheet_.fVerify;
            } else {
                int b = fi - nf - 4;
                if (b == 0) submitFtpForm(true);
                else if (b == 1) submitFtpForm(false);
                else if (b == 2) closeSheet();
                else if (b == 3) {
                    int id = sheet_.editConnId;
                    auto& v = store_.settings.conns;
                    v.erase(std::remove_if(v.begin(), v.end(), [&](const FtpConn& c) { return c.id == id; }), v.end());
                    store_.save(); rebuildSideRows();
                    closeSheet(); toast("Connection deleted");
                }
            }
            break;
        }
        case SheetSettings: {
            // Focus layout: 0..3 category tabs, then the active tab's controls
            // (content indices restart at 4 per tab), then Done (last).
            auto& s = store_.settings;
            if (fi < 4) { sheet_.settingsTab = fi; break; }
            int ci = fi - 4;
            int contentCount = sheet_.settingsTab == 0 ? 4
                               : sheet_.settingsTab == 1 ? 4
                               : sheet_.settingsTab == 2 ? (store_.hasPin() ? 3 : 1)
                                                         : 1;
            if (ci >= contentCount) { closeSheet(); break; } // Done
            if (sheet_.settingsTab == 0) {
                if (ci == 0) { s.themeMode = (s.themeMode + 1) % 3; applyTheme(); store_.save(); }
                else if (ci == 1) { s.accent = (s.accent + 1) % kAccentCount; applyTheme(); store_.save(); }
                else if (ci == 2) { s.textScale = (s.textScale + 1) % 4; applyTheme(); store_.save(); }
                else if (ci == 3) { s.reduceMotion = !s.reduceMotion; store_.save(); }
            } else if (sheet_.settingsTab == 1) {
                if (ci == 0) {
                    s.showHidden = !s.showHidden; store_.save();
                    for (auto& p : panes_) rebuildView(p);
                } else if (ci == 1) {
                    s.showNroTitles = !s.showNroTitles; store_.save();
                } else if (ci == 2) {
                    s.showGridSize = !s.showGridSize; store_.save();
                } else if (ci == 3) {
                    s.openDoubleTap = !s.openDoubleTap; store_.save();
                }
            } else if (sheet_.settingsTab == 2) {
                if (ci == 0) {
                    std::string pin;
                    bool ok = showSwkbd("", pin, store_.hasPin() ? "New PIN (4-8 digits)" : "Choose a PIN (4-8 digits)",
                                        true, true, 8, 4);
                    if (ok && !pin.empty()) {
                        store_.setPin(pin);
                        store_.save();
                        toast("PIN set — saved passwords re-encrypted");
                    }
                } else if (store_.hasPin() && ci == 1) {
                    store_.setPin("");
                    store_.save();
                    toast("PIN removed");
                } else if (store_.hasPin() && ci == 2) {
                    closeSheet();
                    store_.lock();
                    locked_ = true;
                    lockPin_.clear(); lockErr.clear();
                }
            } else if (sheet_.settingsTab == 3) {
                if (ci == 0) requestQuit();
            }
            break;
        }
        case SheetProperties: closeSheet(); break;
        case SheetJobs: {
            auto snap = jobs_.snapshot();
            int seen = -1;
            for (auto& j : snap) {
                if (j->done) continue;
                seen++;
                if (seen == fi) { j->cancel = true; break; }
            }
            break;
        }
        default: break;
    }
}

void App::handleSheetPad(uint64_t down) {
    if (sheet_.closing) return;
#ifdef __SWITCH__
    // update anim handled in draw
    if (down & HidNpadButton_B) {
        if (sheet_.kind == SheetFtpForm && inlineEdit_) { inlineEdit_ = false; inlineTarget_ = nullptr; SDL_StopTextInput(); return; }
        closeSheet();
        return;
    }
    auto move = [&](int d) {
        int count = sheetFocusableCount();
        if (count <= 0) return;
        if (sheet_.kind == SheetMenu) {
            int i = sheet_.focusIdx;
            for (int tries = 0; tries < count; tries++) {
                i += d;
                if (i < 0 || i >= count) { i = std::max(0, std::min(count - 1, i)); break; }
                if (!sheet_.menu[i].disabled) break;
            }
            sheet_.focusIdx = i;
        } else {
            sheet_.focusIdx = std::max(0, std::min(count - 1, sheet_.focusIdx + d));
        }
    };
    if (down & HidNpadButton_Up) move(-1);
    if (down & HidNpadButton_Down) move(1);
    if (down & HidNpadButton_Left) move(-1);
    if (down & HidNpadButton_Right) move(1);
    if (down & HidNpadButton_A) sheetActivateFocused();
#else
    (void)down;
#endif
}

// ---------------- drawing ----------------
void App::drawSheet() {
    sheet_.anim.update(lastDt_ > 0 ? lastDt_ : 0.016f);
    float a = std::max(0.0f, std::min(1.0f, sheet_.anim.x));
    if (sheet_.anim.target > 0.5f) sheet_.closing = false;
    if (sheet_.closing && (a < 0.02f || sheet_.anim.settled())) {
        finishCloseSheet();
        return;
    }
    float slide = (1.0f - a) * 26.0f;

    // poll ftp test
    if (ftpTestPend_) {
        bool done = false;
        {
            std::lock_guard<std::mutex> lk(ftpTestPend_->m);
            done = ftpTestPend_->done;
            if (done) {
                sheet_.testing = false;
                if (ftpTestPend_->ok) { sheet_.formStatus = "Connected — credentials work."; sheet_.formErr.clear(); }
                else { sheet_.formErr = ftpTestPend_->err.empty() ? "Connection failed." : ftpTestPend_->err; sheet_.formStatus.clear(); }
            }
        }
        if (done) ftpTestPend_.reset();
    }

    bool clicked = sheetClickQueued_ && !sheet_.closing;
    float clickX = sheetClickX_, clickY = sheetClickY_;
    sheetClickQueued_ = false;

    // Scrim: once the sheet has settled, restore the pre-blended snapshot
    // (one full-screen blend captured at settle time) instead of blending
    // the whole framebuffer every frame. While closing, fade the scrim out.
    if (!sheet_.closing && a >= 0.98f) {
        if (!rend_.scrimValid()) rend_.captureScrim(theme_.scrim);
        rend_.restoreScrim();
    } else {
        if (sheet_.closing) rend_.invalidateScrim();
        else rend_.invalidateScrim();
        Color scrim = theme_.scrim; scrim.a = (uint8_t)(scrim.a * a);
        rend_.drawRect(0, 0, rend_.designW(), rend_.designH(), scrim);
    }

    switch (sheet_.kind) {
        case SheetConfirm: drawConfirmSheet(clicked, clickX, clickY, slide); break;
        case SheetMenu: drawMenuSheet(clicked, clickX, clickY, slide, a); break;
        case SheetFtpForm: drawFtpFormSheet(clicked, clickX, clickY, slide); break;
        case SheetSettings: drawSettingsSheet(clicked, clickX, clickY, slide); break;
        case SheetProperties: drawPropertiesSheet(clicked, clickX, clickY, slide); break;
        case SheetJobs: drawJobsSheet(clicked, clickX, clickY, slide); break;
        default: break;
    }
}

void App::drawConfirmSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 460, ph = 210;
    float x = W * 0.5f - pw * 0.5f, y = H * 0.5f - ph * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 22);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText(sheet_.title, x + pw * 0.5f, y + sp::s24, fw::semibold, tfs, theme_.label, 1, pw - 48);
    // message wrapped
    float mfs = type::body * textFactor_;
    std::vector<std::string> lines;
    {
        std::string msg = sheet_.message, line;
        size_t pos = 0;
        while (pos < msg.size()) {
            size_t sp2 = msg.find(' ', pos);
            if (sp2 == string::npos) sp2 = msg.size();
            std::string word = msg.substr(pos, sp2 - pos);
            std::string trial = line.empty() ? word : line + " " + word;
            if (rend_.measure(fw::regular, mfs, trial) > pw - 56 && !line.empty()) { lines.push_back(line); line = word; }
            else line = trial;
            pos = sp2 + 1;
            if (lines.size() > 3) break;
        }
        if (!line.empty()) lines.push_back(line);
    }
    float ly = y + sp::s24 + tfs + sp::s12;
    for (auto& ln : lines) { rend_.drawText(ln, x + pw * 0.5f, ly, fw::regular, mfs, theme_.labelSecondary, 1); ly += mfs + 4; }

    float bw = 170, bh = 44;
    float by = y + ph - bh - sp::s20;
    // Cancel
    {
        float bx = x + pw * 0.5f - bw - sp::s8;
        RectF br{bx, by, bw, bh};
        bool focused = sheet_.focusIdx == 0;
        rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs = type::headline * textFactor_;
        rend_.drawText("Cancel", bx + bw * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs, theme_.label, 1);
        if (clicked && br.contains(clickX, clickY)) { closeSheet(); return; }
    }
    // Confirm
    {
        float bx = x + pw * 0.5f + sp::s8;
        RectF br{bx, by, bw, bh};
        bool focused = sheet_.focusIdx == 1;
        Color bgc = sheet_.destructive ? theme_.danger : theme_.accent;
        rend_.drawRR(bx, by, bw, bh, rad::pill, bgc);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs = type::headline * textFactor_;
        rend_.drawText(sheet_.confirmLabel, bx + bw * 0.5f, by + bh * 0.5f - fs * 0.5f - 1, fw::semibold, fs, Color(255,255,255), 1);
        if (clicked && br.contains(clickX, clickY)) { sheet_.focusIdx = 1; sheetActivateFocused(); return; }
    }
    (void)slide;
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

void App::drawFtpFormSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 580;
    float ph = 700;
    if (ph > H - 40) ph = H - 40;
    float x = W * 0.5f - pw * 0.5f, y = (H - ph) * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 24);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText(sheet_.title, x + sp::s32, y + sp::s24, fw::semibold, tfs, theme_.label);
    float sfs = type::caption * textFactor_;
    rend_.drawText("Saved in Settings · passwords encrypted", x + sp::s32, y + sp::s24 + tfs + 6,
                   fw::regular, sfs, theme_.labelSecondary);

    float cy = y + sp::s24 + tfs + sp::s32;
    auto& fields = sheet_.fields;
    for (int i = 0; i < (int)fields.size(); i++) {
        auto& f = fields[i];
        float rowH = 52;
        RectF fieldR{x + sp::s32, cy, pw - sp::s64, rowH};
        bool focused = sheet_.focusIdx == i;
        bool editing = inlineEdit_ && sheet_.activeField == i;
        rend_.drawRR(fieldR.x, fieldR.y, fieldR.w, fieldR.h, rad::medium, theme_.fieldBg);
        if (focused || editing) rend_.drawRROutline(fieldR.x, fieldR.y, fieldR.w, fieldR.h, rad::medium, theme_.accent, focused ? 2.5f : 1.5f);
        float lfs = type::label * textFactor_;
        rend_.drawText(f.label, fieldR.x + sp::s16, fieldR.y + sp::s8, fw::medium, lfs, theme_.labelSecondary);
        float vfs = type::body * textFactor_;
        std::string shown = f.value;
        if (f.secret && !editing) { shown.clear(); for (size_t bi = 0; bi < f.value.size(); bi++) shown += "\xE2\x80\xA2"; }
        if (shown.empty()) shown = f.key == "start" ? "/" : "—";
        float maxW = fieldR.w - sp::s32;
        rend_.drawText(shown, fieldR.x + sp::s16, fieldR.y + sp::s8 + lfs + 2, fw::regular, vfs,
                       f.value.empty() ? theme_.labelTertiary : theme_.label, 0, maxW);
        if (editing) {
            float tw = rend_.measure(fw::regular, vfs, shown);
            float cx2 = fieldR.x + sp::s16 + tw + 3;
            float blink = g_reduceMotion ? 1.0f : (fmod(timeSec_, 1.0) < 0.6 ? 1.0f : 0.0f);
            if (blink) rend_.drawRect(cx2, fieldR.y + sp::s8 + lfs + 2, 2, 18, theme_.accent);
        }
        if (clicked && fieldR.contains(clickX, clickY)) {
            sheet_.focusIdx = i;
            sheetActivateFocused();
            return;
        }
        cy += rowH + sp::s12;
    }

    // toggles
    struct Tog { const char* label; bool* val; };
    Tog togs[4] = {
        {"Passive mode (recommended)", &sheet_.fPassive},
        {"FTPS (encrypted)", &sheet_.fFtps},
        {"Implicit FTPS (port 990)", &sheet_.fImplicit},
        {"Verify certificates", &sheet_.fVerify},
    };
    for (int ti = 0; ti < 4; ti++) {
        float rowH = 40;
        RectF rr{x + sp::s32, cy, pw - sp::s64, rowH};
        int fi = (int)fields.size() + ti;
        bool focused = sheet_.focusIdx == fi;
        if (focused) rend_.drawRR(rr.x, rr.y, rr.w, rr.h, rad::medium, theme_.accentSoft);
        float fs2 = type::body * textFactor_;
        rend_.drawText(togs[ti].label, rr.x + sp::s8, rr.y + rowH * 0.5f - fs2 * 0.5f - 1, fw::regular, fs2, theme_.label);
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
        cy += rowH + sp::s12;
    }

    cy += sp::s8;
    if (!sheet_.formErr.empty()) {
        float fs2 = type::label * textFactor_;
        rend_.drawText(sheet_.formErr, x + sp::s32, cy, fw::medium, fs2, theme_.danger, 0, pw - sp::s64);
        cy += fs2 + 8;
    } else if (!sheet_.formStatus.empty()) {
        float fs2 = type::label * textFactor_;
        rend_.drawText(sheet_.formStatus, x + sp::s32, cy, fw::medium, fs2, theme_.success, 0, pw - sp::s64);
        cy += fs2 + 8;
    }

    // buttons row
    float bh = 46;
    float by = y + ph - bh - sp::s24;
    int base = (int)fields.size() + 4;
    struct Btn { const char* label; int idx; bool primary; bool danger; };
    std::vector<Btn> btns;
    btns.push_back(Btn{"Test", 0, false, false});
    btns.push_back(Btn{"Save", 1, true, false});
    btns.push_back(Btn{"Cancel", 2, false, false});
    if (sheet_.editConnId >= 0) btns.push_back(Btn{"Delete", 3, false, true});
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
    rend_.drawText("Settings", x + sp::s32, sp::s32, fw::semibold, tfs, theme_.label);

    struct Tab { const char* label; Icon icon; const char* sub; };
    static const Tab kTabs[] = {
        {"Appearance", Icon::Eye, "Theme, accent, text size and motion"},
        {"Browsing", Icon::Folder, "Hidden files, app titles and grid sizes"},
        {"Security", Icon::Lock, "PIN protection for saved passwords"},
        {"App", Icon::Gear, "About and quitting"},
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
    for (int i = 0; i < 4; i++) {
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
    // Content column for the active tab. Focus indices: tabs 0..3, then this
    // tab's controls starting at 4, then Done (last). New tab content slides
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
            if (fi == 4) { s.themeMode = oi; applyTheme(); }
            else if (fi == 6) { s.textScale = oi; applyTheme(); }
            store_.save();
            return true;
        }
        return false;
    };
    auto toggleRow = [&](const char* label, bool val, int fi) {
        float rowH = 44;
        RectF rr{cx0, cy, cw, rowH};
        float fs2 = type::body * textFactor_;
        rend_.drawText(label, rr.x + sp::s8, rr.y + rowH * 0.5f - fs2 * 0.5f - 1, fw::regular, fs2, theme_.label);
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
        cy = rowLabel("Appearance", "Light, dark, or follow the console theme");
        if (segmented({"Auto", "Light", "Dark"}, s.themeMode, 4)) return;
        cy = rowLabel("Accent Color", nullptr);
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
                    sheet_.focusIdx = 5;
                    return;
                }
            }
            RectF area{cx0, cyRow - 4, cw, 48};
            focusRing(area, 5);
            cy = cyRow + d * 2 + sp::s16;
        }
        cy = rowLabel("Text Size", nullptr);
        if (segmented({"Small", "Medium", "Large", "Extra Large"}, s.textScale, 6)) return;
        if (toggleRow("Reduce Motion", s.reduceMotion, 7)) return;
    } else if (sheet_.settingsTab == 1) {
        if (toggleRow("Show Hidden Files", s.showHidden, 4)) return;
        if (toggleRow("Show App Titles (.nro)", s.showNroTitles, 5)) return;
        if (toggleRow("Show File Size (Grid)", s.showGridSize, 6)) return;
        if (toggleRow("Open Items with Double Tap on Touch", s.openDoubleTap, 7)) return;
    } else if (sheet_.settingsTab == 2) {
        if (actionRow(store_.hasPin() ? "Change PIN" : "Set PIN", 4, false,
                      store_.hasPin() ? "Unlocked" : "Protect saved passwords")) return;
        if (store_.hasPin()) {
            if (actionRow("Remove PIN", 5, true)) return;
            if (actionRow("Lock Now", 6)) return;
        }
    } else {
        if (actionRow("Quit Files", 4, true, "Return to homebrew menu")) return;
    }

    // close button bottom-right
    {
        float bw = 130, bh = 42;
        float bx = x + W - sp::s32 - bw, by = H - bh - sp::s24;
        RectF br{bx, by, bw, bh};
        int fi = sheetFocusableCount() - 1;
        bool focused = sheet_.focusIdx == fi;
        rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
        if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
        float fs2 = type::body * textFactor_;
        rend_.drawText("Done", bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, theme_.label, 1);
        if (clicked && br.contains(clickX, clickY)) closeSheet();
    }
}

void App::drawPropertiesSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 500;
    float ph = 150 + (float)sheet_.propLines.size() * 34;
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
        rend_.drawText(kv.second, x + pw * 0.45f, ly - 2, fw::regular, vs, theme_.label, 0, pw * 0.5f - sp::s32);
        ly += 34;
    }
    float bw = 130, bh = 42;
    float bx = x + pw - sp::s32 - bw, by = y + ph - bh - sp::s20;
    RectF br{bx, by, bw, bh};
    bool focused = sheet_.focusIdx == 0;
    rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.accent);
    if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
    float fs2 = type::body * textFactor_;
    rend_.drawText("Done", bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2,
                   focused ? theme_.accent : Color(255,255,255), 1);
    if (clicked && br.contains(clickX, clickY)) closeSheet();
}

void App::drawJobsSheet(bool clicked, float clickX, float clickY, float slide) {
    float W = rend_.designW(), H = rend_.designH();
    float pw = 620, ph = 560;
    if (ph > H - 40) ph = H - 40;
    float x = W * 0.5f - pw * 0.5f, y = (H - ph) * 0.5f + slide;
    rend_.drawShadow(x, y, pw, ph, rad::xlarge, theme_.shadowCol, 24);
    rend_.drawRR(x, y, pw, ph, rad::xlarge, theme_.panel);
    float tfs = type::title * textFactor_;
    rend_.drawText("Transfers", x + sp::s32, y + sp::s24, fw::semibold, tfs, theme_.label);
    auto snap = jobs_.snapshot();
    float cy = y + sp::s24 + tfs + sp::s20;
    if (snap.empty()) {
        float fs = type::body * textFactor_;
        rend_.drawIcon(Icon::Download, x + pw * 0.5f, cy + 60, 44, theme_.labelTertiary);
        rend_.drawText("No transfers yet", x + pw * 0.5f, cy + 100, fw::semibold, fs, theme_.label, 1);
        rend_.drawText("Copy, move, upload and download jobs appear here.",
                       x + pw * 0.5f, cy + 128, fw::regular, type::label * textFactor_, theme_.labelSecondary, 1);
    }
    int focusSeen = -1;
    for (auto& j : snap) {
        float rowH = 76;
        if (cy + rowH > y + ph - sp::s24) break;
        float fs = type::body * textFactor_;
        rend_.drawText(j->title, x + sp::s32, cy, fw::semibold, fs, theme_.label, 0, pw - 180);
        std::string status = j->status;
        if (!j->done && j->pct >= 0) { char buf[48]; snprintf(buf, sizeof(buf), "%s · %d%%", status.c_str(), (int)(j->pct * 100)); status = buf; }
        float sfs = type::caption * textFactor_;
        rend_.drawText(status, x + sp::s32, cy + fs + 4, fw::regular, sfs,
                       j->failed ? theme_.danger : theme_.labelSecondary, 0, pw - 180);
        // progress track
        float trackX = x + sp::s32, trackY = cy + fs + sfs + 10;
        float trackW = pw - sp::s64 - 110;
        rend_.drawRR(trackX, trackY, trackW, 7, rad::pill, theme_.bgTertiary);
        float pct = j->done ? 1.0f : std::max(0.0f, j->pct);
        if (j->pct >= 0 || j->done) rend_.drawRR(trackX, trackY, std::max(12.0f, trackW * pct), 7, rad::pill, j->failed ? theme_.danger : theme_.accent);
        if (!j->done) {
            focusSeen++;
            float bw = 92, bh = 34;
            float bx = x + pw - sp::s32 - bw, by = cy + 6;
            RectF br{bx, by, bw, bh};
            bool focused = sheet_.focusIdx == focusSeen;
            rend_.drawRR(bx, by, bw, bh, rad::pill, focused ? theme_.accentSoft : theme_.panelAlt);
            if (focused) rend_.drawRROutline(bx - 2, by - 2, bw + 4, bh + 4, rad::pill, theme_.accent, 2.5f);
            float bfs = type::label * textFactor_;
            rend_.drawText("Cancel", bx + bw * 0.5f, by + bh * 0.5f - bfs * 0.5f - 1, fw::semibold, bfs, theme_.danger, 1);
            if (clicked && br.contains(clickX, clickY)) { j->cancel = true; return; }
        }
        cy += rowH + sp::s12;
    }
    // close
    float bw = 130, bh = 42;
    float bx = x + pw - sp::s32 - bw, by = y + ph - bh - sp::s20;
    RectF br{bx, by, bw, bh};
    rend_.drawRR(bx, by, bw, bh, rad::pill, theme_.panelAlt);
    float fs2 = type::body * textFactor_;
    rend_.drawText("Done", bx + bw * 0.5f, by + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2, theme_.label, 1);
    if (clicked && br.contains(clickX, clickY)) closeSheet();
}

} // namespace fx
