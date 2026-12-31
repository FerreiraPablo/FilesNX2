#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

// Controller input: HID mouse/pointer polling, pad polling,
// focus movement, and pad actions (incl. media transport).

#ifdef __SWITCH__
void App::pollMouse() {
    HidMouseState states[4];
    size_t n = hidGetMouseStates(states, 4);
    bool hadSdl = sdlMouseThisFrame_;
    sdlMouseThisFrame_ = false;
    if (n == 0) return;
    // Per-slot change detection: sampling numbers are per-device counters and
    // are NOT comparable across slots (a phantom zero slot would always win
    // a max-sampling pick). Choose a slot that changed this poll and reports
    // activity (position/delta/buttons/wheel).
    const HidMouseState* best = nullptr;
    int bestScore = -1;
    for (size_t i = 0; i < n && i < 4; i++) {
        bool changed = states[i].sampling_number != hidLastSampling_[i];
        int32_t px = hidSlotX_[i], py = hidSlotY_[i];
        hidLastSampling_[i] = states[i].sampling_number;
        hidSlotX_[i] = states[i].x;
        hidSlotY_[i] = states[i].y;
        bool active = states[i].x != 0 || states[i].y != 0 || states[i].delta_x != 0 ||
                      states[i].delta_y != 0 || states[i].buttons != 0 || states[i].wheel_delta_y != 0;
        if (!changed || !active) continue;
        int score = std::abs(states[i].delta_x) + std::abs(states[i].delta_y) +
                    std::abs(states[i].x - px) + std::abs(states[i].y - py) +
                    (states[i].buttons ? 100000 : 0) + (states[i].wheel_delta_y ? 1000 : 0);
        if (score > bestScore) { bestScore = score; best = &states[i]; }
    }
    if (!best) return;
    uint64_t prevSampling = hidMouseSampling_;
    hidMouseSampling_ = best->sampling_number;
    bool first = !hidMouseSeen_;
    hidMouseSeen_ = true;
    float nx = best->x / 1.5f;
    float ny = best->y / 1.5f;
    // Delta-only devices (optical mouse reporting no absolute position):
    // integrate deltas when absolute x/y did not change.
    if (!first && best->x == hidPrevX_ && best->y == hidPrevY_ &&
        (best->delta_x != 0 || best->delta_y != 0)) {
        mouseX_ = std::max(0.0f, std::min(rend_.designW(), mouseX_ + best->delta_x / 1.5f));
        mouseY_ = std::max(0.0f, std::min(rend_.designH(), mouseY_ + best->delta_y / 1.5f));
        nx = mouseX_; ny = mouseY_;
        lastInput_ = LastInput::Mouse;
        mouseInside_ = true;
        if (ptr_.down && !ptr_.touch) pointerMove(nx, ny);
    }
    hidPrevX_ = best->x; hidPrevY_ = best->y;
    if (nx < -100 || nx > 3000 || ny < -100 || ny > 2000) return;
    (void)hadSdl; // HID position is authoritative; SDL coords may be scaled oddly on this driver
    bool moved = first || std::abs(nx - mouseX_) > 0.5f || std::abs(ny - mouseY_) > 0.5f;
    if (moved) {
        lastInput_ = LastInput::Mouse;
        mouseX_ = nx; mouseY_ = ny; mouseInside_ = true;
        if (ptr_.down && !ptr_.touch) pointerMove(nx, ny);
    }
    uint32_t btns = best->buttons;
    uint32_t pressed = btns & ~hidMouseButtons_;
    uint32_t released = hidMouseButtons_ & ~btns;
    (void)prevSampling;
    if (pressed & HidMouseButton_Left) {
        lastInput_ = LastInput::Mouse;
        if (!ptr_.down) pointerDown(nx, ny, false, 0, SDL_BUTTON_LEFT);
    }
    if (pressed & HidMouseButton_Right && !ptr_.down) {
        lastInput_ = LastInput::Mouse;
        pointerDown(nx, ny, false, 0, SDL_BUTTON_RIGHT);
    }
    if ((released & HidMouseButton_Left) && ptr_.down && !ptr_.touch) {
        pointerUp(nx, ny, false, 0, SDL_BUTTON_LEFT);
    }
    if ((released & HidMouseButton_Right) && ptr_.down && !ptr_.touch && ptr_.downButton == SDL_BUTTON_RIGHT) {
        pointerUp(nx, ny, false, 0, SDL_BUTTON_RIGHT);
    }
    hidMouseButtons_ = btns;
    if (best->wheel_delta_y != 0) pointerWheel((float)best->wheel_delta_y);
}
#endif

