#include "app.h"
#include "connection.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef __SWITCH__
extern "C" u32 __nx_applet_exit_mode; // defined in main.cpp; 0 = return via hbloader
#endif

namespace fx {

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
    openConfirm(tr("Quit Files?"), tr("Return to the homebrew menu."), tr("Quit"), true, 9200, Loc{}, {}, activePane_);
}

void App::requestDeleteConnection(int connId) {
    const FtpConn* c = store_.findConn(connId);
    if (!c) return;
    Loc payload;
    payload.conn = connId;
    string disp = !c->title.empty() ? c->title : c->host;
    openConfirm(tr("Delete connection?"),
                trf("Delete %s? This removes the saved connection. Files on the server are not affected.", disp.c_str()),
                tr("Delete"), true, 9003, payload, {}, activePane_);
}

void App::confirmedDeleteConnection() {
    int id = sheet_.payloadLoc.conn;
    auto& v = store_.settings.conns;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const FtpConn& c) { return c.id == id; }), v.end());
    store_.save();
    rebuildSideRows();
    if (sheet_.connSel >= (int)v.size() && sheet_.connSel > 0) sheet_.connSel--;
    toast(tr("Connection deleted"));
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
            // 5 category tabs, then the active tab's controls, then Done.
            int n = 5;
            switch (sheet_.settingsTab) {
                case 0: n += 5; break; // theme, accent, text, reduceMotion, language
                case 1: n += 6; break; // showHidden, showNroTitles, showGridSize, openDoubleTap, selectLongPressOnly, skipTrash
                case 2: n += store_.hasPin() ? 3 : 1; break; // pin actions
                case 3: n += (int)store_.settings.conns.size() + (store_.settings.conns.empty() ? 1 : 3); break; // rows + edit/delete/add
                default: n += 2; break; // check updates, quit
            }
            n += 1; // Done
            return n;
        }
        case SheetProperties: return 1;
        case SheetConflict: return 4; // primary, rename, cancel, apply-all check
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
                else if (act == 9003) confirmedDeleteConnection();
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
                // Button indices follow the visual order below:
                // Test | Cancel | Delete (edit only) | Save (primary, last).
                int b = fi - nf - 4;
                int nBtn = sheet_.editConnId >= 0 ? 4 : 3;
                if (b == 0) submitFtpForm(true);
                else if (b == 1) closeSheet();
                else if (b == 2 && nBtn == 4) {
                    int id = sheet_.editConnId;
                    auto& v = store_.settings.conns;
                    v.erase(std::remove_if(v.begin(), v.end(), [&](const FtpConn& c) { return c.id == id; }), v.end());
                    store_.save(); rebuildSideRows();
                    closeSheet(); toast(tr("Connection deleted"));
                } else if (b == nBtn - 1) submitFtpForm(false);
            }
            break;
        }
        case SheetSettings: {
            // Focus layout: 0..4 category tabs, then the active tab's controls
            // (content indices restart at 5 per tab), then Done (last).
            auto& s = store_.settings;
            if (fi < 5) {
                sheet_.settingsTab = fi;
                if (fi == 4 && !updaterCheckedOnce_ && updateUiState_ == UpdateUiState::Idle) {
                    updateUiState_ = UpdateUiState::Checking;
                    platform::updaterStartCheck(); // silent re-check on first App-tab visit
                }
                break;
            }
            int ci = fi - 5;
            int contentCount = sheet_.settingsTab == 0 ? 5
                               : sheet_.settingsTab == 1 ? 6
                               : sheet_.settingsTab == 2 ? (store_.hasPin() ? 3 : 1)
                               : sheet_.settingsTab == 3 ? (int)s.conns.size() + (s.conns.empty() ? 1 : 3)
                                                         : 2;
            if (ci >= contentCount) { closeSheet(); break; } // Done
            if (sheet_.settingsTab == 0) {
                if (ci == 0) { s.themeMode = (s.themeMode + 1) % 3; applyTheme(); store_.save(); }
                else if (ci == 1) { s.accent = (s.accent + 1) % kAccentCount; applyTheme(); store_.save(); }
                else if (ci == 2) { s.textScale = (s.textScale + 1) % 4; applyTheme(); store_.save(); }
                else if (ci == 3) { s.reduceMotion = !s.reduceMotion; store_.save(); }
                else if (ci == 4) { s.language = (s.language + 1) % kLangCount; setLanguage(s.language); store_.save(); }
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
                } else if (ci == 4) {
                    s.selectLongPressOnly = !s.selectLongPressOnly; store_.save();
                } else if (ci == 5) {
                    s.skipTrash = !s.skipTrash; store_.save();
                }
            } else if (sheet_.settingsTab == 2) {
                if (ci == 0) {
                    std::string pin;
                    bool ok = showSwkbd("", pin, store_.hasPin() ? tr("New PIN (4-8 digits)") : tr("Choose a PIN (4-8 digits)"),
                                        true, true, 8, 4);
                    if (ok && !pin.empty()) {
                        store_.setPin(pin);
                        store_.save();
                        toast(tr("PIN set — saved passwords re-encrypted"));
                    }
                } else if (store_.hasPin() && ci == 1) {
                    store_.setPin("");
                    store_.save();
                    toast(tr("PIN removed"));
                } else if (store_.hasPin() && ci == 2) {
                    closeSheet();
                    store_.lock();
                    locked_ = true;
                    lockPin_.clear(); lockErr.clear();
                }
            } else if (sheet_.settingsTab == 3) {
                int nc = (int)s.conns.size();
                if (ci < nc) {
                    sheet_.connSel = ci;
                } else if (nc > 0 && ci == nc) {
                    if (sheet_.connSel >= 0 && sheet_.connSel < nc) openFtpForm(s.conns[sheet_.connSel].id);
                } else if (nc > 0 && ci == nc + 1) {
                    if (sheet_.connSel >= 0 && sheet_.connSel < nc) requestDeleteConnection(s.conns[sheet_.connSel].id);
                } else if (ci == nc + (nc > 0 ? 2 : 0)) {
                    openFtpForm(-1);
                }
            } else if (sheet_.settingsTab == 4) {
                if (ci == 0) {
                    switch (updateUiState_) {
                        case UpdateUiState::Idle:
                            updateUiState_ = UpdateUiState::Checking;
                            updateUpToDate_ = false;
                            platform::updaterStartCheck();
                            break;
                        case UpdateUiState::Failed:
                            if (updateFailStage_ == UpdateFailStage::Install) installDownloadedUpdate();
                            else if (updateFailStage_ == UpdateFailStage::Download) startUpdateDownload();
                            else {
                                updateUiState_ = UpdateUiState::Checking;
                                updateUpToDate_ = false;
                                platform::updaterStartCheck();
                            }
                            break;
                        case UpdateUiState::Checking:
                            break;
                        case UpdateUiState::Available:
                            startUpdateDownload();
                            break;
                        case UpdateUiState::Downloading:
                            for (auto& j : jobs_.snapshot())
                                if (j->id == updateJobId_) j->cancel = true;
                            break;
                        case UpdateUiState::Downloaded:
                            installDownloadedUpdate();
                            break;
                    }
                } else if (ci == 1) {
                    requestQuit();
                }
            }
            break;
        }
        case SheetProperties: closeSheet(); break;
        case SheetConflict: {
            if (fi == 3) sheet_.conflict.applyAll = !sheet_.conflict.applyAll;
            else resolveConflict(std::max(0, std::min(2, fi)));
            break;
        }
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
        if (sheet_.kind == SheetConflict) { resolveConflict(2); return; } // B = Cancel this item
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
                if (ftpTestPend_->ok) { sheet_.formStatus = tr("Connected — credentials work."); sheet_.formErr.clear(); }
                else { sheet_.formErr = ftpTestPend_->err.empty() ? tr("Connection failed.") : ftpTestPend_->err; sheet_.formStatus.clear(); }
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
        case SheetConflict: drawConflictSheet(clicked, clickX, clickY, slide); break;
        default: break;
    }
}

} // namespace fx
