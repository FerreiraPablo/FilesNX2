#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

// SDL event dispatch + keyboard actions.

static float dist2(float ax, float ay, float bx, float by) {
    float dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}
void App::onEvent(const SDL_Event& e) {
    float ds = rend_.scale();
    switch (e.type) {
        case SDL_QUIT:
            quit_ = true;
            break;
        case SDL_KEYDOWN: {
            lastInput_ = LastInput::Keyboard;
            if (e.key.repeat) break;
            // inline text field gets first claim
            if (inlineEdit_ && inlineTarget_) {
                SDL_Keycode k = e.key.keysym.sym;
                if (k == SDLK_ESCAPE) { inlineEdit_ = false; inlineTarget_ = nullptr; SDL_StopTextInput(); break; }
                if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { inlineEdit_ = false; inlineTarget_ = nullptr; SDL_StopTextInput(); break; }
                if (k == SDLK_BACKSPACE) {
                    if (!inlineTarget_->empty()) inlineTarget_->pop_back();
                    break;
                }
                if (k == SDLK_DELETE) { inlineTarget_->clear(); break; }
                break;
            }
            if (locked_) {
                SDL_Keycode k = e.key.keysym.sym;
                if (k >= SDLK_0 && k <= SDLK_9) { if (lockPin_.size() < 8) lockPin_ += (char)('0' + (k - SDLK_0)); lockErr.clear(); }
                else if (k == SDLK_BACKSPACE) { if (!lockPin_.empty()) lockPin_.pop_back(); }
                else if (k == SDLK_RETURN) {
                    if (store_.tryUnlock(lockPin_)) { locked_ = false; lockPin_.clear(); for (int i = 0; i < splitCount_; i++) refreshPane(i); }
                    else { lockErr = "Wrong PIN"; lockPin_.clear(); }
                } else if (k == SDLK_ESCAPE) { /* stay locked */ }
                break;
            }
            if (sheet_.kind != SheetNone) {
                SDL_Keycode k = e.key.keysym.sym;
                if (sheet_.closing) break;
                if (k == SDLK_ESCAPE) { if (sheet_.kind == SheetConflict) resolveConflict(2); else closeSheet(); break; }
                if (k == SDLK_UP) { sheet_.focusIdx = std::max(0, sheet_.focusIdx - 1); break; }
                if (k == SDLK_DOWN) { sheet_.focusIdx = std::min(std::max(0, sheetFocusableCount() - 1), sheet_.focusIdx + 1); break; }
                if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { sheetActivateFocused(); break; }
                if (inlineEdit_) break;
                break;
            }
            if (text_.open) {
                SDL_Keycode k = e.key.keysym.sym;
                if (text_.closing) break;
                if (k == SDLK_ESCAPE) closeTextViewer();
                else if (k == SDLK_UP) textScrollBy(-140);
                else if (k == SDLK_DOWN) textScrollBy(140);
                else if (k == SDLK_PAGEUP) textScrollBy(-500);
                else if (k == SDLK_PAGEDOWN) textScrollBy(500);
                else if (k == SDLK_HOME) text_.scrollT = 0;
                else if (k == SDLK_END) text_.scrollT = textMaxScroll();
                else if (k == SDLK_PLUS || k == SDLK_EQUALS) { if (text_.fontIdx < 3) { text_.fontIdx++; rewrapText(); } }
                else if (k == SDLK_MINUS) { if (text_.fontIdx > 0) { text_.fontIdx--; rewrapText(); } }
                break;
            }
            if (json_.open) {
                SDL_Keycode k = e.key.keysym.sym;
                if (json_.closing) break;
                if (k == SDLK_ESCAPE) requestCloseJson();
                else if (k == SDLK_UP) jsonScrollBy(-120);
                else if (k == SDLK_DOWN) jsonScrollBy(120);
                else if (k == SDLK_HOME) json_.scrollT = 0;
                else if (k == SDLK_END) json_.scrollT = jsonMaxScroll();
                break;
            }
            if (player_.open) {
                SDL_Keycode k = e.key.keysym.sym;
                if (player_.closing) break;
                if (k == SDLK_ESCAPE) closeAudioPlayer();
                else if (k == SDLK_SPACE || k == SDLK_RETURN) toggleAudioPlay();
                else if (k == SDLK_LEFT) audioSeek(audioPosition() - 10.0);
                else if (k == SDLK_RIGHT) audioSeek(audioPosition() + 10.0);
                else if (k == SDLK_UP) { player_.volume = std::min(1.0f, player_.volume + 0.1f); audioSetVolume(player_.volume); }
                else if (k == SDLK_DOWN) { player_.volume = std::max(0.0f, player_.volume - 0.1f); audioSetVolume(player_.volume); }
                break;
            }
            if (viewer_.open) {
                SDL_Keycode k = e.key.keysym.sym;
                if (viewer_.closing) break;
                if (k == SDLK_ESCAPE) { closeViewer(); }
                else if (k == SDLK_PLUS || k == SDLK_EQUALS) viewer_.zoomT = std::min(8.0f, viewer_.zoomT * 1.25f);
                else if (k == SDLK_MINUS) viewer_.zoomT = std::max(0.05f, viewer_.zoomT / 1.25f);
                else if (k == SDLK_r) viewerRotate(-1);
                else if (k == SDLK_c) viewer_.cropMode = !viewer_.cropMode;
                else if (k == SDLK_LEFT) viewer_.panXT += 60;
                else if (k == SDLK_RIGHT) viewer_.panXT -= 60;
                else if (k == SDLK_UP) viewer_.panYT += 60;
                else if (k == SDLK_DOWN) viewer_.panYT -= 60;
                break;
            }
            keyAction(e);
            break;
        }
        case SDL_TEXTINPUT: {
            if (inlineEdit_ && inlineTarget_) {
                if ((int)inlineTarget_->size() < inlineMax_) *inlineTarget_ += e.text.text;
            }
            break;
        }
        // SDL mouse events are intentionally ignored: HID mouse polling
        // (pollMouse) is authoritative with correct absolute coordinates on
        // this platform, while SDL's mouse coords are scaled incorrectly.
        case SDL_MOUSEMOTION:
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        case SDL_MOUSEWHEEL:
            break;
        case SDL_FINGERDOWN: {
            float x = e.tfinger.x * rend_.designW();
            float y = e.tfinger.y * rend_.designH();
            fingers_[e.tfinger.fingerId] = {x, y};
            lastInput_ = LastInput::Touch;
            if (player_.open) {
                if (fingers_.size() == 1) playerPointer(0, x, y);
            } else if (viewer_.open) {
                if (fingers_.size() == 2) {
                    auto it = fingers_.begin();
                    float x1 = it->second.first, y1 = it->second.second; ++it;
                    float x2 = it->second.first, y2 = it->second.second;
                    pinchD0_ = sqrtf(dist2(x1, y1, x2, y2));
                    pinchZoom0_ = viewer_.zoomT;
                    pinchMidX0_ = (x1 + x2) * 0.5f;
                    pinchMidY0_ = (y1 + y2) * 0.5f;
                } else if (fingers_.size() == 1) {
                    viewerPointer(0, x, y);
                }
            } else if (fingers_.size() == 1) {
                pointerDown(x, y, true, e.tfinger.fingerId, 1);
            }
            break;
        }
        case SDL_FINGERMOTION: {
            float x = e.tfinger.x * rend_.designW();
            float y = e.tfinger.y * rend_.designH();
            fingers_[e.tfinger.fingerId] = {x, y};
            lastInput_ = LastInput::Touch;
            if (player_.open) {
                if (fingers_.size() == 1) playerPointer(1, x, y);
            } else if (viewer_.open) {
                if (fingers_.size() == 2 && pinchD0_ > 1) {
                    auto it = fingers_.begin();
                    float x1 = it->second.first, y1 = it->second.second; ++it;
                    float x2 = it->second.first, y2 = it->second.second;
                    float d = sqrtf(dist2(x1, y1, x2, y2));
                    float mx = (x1 + x2) * 0.5f, my = (y1 + y2) * 0.5f;
                    float zOld = viewer_.zoomT;
                    float zNew = std::max(0.05f, std::min(12.0f, pinchZoom0_ * d / pinchD0_));
                    if (zOld > 0) {
                        // Anchor the image point under the pinch midpoint:
                        // zooming keeps that point under the fingers, and
                        // midpoint travel pans along.
                        float W = rend_.designW(), H = rend_.designH();
                        float cx = W * 0.5f, cy = (60.0f + (H - 44.0f)) * 0.5f;
                        float r = zNew / zOld;
                        viewer_.panXT = mx - cx - (mx - cx - viewer_.panXT) * r + (mx - pinchMidX0_);
                        viewer_.panYT = my - cy - (my - cy - viewer_.panYT) * r + (my - pinchMidY0_);
                        float availW = W - 32, availH = (H - 44.0f) - 60.0f - 16.0f;
                        if (viewer_.iw > 0 && viewer_.ih > 0) {
                            float base = std::min(availW / (float)viewer_.iw, availH / (float)viewer_.ih);
                            float limX = std::max(0.0f, (viewer_.iw * base * zNew - availW) * 0.5f) + 80;
                            float limY = std::max(0.0f, (viewer_.ih * base * zNew - availH) * 0.5f) + 80;
                            viewer_.panXT = std::max(-limX, std::min(limX, viewer_.panXT));
                            viewer_.panYT = std::max(-limY, std::min(limY, viewer_.panYT));
                        }
                    }
                    viewer_.zoomT = zNew;
                    pinchMidX0_ = mx; pinchMidY0_ = my;
                } else if (fingers_.size() == 1) {
                    viewerPointer(1, x, y);
                }
            } else if (ptr_.down && ptr_.touch && e.tfinger.fingerId == ptr_.id) {
                pointerMove(x, y);
            }
            mouseX_ = x; mouseY_ = y;
            break;
        }
        case SDL_FINGERUP: {
            float x = e.tfinger.x * rend_.designW();
            float y = e.tfinger.y * rend_.designH();
            fingers_.erase(e.tfinger.fingerId);
            if (player_.open) {
                playerPointer(2, x, y);
                if (fingers_.empty()) pinchD0_ = 0;
            } else if (viewer_.open) {
                viewerPointer(2, x, y);
                if (fingers_.empty()) pinchD0_ = 0;
            } else if (ptr_.down && ptr_.touch && e.tfinger.fingerId == ptr_.id) {
                pointerUp(x, y, true, e.tfinger.fingerId, 1);
            }
            break;
        }
        default:
            break;
    }
}