#if defined(FEP_S2)
bool App::controllerCursorShown(uint64_t nowMs) const {
    if (!pointerOpen_ || !pointer_.active) return false;
    return pointerDown_ || (pointerMovedAtMs_ && nowMs - pointerMovedAtMs_ < 2000);
}

void App::pollPointer() {
    if (!pointerOpen_) return;
    padUpdate(&pointerPad_);
    padPointerUpdate(&pointer_, &pointerPad_);
    uint64_t nowMs = SDL_GetTicks();
    if (!pointer_.active) {
        if (pointerDown_) {
            pointerDown_ = false;
            if (ptr_.down && !ptr_.touch) pointerUp(mouseX_, mouseY_, false, 0, SDL_BUTTON_LEFT);
        }
        return;
    }
    float nx = std::max(0.0f, std::min(rend_.designW(), pointer_.x / 1.5f));
    float ny = std::max(0.0f, std::min(rend_.designH(), pointer_.y / 1.5f));
    bool moved = pointer_.delta_x != 0 || pointer_.delta_y != 0;
    if (moved) {
        pointerMovedAtMs_ = nowMs;
        lastInput_ = LastInput::Mouse;
        mouseX_ = nx; mouseY_ = ny; mouseInside_ = true;
        if (ptr_.down && !ptr_.touch) pointerMove(nx, ny);
    }
    pointerClickMask_ = pointer_.side == PadPointerSide_Left ? HidNpadButton_ZL
                        : pointer_.side == PadPointerSide_Right ? HidNpadButton_ZR : 0;
    if (!pointerClickMask_) return;
    uint64_t held = padGetButtons(&pointerPad_);
    uint64_t downEdge = padGetButtonsDown(&pointerPad_);
    bool shown = controllerCursorShown(nowMs);
    if (!(held & pointerClickMask_)) {
        if (pointerDown_) {
            pointerDown_ = false;
            if (ptr_.down && !ptr_.touch) pointerUp(nx, ny, false, 0, SDL_BUTTON_LEFT);
        }
    } else if ((downEdge & pointerClickMask_) && shown) {
        pointerDown_ = true;
        lastInput_ = LastInput::Mouse;
        mouseX_ = nx; mouseY_ = ny;
        if (!ptr_.down) pointerDown(nx, ny, false, 0, SDL_BUTTON_LEFT);
    }
}
#endif

// ---------------- controller ----------------
void App::pollPad(float dt) {
#ifdef __SWITCH__
    padUpdate(&pad_);
    uint64_t down = padGetButtonsDown(&pad_);
    uint64_t held = padGetButtons(&pad_);
    HidAnalogStickState lst = padGetStickPos(&pad_, 0);
    HidAnalogStickState rst = padGetStickPos(&pad_, 1);
    if (down) lastInput_ = LastInput::Pad;
    float lstMag = sqrtf((float)lst.x * lst.x + (float)lst.y * lst.y) / 32767.0f;
    if (lstMag > 0.55f) lastInput_ = LastInput::Pad;

    if (locked_) {
        // dpad navigates pin grid (handled in drawLock via lockFocus_), A enters, B deletes
        if (down & HidNpadButton_Up) lockFocus_ = (lockFocus_ + 9) % 12;
        if (down & HidNpadButton_Down) lockFocus_ = (lockFocus_ + 3) % 12;
        if (down & HidNpadButton_Left) lockFocus_ = (lockFocus_ + 11) % 12;
        if (down & HidNpadButton_Right) lockFocus_ = (lockFocus_ + 1) % 12;
        if (down & (HidNpadButton_B | HidNpadButton_Minus)) {
            if (!lockPin_.empty()) lockPin_.pop_back();
        }
        if (down & HidNpadButton_A) {
            static const char* keys = "123456789C0D";
            char kc = keys[lockFocus_ % 12];
            if (kc == 'C') lockPin_.clear();
            else if (kc == 'D') {
                if (store_.tryUnlock(lockPin_)) { locked_ = false; lockPin_.clear(); for (int i = 0; i < splitCount_; i++) refreshPane(i); }
                else { lockErr = "Wrong PIN"; lockPin_.clear(); }
            } else if (lockPin_.size() < 8) { lockPin_ += kc; lockErr.clear(); }
        }
        if (down & HidNpadButton_Plus) {
            if (store_.tryUnlock(lockPin_)) { locked_ = false; lockPin_.clear(); for (int i = 0; i < splitCount_; i++) refreshPane(i); }
            else { lockErr = "Wrong PIN"; lockPin_.clear(); }
        }
        return;
    }

    if (sheet_.kind != SheetNone) {
        handleSheetPad(down);
        return;
    }

    if (player_.open) {
        if (player_.closing) return;
        // player controller controls
        if (down & HidNpadButton_A) toggleAudioPlay();
        if (down & HidNpadButton_B) closeAudioPlayer();
        if (down & HidNpadButton_L) audioPrevTrack();
        if (down & HidNpadButton_R) audioNextTrack(false);
        if (down & HidNpadButton_Left) audioSeek(audioPosition() - 10.0);
        if (down & HidNpadButton_Right) audioSeek(audioPosition() + 10.0);
        if (down & HidNpadButton_Up) {
            player_.volume = std::min(1.0f, player_.volume + 0.1f);
            audioSetVolume(player_.volume);
            toast(trf("Volume %d%%", (int)(player_.volume * 100)));
        }
        if (down & HidNpadButton_Down) {
            player_.volume = std::max(0.0f, player_.volume - 0.1f);
            audioSetVolume(player_.volume);
            toast(trf("Volume %d%%", (int)(player_.volume * 100)));
        }
        if (std::abs(lst.x) > 6000) {
            player_.stickSeekAcc += lst.x / 32767.0f * 30.0f * dt;
            if (std::abs(player_.stickSeekAcc) > 0.3) {
                audioSeek(audioPosition() + player_.stickSeekAcc);
                player_.stickSeekAcc = 0;
            }
        }
        return;
    }

    if (viewer_.open) {
        if (viewer_.closing) return;
        // viewer controller controls
        if (down & HidNpadButton_L) viewerRotate(-1);
        if (down & HidNpadButton_R) viewerRotate(1);
        if (down & HidNpadButton_ZR) viewer_.zoomT = std::min(12.0f, viewer_.zoomT * 1.3f);
        if (down & HidNpadButton_ZL) viewer_.zoomT = std::max(0.05f, viewer_.zoomT / 1.3f);
        if (down & HidNpadButton_Y) viewer_.cropMode = !viewer_.cropMode;
        if (down & HidNpadButton_X) viewerSave(false);
        if (down & HidNpadButton_B) {
            if (viewer_.cropMode) viewer_.cropMode = false;
            else closeViewer();
        }
        if (held & HidNpadButton_ZR) viewer_.zoomT = std::min(12.0f, viewer_.zoomT * (1.0f + dt * 1.5f));
        if (held & HidNpadButton_ZL) viewer_.zoomT = std::max(0.05f, viewer_.zoomT * (1.0f - dt * 1.2f));
        HidAnalogStickState ls = lst;
        if (std::abs(ls.x) > 6000 || std::abs(ls.y) > 6000) {
            viewer_.panXT -= ls.x / 32767.0f * 620.0f * dt;
            viewer_.panYT += ls.y / 32767.0f * 620.0f * dt;
        }
        if (down & HidNpadButton_Up) viewer_.panYT += 80;
        if (down & HidNpadButton_Down) viewer_.panYT -= 80;
        if (down & HidNpadButton_Left) viewer_.panXT += 80;
        if (down & HidNpadButton_Right) viewer_.panXT -= 80;
        return;
    }

    if (text_.open) {
        if (text_.closing) return;
        if (down & HidNpadButton_B) closeTextViewer();
        if (down & HidNpadButton_Up) textScrollBy(-160);
        if (down & HidNpadButton_Down) textScrollBy(160);
        if (down & HidNpadButton_ZL) { if (text_.fontIdx > 0) { text_.fontIdx--; rewrapText(); } }
        if (down & HidNpadButton_ZR) { if (text_.fontIdx < 3) { text_.fontIdx++; rewrapText(); } }
        if (std::abs(lst.y) > 6000) textScrollBy(-lst.y / 32767.0f * 650.0f * dt);
        return;
    }
    if (json_.open) {
        if (json_.closing) return;
        if (down & HidNpadButton_B) requestCloseJson();
        if (down & HidNpadButton_Up) jsonScrollBy(-120);
        if (down & HidNpadButton_Down) jsonScrollBy(120);
        if (std::abs(lst.y) > 6000) jsonScrollBy(-lst.y / 32767.0f * 650.0f * dt);
        if (down & HidNpadButton_A) {
            int centerRow = (int)((json_.scroll + 300.0f) / 40.0f);
            jsonActivateRow(centerRow);
        }
        return;
    }

#if defined(FEP_S2)
    // While the S2 controller cursor shows, its trigger (ZL/ZR) is the mouse click
    // only (Sphaira behaviour); claim it from normal pad actions.
    if (pointerOpen_ && controllerCursorShown(SDL_GetTicks()) && pointerClickMask_) {
        down &= ~pointerClickMask_;
        held &= ~pointerClickMask_;
    }
#endif

    // A-hold tracking for controller grab. The hold must stay near-stationary:
    // any focus movement since A went down blocks the grab until A is released
    // (mirrors the touch long-press slop rule).
    if (held & HidNpadButton_A) {
        if (aHeldSince_ < 0) {
            aHeldSince_ = timeSec_;
            padAHeldMoved_ = false;
            padAHeldPane_ = activePane_;
            padAHeldIdx_ = (activePane_ >= 0 && activePane_ < (int)panes_.size()) ? panes_[activePane_].focusIdx : -1;
        }
        double heldFor = timeSec_ - aHeldSince_;
        if (zone_ == Zone::Pane && !drag_.active && heldFor >= 0.30 && !padAHeldMoved_
            && activePane_ == padAHeldPane_ && panes_[activePane_].focusIdx == padAHeldIdx_) {
            Pane& p = panes_[activePane_];
            const Entry* e = entryAt(activePane_, p.focusIdx);
            if (e) {
                padPendingOpen_ = false;
                if (!p.selected.count(e->path)) { p.selected.clear(); p.selected.insert(e->path); }
                drag_.items.clear();
                for (auto& en : selectedEntries(activePane_)) drag_.items.push_back({p.loc, en});
                drag_.active = true;
                drag_.controllerGrab = true;
                drag_.sourcePane = activePane_;
                RectF r = (p.focusIdx < (int)p.itemRects.size()) ? p.itemRects[p.focusIdx] : RectF{0,0,120,120};
                drag_.x.snap(r.x + r.w * 0.5f);
                drag_.y.snap(r.y + r.h * 0.5f);
                drag_.x.setCurve(0.22f, 0.75f);
                drag_.y.setCurve(0.22f, 0.75f);
                drag_.hoverPane = activePane_;
                drag_.hoverViewIdx = p.focusIdx;
                drag_.hoverSince = timeSec_;
                toast(tr("Grabbed — move focus, press A to drop, B to cancel"));
            }
        }
    } else {
        aHeldSince_ = -1;
        padAHeldMoved_ = false;
    }

    // A release completes a tap-to-open (if no grab happened).
    if ((padGetButtonsUp(&pad_) & HidNpadButton_A) && padPendingOpen_) {
        padPendingOpen_ = false;
        if (!drag_.active && padPendingPane_ == activePane_) {
            Pane& p = panes_[activePane_];
            if (!p.selecting && padPendingIdx_ == p.focusIdx && p.focusIdx >= 0 &&
                p.focusIdx < (int)p.view.size())
                openEntry(activePane_, p.focusIdx);
        }
    }

    // stick direction with repeat
    bool dirs[4] = {
        lst.y > 14000, lst.y < -14000, lst.x < -14000, lst.x > 14000 // up, down, left, right
    };
    const int di[4][2] = {{0,-1},{0,1},{-1,0},{1,0}};
    for (int i = 0; i < 4; i++) {
        if (dirs[i]) {
            if (!stickDirPrev_[i]) { stickRepT_[i] = 0; padMoveFocus(di[i][0], di[i][1]); }
            else {
                stickRepT_[i] += dt;
                float delay = stickRepT_[i] > 0.38f ? 0.09f : 1e9f;
                if (stickRepT_[i] >= delay) { stickRepT_[i] = 0; padMoveFocus(di[i][0], di[i][1]); }
            }
        }
        stickDirPrev_[i] = dirs[i];
    }
    // right stick scrolls active pane / sidebar
    if (std::abs(rst.y) > 8000) {
        float dy = -rst.y / 32767.0f;
        if (zone_ == Zone::Sidebar) sideScrollT_ = std::max(0.0f, sideScrollT_ - dy * 480.0f * dt);
        else {
            Pane& p = panes_[activePane_];
            float viewportH = (contentBottom_ - contentTop_) - lay::pathbarH;
            float maxS = std::max(0.0f, p.contentH - viewportH);
            p.scrollTarget = rubberizeScroll(p.scrollTarget - dy * 480.0f * dt, maxS);
            p.lastScrollInput = timeSec_;
        }
    }

    if (down & HidNpadButton_Up) padMoveFocus(0, -1);
    if (down & HidNpadButton_Down) padMoveFocus(0, 1);
    if (down & HidNpadButton_Left) padMoveFocus(-1, 0);
    if (down & HidNpadButton_Right) padMoveFocus(1, 0);

    padAction(down, dt);

    // divider adjustment with L/R while in divider zone uses stick already via padMoveFocus;
    // shoulders switch panes
    if (down & HidNpadButton_L) {
        activePane_ = std::max(0, activePane_ - 1);
        zone_ = Zone::Pane;
    }
    if (down & HidNpadButton_R) {
        activePane_ = std::min(splitCount_ - 1, activePane_ + 1);
        zone_ = Zone::Pane;
    }
    padDownPrev_ = down;
    padHeldPrev_ = held;
    (void)dt;
#else
    (void)dt;
#endif
}