bool App::keyAction(const SDL_Event& e) {
    SDL_Keycode k = e.key.keysym.sym;
    SDL_Keymod mod = SDL_GetModState();
    bool ctrl = (mod & KMOD_CTRL) != 0;
    int ap = activePane_;
    Pane& p = panes_[ap];

    if (k == SDLK_TAB) {
        if (zone_ == Zone::Pane) {
            zone_ = Zone::Header;
            auto hb = headerBtnsForPane(ap);
            float pcx = rend_.designW() * 0.5f;
            if (ap >= 0 && ap < (int)paneRects_.size())
                pcx = paneRects_[ap].x + paneRects_[ap].w * 0.5f;
            float bestD = 1e9f;
            for (int i = 0; i < (int)hb.size(); i++) {
                if (!hb[i].enabled) continue;
                float d = std::fabs(hb[i].rect.x + hb[i].rect.w * 0.5f - pcx);
                if (d < bestD) { bestD = d; headerFocus_ = i; }
            }
        } else if (zone_ == Zone::Header) {
            auto hb = headerBtnsForPane(ap);
            float cx = rend_.designW() * 0.5f;
            if (headerFocus_ >= 0 && headerFocus_ < (int)hb.size())
                cx = hb[headerFocus_].rect.x + hb[headerFocus_].rect.w * 0.5f;
            zone_ = Zone::Toolbar;
            float bestD = 1e9f;
            for (int i = 0; i < (int)toolbarBtns_.size(); i++) {
                if (!toolbarBtns_[i].enabled) continue;
                float d = std::fabs(toolbarBtns_[i].rect.x + toolbarBtns_[i].rect.w * 0.5f - cx);
                if (d < bestD) { bestD = d; toolbarFocus_ = i; }
            }
        } else if (zone_ == Zone::Toolbar) {
            zone_ = splitCount_ > 1 ? Zone::Pane : Zone::Sidebar;
        } else {
            zone_ = Zone::Pane;
        }
        return true;
    }
    if (ctrl) {
        if (k == SDLK_a) { doMenuAction(ActSelectAll, ap, p.focusIdx); return true; }
        if (k == SDLK_c) { doMenuAction(ActCopy, ap, p.focusIdx); return true; }
        if (k == SDLK_x) { doMenuAction(ActCut, ap, p.focusIdx); return true; }
        if (k == SDLK_v) { pasteClipboard(ap); return true; }
        if (k == SDLK_n) { newFolderIn(ap); return true; }
        if (k == SDLK_f) { handleHeaderId("search", ap); return true; }
        if (k == SDLK_1) { handleToolbarId("split1", ap); return true; }
        if (k == SDLK_2) { handleToolbarId("split2", ap); return true; }
        if (k == SDLK_3) { handleToolbarId("split3", ap); return true; }
        if (k == SDLK_l) { p.viewMode = p.viewMode == 0 ? 1 : 0; computePaneItems(p, paneContentW(ap)); return true; }
        if (k == SDLK_q) { requestQuit(); return true; }
        return true;
    }
    switch (k) {
        case SDLK_LEFT: padMoveFocus(-1, 0); return true;
        case SDLK_RIGHT: padMoveFocus(1, 0); return true;
        case SDLK_UP: padMoveFocus(0, -1); return true;
        case SDLK_DOWN: padMoveFocus(0, 1); return true;
        case SDLK_RETURN: case SDLK_KP_ENTER:
            if (zone_ == Zone::Pane && !p.view.empty()) {
                if (p.selecting) { // toggle focused
                    const Entry* en = entryAt(ap, p.focusIdx);
                    if (en) { if (p.selected.count(en->path)) p.selected.erase(en->path); else p.selected.insert(en->path); }
                    if (p.selected.empty()) enterSelecting(ap, false);
                } else openEntry(ap, p.focusIdx);
            } else if (zone_ == Zone::Sidebar) activateSideRow(sidebarFocus_);
            else if (zone_ == Zone::Header) {
                auto hb = headerBtnsForPane(ap);
                if (headerFocus_ >= 0 && headerFocus_ < (int)hb.size() && hb[headerFocus_].enabled)
                    handleHeaderId(hb[headerFocus_].id, ap);
            }
            else if (zone_ == Zone::Toolbar) {
                if (toolbarFocus_ >= 0 && toolbarFocus_ < (int)toolbarBtns_.size())
                    handleToolbarId(toolbarBtns_[toolbarFocus_].id, ap);
            }
            return true;
        case SDLK_SPACE:
            if (zone_ == Zone::Pane) {
                const Entry* en = entryAt(ap, p.focusIdx);
                if (en && !p.view.empty()) {
                    enterSelecting(ap, true);
                    if (p.selected.count(en->path)) p.selected.erase(en->path); else p.selected.insert(en->path);
                    if (p.selected.empty()) enterSelecting(ap, false);
                }
            }
            return true;
        case SDLK_ESCAPE:
            if (p.selecting) enterSelecting(ap, false);
            else if (zone_ != Zone::Pane) zone_ = Zone::Pane;
            else goBack(ap);
            return true;
        case SDLK_BACKSPACE:
            if (zone_ == Zone::Pane) {
                Loc parent = parentLocOf(p.loc);
                if (!(parent == p.loc)) navigate(ap, parent, true, false);
            }
            return true;
        case SDLK_F2:
            renameEntry(ap, p.focusIdx);
            return true;
        case SDLK_MENU:
            if (!p.view.empty()) {
                const RectF& r = p.itemRects[std::min(p.focusIdx, (int)p.itemRects.size() - 1)];
                openContextMenu(ap, p.focusIdx, r.x + r.w * 0.5f, r.y + r.h * 0.5f);
            }
            return true;
        default:
            if (k == SDLK_DELETE) {
                auto sel = selectedEntries(ap);
                if (sel.empty()) {
                    const Entry* en = entryAt(ap, p.focusIdx);
                    if (en) sel.push_back(*en);
                }
                if (!sel.empty()) requestDelete(p.loc, sel, p.loc.src == Src::Trash);
                return true;
            }
            break;
    }
    return false;
}

} // namespace fx