void App::padAction(uint64_t down, float dt) {
    (void)dt;
#ifdef __SWITCH__
    if (drag_.active && drag_.controllerGrab) {
        // keep ghost centred on focus item / sidebar row
        if (zone_ == Zone::Pane) {
            Pane& p = panes_[activePane_];
            if (p.focusIdx >= 0 && p.focusIdx < (int)p.itemRects.size()) {
                const RectF& r = p.itemRects[p.focusIdx];
                drag_.x.target = r.x + r.w * 0.5f;
                drag_.y.target = r.y + r.h * 0.5f;
            }
            drag_.hoverPane = activePane_;
            drag_.hoverViewIdx = p.view.empty() ? -1 : p.focusIdx;
            drag_.hoverSideIdx = -1;
        } else if (zone_ == Zone::Sidebar) {
            if (sidebarFocus_ >= 0 && sidebarFocus_ < (int)sideRows_.size()) {
                const RectF& r = sideRows_[sidebarFocus_].rect;
                drag_.x.target = r.x + r.w * 0.5f;
                drag_.y.target = r.y + r.h * 0.5f;
            }
            drag_.hoverPane = -1;
            drag_.hoverSideIdx = sidebarFocus_;
        }
        if (down & HidNpadButton_A) {
            // avoid instant drop on the same press that started grab (A still held registers once via down edge after grab started next frame)
            dropDrag();
            return;
        }
        if (down & HidNpadButton_B) { cancelDrag(); toast(tr("Drag cancelled")); return; }
        return;
    }

    // Plus = quit (homebrew standard), always behind a confirmation.
    // (It used to open Settings, which surprised users.)
    if (down & HidNpadButton_Plus) {
        requestQuit();
        return;
    }
    if (down & HidNpadButton_Minus) {
        if (splitCount_ == 1) sidebarCollapsed_ = !sidebarCollapsed_;
        return;
    }

    if (down & HidNpadButton_B) {
        Pane& p = panes_[activePane_];
        if (zone_ == Zone::Pane) {
            if (p.selecting) enterSelecting(activePane_, false);
            else if (!p.histBack.empty()) goBack(activePane_);
            else if (splitCount_ == 1) zone_ = Zone::Sidebar;
        } else zone_ = Zone::Pane;
        return;
    }

    if (down & HidNpadButton_A) {
        if (zone_ == Zone::Pane) {
            Pane& p = panes_[activePane_];
            if (p.view.empty()) return;
            const Entry* e = entryAt(activePane_, p.focusIdx);
            if (!e) return;
            if (p.selecting) {
                if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path);
                if (p.selected.empty()) enterSelecting(activePane_, false);
                return;
            }
            // A tap opens on release; holding A for >=300ms grabs for drag
            // (handled in pollPad). Select the item now for visible feedback.
            p.selected.clear();
            p.selected.insert(e->path);
            padPendingOpen_ = true;
            padPendingPane_ = activePane_;
            padPendingIdx_ = p.focusIdx;
            return;
        } else if (zone_ == Zone::Sidebar) {
            activateSideRow(sidebarFocus_);
        } else if (zone_ == Zone::Header) {
            auto hb = headerBtnsForPane(activePane_);
            if (headerFocus_ >= 0 && headerFocus_ < (int)hb.size() && hb[headerFocus_].enabled)
                handleHeaderId(hb[headerFocus_].id, activePane_);
        } else if (zone_ == Zone::Toolbar) {
            if (toolbarFocus_ >= 0 && toolbarFocus_ < (int)toolbarBtns_.size() && toolbarBtns_[toolbarFocus_].enabled)
                handleToolbarId(toolbarBtns_[toolbarFocus_].id, activePane_);
        } else if (zone_ == Zone::Divider) {
            zone_ = Zone::Pane;
        }
        return;
    }

    if (down & HidNpadButton_Y) {
        if (zone_ == Zone::Pane) {
            Pane& p = panes_[activePane_];
            const Entry* e = entryAt(activePane_, p.focusIdx);
            if (e) {
                enterSelecting(activePane_, true);
                if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path);
                if (p.selected.empty()) enterSelecting(activePane_, false);
            }
        }
        return;
    }

    if (down & HidNpadButton_X) {
        if (zone_ == Zone::Pane) {
            Pane& p = panes_[activePane_];
            if (!p.view.empty() && p.focusIdx < (int)p.itemRects.size()) {
                const RectF& r = p.itemRects[p.focusIdx];
                openContextMenu(activePane_, p.focusIdx, r.x + r.w * 0.5f, r.y + r.h * 0.5f);
            }
        } else if (zone_ == Zone::Sidebar) {
            if (sidebarFocus_ >= 0 && sidebarFocus_ < (int)sideRows_.size()) {
                const SideRow& row = sideRows_[sidebarFocus_];
                if (row.connId >= 0) {
                    sheet_.payloadLoc.src = Src::Remote;
                    sheet_.payloadLoc.conn = row.connId;
                    sheet_.payloadLoc.path = "/";
                    openMenu(row.rect.x + 40, row.rect.y + row.rect.h * 0.5f, {
                        {"Edit Connection…", Icon::Gear, ActEditConnection, false, false},
                        {"Delete Connection", Icon::Trash, ActDeleteConnection, true, false},
                    });
                } else if (row.kind == SideRow::Nav) {
                    openMenu(row.rect.x + 40, row.rect.y + row.rect.h * 0.5f, {
                        {"Open", Icon::Folder, ActOpen, false, false},
                    });
                    sheet_.payloadLoc = row.loc;
                }
            }
        }
        return;
    }

    if (down & HidNpadButton_ZR) {
        Pane& p = panes_[activePane_];
        p.sortMode = (p.sortMode + 1) % 4;
        rebuildView(p);
        const char* names[] = {"Name", "Date", "Size", "Kind"};
        toast(trf("Sorted by %s", tr(names[p.sortMode])));
        persistPanes();
    }
    if (down & HidNpadButton_ZL) {
        Pane& p = panes_[activePane_];
        p.viewMode = p.viewMode == 0 ? 1 : 0;
        computePaneItems(p, paneContentW(activePane_));
        toast(p.viewMode == 0 ? "Grid view" : "List view");
    }
#else
    (void)down;
#endif
}

void App::padMoveFocus(int dx, int dy) {
    padAHeldMoved_ = true; // any focus movement cancels a pending A-hold grab/long-press
    if (drag_.active && drag_.controllerGrab) {
        // move context: pane focus or sidebar row
        if (zone_ == Zone::Sidebar) {
            if (dy != 0) {
                int step = dy > 0 ? 1 : -1;
                int i = sidebarFocus_;
                for (int tries = 0; tries < (int)sideRows_.size(); tries++) {
                    i += step;
                    if (i < 0 || i >= (int)sideRows_.size()) break;
                    if (sideRows_[i].kind == SideRow::Nav || sideRows_[i].kind == SideRow::TrashRow) { sidebarFocus_ = i; break; }
                }
            }
            if (dx < 0) zone_ = Zone::Pane;
            return;
        }
    }

    if (zone_ == Zone::Sheet) return;

    // Spatial entry helpers: entering a row lands on the enabled button
    // nearest the x you came from, instead of a stale index.
    auto nearestToolbar = [&](float cx) {
        float bestD = 1e9f;
        int best = -1;
        for (int i = 0; i < (int)toolbarBtns_.size(); i++) {
            if (!toolbarBtns_[i].enabled) continue;
            float d = std::fabs(toolbarBtns_[i].rect.x + toolbarBtns_[i].rect.w * 0.5f - cx);
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best >= 0) toolbarFocus_ = best;
    };
    auto nearestHeader = [&](float cx) {
        auto hb = headerBtnsForPane(activePane_);
        float bestD = 1e9f;
        int best = -1;
        for (int i = 0; i < (int)hb.size(); i++) {
            if (!hb[i].enabled) continue;
            float d = std::fabs(hb[i].rect.x + hb[i].rect.w * 0.5f - cx);
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best >= 0) headerFocus_ = best;
    };
    auto clampedToolbarCenter = [&]() -> float {
        if (toolbarFocus_ >= 0 && toolbarFocus_ < (int)toolbarBtns_.size())
            return toolbarBtns_[toolbarFocus_].rect.x + toolbarBtns_[toolbarFocus_].rect.w * 0.5f;
        return rend_.designW() * 0.5f;
    };

    if (zone_ == Zone::Divider) {
        if (dx != 0) {
            if (dividerFocus_ == 0) divider1_ = std::max(0.12f, std::min(0.88f, divider1_ + dx * 0.03f));
            else divider2_ = std::max(0.12f, std::min(0.88f, divider2_ + dx * 0.03f));
        }
        if (dy != 0) zone_ = Zone::Pane;
        return;
    }

    if (zone_ == Zone::Toolbar) {
        int n = (int)toolbarBtns_.size();
        if (n == 0) { zone_ = Zone::Pane; return; }
        toolbarFocus_ = std::max(0, std::min(toolbarFocus_, n - 1));
        if (dx != 0) {
            // Visual left-to-right walk (list is x-sorted); ends stay put.
            int i = toolbarFocus_;
            for (int tries = 0; tries < n; tries++) {
                i += dx > 0 ? 1 : -1;
                if (i < 0 || i >= n) break;
                if (toolbarBtns_[i].enabled) { toolbarFocus_ = i; break; }
            }
        }
        if (dy > 0) {
            float cx = clampedToolbarCenter();
            zone_ = Zone::Header;
            nearestHeader(cx);
        }
        return;
    }

    if (zone_ == Zone::Header) {
        auto hb = headerBtnsForPane(activePane_);
        if (hb.empty()) { zone_ = Zone::Pane; return; }
        headerFocus_ = std::max(0, std::min(headerFocus_, (int)hb.size() - 1));
        if (dx != 0) {
            int i = headerFocus_;
            for (int tries = 0; tries < (int)hb.size(); tries++) {
                i += dx > 0 ? 1 : -1;
                if (i < 0 || i >= (int)hb.size()) break;
                if (hb[i].enabled) { headerFocus_ = i; break; }
            }
        }
        if (dy < 0) {
            float cx = hb[headerFocus_].rect.x + hb[headerFocus_].rect.w * 0.5f;
            zone_ = Zone::Toolbar;
            nearestToolbar(cx);
        } else if (dy > 0) {
            zone_ = Zone::Pane;
        }
        return;
    }

    if (zone_ == Zone::Sidebar) {
        if (dx > 0) { zone_ = Zone::Pane; return; }
        if (dx < 0) { sidebarCollapsed_ = true; return; }
        if (dy != 0) {
            int step = dy > 0 ? 1 : -1;
            int i = sidebarFocus_;
            for (int tries = 0; tries < (int)sideRows_.size(); tries++) {
                i += step;
                if (i < 0 || i >= (int)sideRows_.size()) { zone_ = Zone::Pane; return; }
                if (sideRows_[i].kind != SideRow::SectionHead && sideRows_[i].kind != SideRow::Sep) { sidebarFocus_ = i; return; }
            }
        }
        return;
    }

    // Pane zone
    Pane& p = panes_[activePane_];
    if (p.view.empty()) {
        if (dx < 0 && splitCount_ == 1) zone_ = Zone::Sidebar;
        if (dy < 0) {
            float pcx = rend_.designW() * 0.5f;
            if (activePane_ >= 0 && activePane_ < (int)paneRects_.size())
                pcx = paneRects_[activePane_].x + paneRects_[activePane_].w * 0.5f;
            zone_ = Zone::Header;
            nearestHeader(pcx);
        }
        if (dx != 0 && splitCount_ > 1) {
            if (dx < 0 && activePane_ > 0) activePane_--;
            else if (dx > 0 && activePane_ < splitCount_ - 1) activePane_++;
            else if (dx < 0) { zone_ = Zone::Divider; dividerFocus_ = 0; }
        }
        return;
    }
    int cols = std::max(1, p.cols);
    int idx = p.focusIdx;
    int row = idx / cols, col = idx % cols;
    int rows = (int)p.view.size();
    if (dx < 0) {
        if (col == 0) {
            if (splitCount_ > 1) {
                if (activePane_ > 0) { activePane_--; }
                else { zone_ = Zone::Divider; dividerFocus_ = 0; }
            } else zone_ = Zone::Sidebar;
            return;
        }
        idx -= 1;
    } else if (dx > 0) {
        if (col == cols - 1 || idx + 1 >= rows) {
            if (splitCount_ > 1) {
                if (activePane_ < splitCount_ - 1) activePane_++;
                else { zone_ = Zone::Divider; dividerFocus_ = splitCount_ - 2; }
            }
            return;
        }
        idx += 1;
    } else if (dy < 0) {
        if (row == 0) {
            float cx = rend_.designW() * 0.5f;
            if (idx >= 0 && idx < (int)p.itemRects.size())
                cx = p.itemRects[idx].x + p.itemRects[idx].w * 0.5f;
            zone_ = Zone::Header;
            nearestHeader(cx);
            return;
        }
        idx -= cols;
    } else if (dy > 0) {
        int nidx = idx + cols;
        if (nidx >= rows) {
            // move to last item in column if possible
            int lastRowStart = ((rows - 1) / cols) * cols;
            int cand = lastRowStart + col;
            if (cand < rows && cand != idx) idx = cand;
            else return;
        } else idx = nidx;
    }
    p.focusIdx = std::max(0, std::min(idx, rows - 1));
    // ensure focused item visible
    if (p.focusIdx < (int)p.itemRects.size()) {
        float top = contentTop_ + lay::pathbarH;
        float bottom = contentBottom_;
        const RectF& r = p.itemRects[p.focusIdx];
        float ry = r.y;
        if (ry < top + p.scroll) p.scrollTarget = std::max(0.0f, ry - top);
        else if (ry + r.h > bottom + p.scroll) p.scrollTarget = ry + r.h - bottom;
    }
}

} // namespace fx
