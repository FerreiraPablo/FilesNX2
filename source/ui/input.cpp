#include "app.h"
#include "audio.h"
#include "i18n.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fx {

Loc App::parentLocOf(const Loc& l) const {
    if (l.src == Src::Local) {
        Loc out = l;
        string parent = dirNameOf(l.path);
        if (parent.empty() || parent == "sdmc:") parent = "sdmc:/";
        out.path = parent;
        return out;
    }
    if (l.src == Src::Remote) {
        Loc out = l;
        string parent = dirNameOf(l.path);
        if (parent.empty()) parent = "/";
        out.path = parent;
        return out;
    }
    return l;
}

static float dist2(float ax, float ay, float bx, float by) {
    float dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

int App::paneAt(float x, float y) const {
    if (y < contentTop_ || y > contentBottom_) return -1;
    for (int i = 0; i < splitCount_ && i < (int)paneRects_.size(); i++) {
        const auto& r = paneRects_[i];
        if (x >= r.x && x < r.x + r.w) return i;
    }
    return -1;
}

int App::viewIdxAt(int pane, float x, float y) const {
    if (pane < 0 || pane >= (int)panes_.size()) return -1;
    const Pane& p = panes_[pane];
    for (int i = 0; i < (int)p.itemRects.size(); i++) {
        const RectF& r = p.itemRects[i];
        float ax = r.x, ay = r.y; // itemRects stored in absolute design coords (see computePaneItems)
        if (x >= ax && x < ax + r.w && y >= ay && y < ay + r.h) return i;
    }
    return -1;
}

int App::viewIdxAtThumb(int pane, float x, float y) const {
    int vi = viewIdxAt(pane, x, y);
    if (vi < 0) return -1;
    const Pane& p = panes_[pane];
    const RectF& r = p.itemRects[vi];
    if (p.viewMode == 0) {
        // grid: thumbnail zone only (labels/padding below count as empty)
        float thumbH = r.h - 46;
        if (x >= r.x + sp::s8 && x < r.x + r.w - sp::s8 && y >= r.y + sp::s4 && y < r.y + sp::s4 + thumbH)
            return vi;
        return -1;
    }
    // list: icon box only
    float iconX = r.x + sp::s12 + (p.selecting ? 36 : 0);
    if (x >= iconX && x < iconX + 44 && y >= r.y + 6 && y < r.y + r.h - 6)
        return vi;
    return -1;
}

// ---------------- events ----------------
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
                if (k == SDLK_ESCAPE) { closeSheet(); break; }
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

// ---------------- pointer ----------------
void App::pointerDown(float x, float y, bool touch, int id, int button) {
    lastInput_ = touch ? LastInput::Touch : LastInput::Mouse;
    // locked overlay: digits handled by drawLock hit areas computed there; store click
    if (locked_) {
        sheetClickX_ = x; sheetClickY_ = y; sheetClickQueued_ = true;
        return;
    }
    if (sheet_.kind != SheetNone) {
        sheetClickX_ = x; sheetClickY_ = y; sheetClickQueued_ = true;
        zone_ = Zone::Sheet;
        return;
    }
    if (player_.open) {
        if (player_.closing) return;
        if (!touch) {
            ptr_.down = true; ptr_.touch = false; ptr_.id = id;
            ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
            playerPointer(0, x, y);
        }
        return;
    }
    if (viewer_.open) {
        if (viewer_.closing) return;
        if (!touch) {
            ptr_.down = true; ptr_.touch = false; ptr_.id = id;
            ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
            viewerPointer(0, x, y);
        }
        return;
    }
    if (text_.open) {
        if (text_.closing) return;
        if (text_.backRect.contains(x, y)) { closeTextViewer(); return; }
        if (text_.fontMinusRect.contains(x, y)) { if (text_.fontIdx > 0) { text_.fontIdx--; rewrapText(); } return; }
        if (text_.fontPlusRect.contains(x, y)) { if (text_.fontIdx < 3) { text_.fontIdx++; rewrapText(); } return; }
        ptr_.down = true; ptr_.touch = touch; ptr_.id = id;
        ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y; ptr_.t0 = timeSec_;
        text_.dragging = true;
        return;
    }
    if (json_.open) {
        if (json_.closing) return;
        if (json_.backRect.contains(x, y)) { requestCloseJson(); return; }
        if (json_.saveRect.contains(x, y)) { if (json_.dirty) jsonSave(); return; }
        ptr_.down = true; ptr_.touch = touch; ptr_.id = id;
        ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y; ptr_.t0 = timeSec_;
        json_.dragging = true;
        json_.dragStartY = y;
        json_.dragStartScroll = json_.scrollT;
        json_.dragMoved = false;
        return;
    }
    if (drag_.active) return; // second pointer ignored during drag

    // toast action buttons
    for (auto& tr : toastRects_) {
        if (tr.first.contains(x, y)) {
            if (tr.second == 9201) {
                bool any = false;
                for (auto& it : lastDeletedItems_) {
                    string err;
                    // entry.path for a trashed local item is unknown until job runs; restore by sidecar scan:
                    // find trash item whose original == it.path
                    vector<Entry> bin; string e2;
                    if (trashList(store_.trashDir(), bin, e2)) {
                        for (auto& b : bin) {
                            TrashMetaInfo meta;
                            if (trashReadMeta(store_.trashDir(), b.path, meta) && meta.originalPath == it.path) {
                                if (trashRestore(store_.trashDir(), b.path, err)) any = true;
                            }
                        }
                    }
                }
                toast(any ? fx::tr("Restored") : fx::tr("Undo is no longer available"));
                refreshPane(activePane_);
            }
            return;
        }
    }

    float sideW = sidebarXS_.x;
    bool inSidebar = splitCount_ == 1 && x < sideW;
    float toolbarBottom = lay::toolbarH;

    // toolbar
    if (y < toolbarBottom) {
        zone_ = Zone::Toolbar;
        for (int i = 0; i < (int)toolbarBtns_.size(); i++) {
            if (toolbarBtns_[i].rect.contains(x, y)) {
                toolbarFocus_ = i;
                if (toolbarBtns_[i].enabled) handleToolbarId(toolbarBtns_[i].id, activePane_);
                return;
            }
        }
        return;
    }

    // sidebar
    if (inSidebar && y >= toolbarBottom) {
        zone_ = Zone::Sidebar;
        for (int i = 0; i < (int)sideRows_.size(); i++) {
            if (sideRows_[i].rect.contains(x, y)) {
                sidebarFocus_ = i;
                if (button == 3) { // right click on ftp row -> menu
                    if (sideRows_[i].connId >= 0) {
                        sheet_.payloadLoc.src = Src::Remote;
                        sheet_.payloadLoc.conn = sideRows_[i].connId;
                        sheet_.payloadLoc.path = "/";
                        openMenu(x, y, {
                            {"Edit Connection…", Icon::Gear, ActEditConnection, false, false},
                            {"Delete Connection", Icon::Trash, ActDeleteConnection, true, false},
                        });
                    }
                } else if (button == 1) {
                    activateSideRow(i);
                }
                return;
            }
        }
        return;
    }

    // divider hit?
    if (splitCount_ > 1) {
        for (int di = 0; di < splitCount_ - 1; di++) {
            float dx = paneRects_[di].x + paneRects_[di].w;
            float hitTol = touch ? 20.0f : 12.0f;
            if (std::abs(x - dx) <= hitTol && y >= contentTop_ && y <= contentBottom_) {
                zone_ = Zone::Divider;
                dividerFocus_ = di;
                dividerDragIdx_ = di;
                dividerDown_ = true;
                dividerStartX_ = x;
                dividerStartRatio_ = di == 0 ? divider1_ : divider2_;
                ptr_.down = true; ptr_.id = id; ptr_.touch = touch;
                ptr_.x = ptr_.sx = x; ptr_.y = ptr_.sy = y;
                return;
            }
        }
    }

    // pathbar / header buttons of a pane
    if (y >= contentTop_ && y < contentTop_ + lay::pathbarH) {
        int pi = paneAt(x, y);
        if (pi >= 0) {
            activePane_ = pi;
            zone_ = Zone::Pane;
            // header buttons first
            for (auto& hb : headerBtns_) {
                if (hb.pane == pi && hb.rect.contains(x, y)) {
                    handleHeaderId(hb.id, pi);
                    return;
                }
            }
            // path segments (indices stored per pane)
            if (pi < (int)pathSegs_.size()) {
                auto& segs = pathSegs_[pi];
                for (auto& sg : segs) {
                    if (sg.first.contains(x, y)) {
                        navigate(pi, sg.second);
                        return;
                    }
                }
            }
            // Only an empty part of the URL field opens manual editing.
            // Taps on the bar outside the field (or on a segment, handled
            // above) must not summon the keyboard.
            if (pi < (int)pathFields_.size() && pathFields_[pi].contains(x, y)) {
                Pane& p = panes_[pi];
                if (!p.search.empty()) handleHeaderId("search", pi);
                else searchPathEdit(pi);
            }
            return;
        }
    }

    // floating header buttons (retry / clear-search / selection chip)
    for (auto& hb : headerBtns_) {
        if (hb.rect.contains(x, y)) {
            handleHeaderId(hb.id, hb.pane >= 0 ? hb.pane : activePane_);
            return;
        }
    }

    // pane content
    int pi = paneAt(x, y);
    if (pi < 0) return;
    activePane_ = pi;
    zone_ = Zone::Pane;
    Pane& p = panes_[pi];
    int vi = viewIdxAt(pi, x, y);
    // Touch: only the thumbnail/icon zone counts as an item hit for drags;
    // starting a drag on labels/padding/gaps scrolls (or rubber-bands after
    // long-press) even in dense folders. A tap (no drag) anywhere on the
    // cell still activates it (recorded in tapViewIdx).
    ptr_.tapViewIdx = -1;
    if (touch && vi >= 0 && viewIdxAtThumb(pi, x, y) < 0) {
        const Entry* under = entryAt(pi, vi);
        bool underSelected = under && p.selected.count(under->path) > 0;
        if (!underSelected) {
            // Drag from label/padding scrolls; a tap there still activates
            // the cell (tapViewIdx). Dragging a *selected* item from anywhere
            // on its cell picks up the whole selection group.
            ptr_.tapViewIdx = vi;
            vi = -1;
        }
    }

    ptr_.down = true;
    ptr_.id = id;
    ptr_.touch = touch;
    ptr_.x = ptr_.sx = ptr_.lx = x;
    ptr_.y = ptr_.sy = ptr_.ly = y;
    ptr_.t0 = timeSec_;
    ptr_.longPressed = false;
    ptr_.moved = false;
    ptr_.candidateDrag = false;
    ptr_.rubber = false;
    ptr_.rubberCandidate = false;
    ptr_.downPane = pi;
    ptr_.downViewIdx = vi;
    ptr_.downButton = button;
    ptr_.ctrlHeld = (SDL_GetModState() & KMOD_CTRL) != 0;
    ptr_.shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;

    if (button == 3) { // right click
        openContextMenu(pi, vi, x, y);
        ptr_.down = false;
        return;
    }

    if (vi >= 0) {
        p.focusIdx = vi;
        const Entry* e = entryAt(pi, vi);
        if (!e) return;
        if (ptr_.ctrlHeld) {
            if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path);
            enterSelecting(pi, true);
            ptr_.candidateDrag = true;
        } else if (ptr_.shiftHeld && !p.selected.empty()) {
            // range from nearest selected index to vi
            int anchor = vi;
            for (int i = 0; i < (int)p.view.size(); i++) {
                const Entry* ae = entryAt(pi, i);
                if (ae && p.selected.count(ae->path) && std::abs(i - vi) < std::abs(anchor - vi)) anchor = i;
            }
            int lo = std::min(anchor, vi), hi = std::max(anchor, vi);
            for (int i = lo; i <= hi; i++) {
                const Entry* re = entryAt(pi, i);
                if (re) p.selected.insert(re->path);
            }
            ptr_.candidateDrag = true;
        } else if (p.selecting) {
            // Do NOT toggle on press: a press that turns into a drag must
            // keep the whole selection group. Toggle happens on tap-release.
            ptr_.candidateDrag = true;
        } else {
            // normal: mouse selects, touch waits for tap/drag/long-press
            if (!touch) {
                bool wasSel = p.selected.count(e->path) > 0 && p.selected.size() == 1;
                if (!wasSel) { p.selected.clear(); p.selected.insert(e->path); }
            }
            ptr_.candidateDrag = true;
        }
        // double-click / double-tap open (mouse): check timing
        if (!touch && button == 1) {
            if (ptr_.lastClickPane == pi && ptr_.lastClickIdx == vi &&
                timeSec_ - ptr_.lastClickT < 0.4) {
                ptr_.lastClickT = 0;
                openEntry(pi, vi);
                ptr_.down = false;
            } else {
                ptr_.lastClickPane = pi; ptr_.lastClickIdx = vi; ptr_.lastClickT = timeSec_;
            }
        }
    } else {
        // empty space: rubber-band candidate. Touch: plain drag scrolls the
        // view; rubber band only after long-press (see pointerMove).
        ptr_.rubberCandidate = true;
        ptr_.rubberPane = pi;
        ptr_.rbX0 = x; ptr_.rbY0 = y; ptr_.rbX1 = x; ptr_.rbY1 = y;
        ptr_.rbBase = p.selected;
        ptr_.scrollStart = p.scrollTarget;
    }
}

void App::pointerMove(float x, float y) {
    if (!ptr_.down) return;
    if (player_.open && !ptr_.touch) {
        playerPointer(1, x, y);
        ptr_.x = x; ptr_.y = y;
        return;
    }
    if (viewer_.open && !ptr_.touch) {
        viewerPointer(1, x, y);
        ptr_.x = x; ptr_.y = y;
        return;
    }
    if (text_.open && ptr_.down) {
        textScrollBy(-(y - ptr_.y));
        ptr_.y = y;
        return;
    }
    if (json_.open && ptr_.down) {
        if (std::abs(y - json_.dragStartY) > 10) json_.dragMoved = true;
        float ns = json_.dragStartScroll - (y - json_.dragStartY);
        json_.scrollT = std::max(0.0f, std::min(jsonMaxScroll(), ns));
        ptr_.y = y;
        return;
    }
    float dx = x - ptr_.sx, dy = y - ptr_.sy;
    float d2 = dx * dx + dy * dy;
    if (d2 > 10 * 10) ptr_.moved = true;
    ptr_.x = x; ptr_.y = y;

    // divider drag
    if (dividerDown_ && dividerDragIdx_ >= 0) {
        float areaX = paneRects_[0].x;
        float areaW = paneRects_[splitCount_ - 1].x + paneRects_[splitCount_ - 1].w - areaX;
        if (areaW > 0) {
            float ratio = (x - areaX) / areaW;
            // convert global ratio to per-divider stored ratio approximately:
            // divider1 is fraction of total split width for 2 panes; for 3 panes both are fractions of total.
            ratio = std::max(0.12f, std::min(0.88f, ratio));
            if (dividerDragIdx_ == 0) divider1_ = ratio;
            else divider2_ = ratio;
        }
        return;
    }

    // rubber band (touch: only after long-press; plain touch-drag scrolls)
    if (ptr_.rubberCandidate && ptr_.downPane >= 0) {
        int rpi = ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane;
        if (ptr_.touch && !ptr_.longPressed) {
            Pane& rp = panes_[rpi];
            float viewportH = (contentBottom_ - contentTop_) - lay::pathbarH;
            float maxS = std::max(0.0f, rp.contentH - viewportH);
            rp.scrollTarget = rubberizeScroll(ptr_.scrollStart - (y - ptr_.sy), maxS);
            rp.lastScrollInput = timeSec_;
            return;
        }
        if (!ptr_.rubber && d2 > 8 * 8) {
            ptr_.rubber = true;
            enterSelecting(ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane, true);
        }
        if (ptr_.rubber) {
            ptr_.rbX1 = x; ptr_.rbY1 = y;
            int pi = ptr_.rubberPane >= 0 ? ptr_.rubberPane : ptr_.downPane;
            Pane& p = panes_[pi];
            float rx0 = std::min(ptr_.rbX0, ptr_.rbX1), rx1 = std::max(ptr_.rbX0, ptr_.rbX1);
            float ry0 = std::min(ptr_.rbY0, ptr_.rbY1), ry1 = std::max(ptr_.rbY0, ptr_.rbY1);
            p.selected = ptr_.rbBase;
            for (int i = 0; i < (int)p.itemRects.size(); i++) {
                const RectF& r = p.itemRects[i];
                if (r.x < rx1 && r.x + r.w > rx0 && r.y < ry1 && r.y + r.h > ry0) {
                    const Entry* e = entryAt(pi, i);
                    if (e) p.selected.insert(e->path);
                }
            }
        }
        return;
    }

    // item drag start
    if (ptr_.candidateDrag && !drag_.active && d2 > 14 * 14 && ptr_.downViewIdx >= 0) {
        startDragIfNeeded(x, y);
    }
    if (drag_.active) {
        drag_.x.target = x - drag_.grabDX;
        drag_.y.target = y - drag_.grabDY;
    }
}

void App::pointerUp(float x, float y, bool touch, int id, int button) {
    if (player_.open) { if (!touch) { playerPointer(2, x, y); ptr_.down = false; } return; }
    if (viewer_.open) { if (!touch) { viewerPointer(2, x, y); ptr_.down = false; } return; }
    if (text_.open) { ptr_.down = false; text_.dragging = false; return; }
    if (json_.open) {
        bool wasDown = ptr_.down;
        ptr_.down = false;
        json_.dragging = false;
        if (wasDown && !json_.dragMoved && sheet_.kind == SheetNone) {
            float firstRowY = 56.0f + 12.0f - json_.scroll;
            int idx = (int)floorf((y - firstRowY) / 40.0f);
            jsonActivateRow(idx);
        }
        return;
    }
    if (locked_ || sheet_.kind != SheetNone) return;
    if (!ptr_.down) return;
    if (touch && ptr_.id != id) return;

    bool wasDivider = dividerDown_;
    dividerDown_ = false;
    dividerDragIdx_ = -1;
    if (wasDivider) {
        persistPanes();
        ptr_.down = false;
        return;
    }

    if (drag_.active) {
        dropDrag();
        ptr_.down = false;
        return;
    }

    // Tap on empty area (no rubber-band drag) clears the pane selection.
    if (ptr_.downPane >= 0 && ptr_.downViewIdx < 0 && ptr_.tapViewIdx < 0 && ptr_.rubberCandidate && !ptr_.rubber && !ptr_.moved) {
        Pane& p = panes_[ptr_.downPane];
        if (!p.selected.empty() || p.selecting) {
            p.selected.clear();
            enterSelecting(ptr_.downPane, false);
        }
        ptr_.lastClickT = 0; // empty tap also resets any pending double-tap
        ptr_.down = false;
        ptr_.rubberCandidate = false;
        ptr_.downPane = -1;
        return;
    }

    // Mouse tap in selecting mode toggles the item (press alone must not,
    // or dragging a selected group would deselect the grabbed item first).
    if (!touch && ptr_.downPane >= 0 && ptr_.downViewIdx >= 0 && !ptr_.moved && !drag_.active) {
        Pane& p = panes_[ptr_.downPane];
        if (p.selecting && !ptr_.ctrlHeld && !ptr_.shiftHeld) {
            const Entry* e = entryAt(ptr_.downPane, ptr_.downViewIdx);
            if (e) {
                if (p.selected.count(e->path)) p.selected.erase(e->path);
                else p.selected.insert(e->path);
            }
        }
    }

    // Tap (touch): opens directly, or — with the double-tap setting (the
    // default, mirroring mouse click-to-select / double-click-to-open) —
    // first tap selects/focuses, second tap within 0.4s on the same item
    // opens it. In selecting mode a tap toggles selection as before.
    int tapIdx = ptr_.downViewIdx >= 0 ? ptr_.downViewIdx : ptr_.tapViewIdx;
    if (touch && ptr_.downPane >= 0 && tapIdx >= 0 && !ptr_.moved && !ptr_.rubber && !ptr_.longPressed) {
        int pi = ptr_.downPane, vi = tapIdx;
        double dt = timeSec_ - ptr_.t0;
        Pane& p = panes_[pi];
        if (dt < 0.35) {
            if (p.selecting) {
                const Entry* e = entryAt(pi, vi);
                if (e) { if (p.selected.count(e->path)) p.selected.erase(e->path); else p.selected.insert(e->path); }
            } else if (store_.settings.openDoubleTap) {
                bool dbl = ptr_.lastClickPane == pi && ptr_.lastClickIdx == vi &&
                           timeSec_ - ptr_.lastClickT < 0.5;
                if (dbl) {
                    ptr_.lastClickT = 0;
                    openEntry(pi, vi);
                } else {
                    ptr_.lastClickPane = pi; ptr_.lastClickIdx = vi; ptr_.lastClickT = timeSec_;
                    const Entry* e = entryAt(pi, vi);
                    p.focusIdx = vi;
                    if (e && !e->path.empty()) { p.selected.clear(); p.selected.insert(e->path); }
                }
            } else {
                openEntry(pi, vi);
            }
        }
    }

    ptr_.down = false;
    ptr_.candidateDrag = false;
    ptr_.rubber = false;
    ptr_.rubberCandidate = false;
    ptr_.downPane = -1;
    ptr_.downViewIdx = -1;
}

void App::pointerWheel(float dy) {
    if (player_.open) { audioSeek(audioPosition() + (dy > 0 ? 10.0 : -10.0)); return; }
    if (sheet_.kind == SheetNone && text_.open) { textScrollBy(-dy * 90.0f); return; }
    if (sheet_.kind == SheetNone && json_.open) { jsonScrollBy(-dy * 90.0f); return; }
    if (sheet_.kind != SheetNone || viewer_.open || locked_) {
        if (viewer_.open) viewer_.zoomT = std::max(0.05f, std::min(12.0f, viewer_.zoomT * (dy > 0 ? 1.15f : 0.87f)));
        return;
    }
    float x = mouseX_, y = mouseY_;
    if (splitCount_ == 1 && x < sidebarXS_.x) {
        sideScrollT_ -= dy * 48;
        sideScrollT_ = std::max(0.0f, sideScrollT_);
        return;
    }
    int pi = paneAt(x, y);
    if (pi < 0) pi = activePane_;
    Pane& p = panes_[pi];
    float step = dy * 90.0f;
    float maxScroll = std::max(0.0f, p.contentH - (contentBottom_ - contentTop_ - lay::pathbarH));
    p.scrollTarget = rubberizeScroll(p.scrollTarget - step, maxScroll);
    p.lastScrollInput = timeSec_;
}

// ---------------- drag & drop ----------------
void App::startDragIfNeeded(float x, float y) {
    int pi = ptr_.downPane, vi = ptr_.downViewIdx;
    if (pi < 0 || vi < 0) return;
    Pane& p = panes_[pi];
    const Entry* e = entryAt(pi, vi);
    if (!e) return;
    if (!p.selected.count(e->path)) {
        p.selected.clear();
        p.selected.insert(e->path);
    }
    drag_.items.clear();
    for (auto& en : selectedEntries(pi)) drag_.items.push_back({p.loc, en});
    if (drag_.items.empty()) drag_.items.push_back({p.loc, *e});
    drag_.active = true;
    drag_.controllerGrab = false;
    drag_.sourcePane = pi;
    RectF r = (vi < (int)p.itemRects.size()) ? p.itemRects[vi] : RectF{x, y, 0, 0};
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    drag_.grabDX = x - cx;
    drag_.grabDY = y - cy;
    drag_.x.snap(cx);
    drag_.y.snap(cy);
    drag_.x.setCurve(0.22f, 0.75f);
    drag_.y.setCurve(0.22f, 0.75f);
    drag_.hoverPane = -1; drag_.hoverViewIdx = -1; drag_.hoverSideIdx = -1;
    lastInput_ = ptr_.touch ? LastInput::Touch : LastInput::Mouse;
}

void App::updateDragHover() {
    if (!drag_.active) return;
    float x = drag_.x.x, y = drag_.y.x;
    float px = drag_.controllerGrab ? x : ptr_.x;
    float py = drag_.controllerGrab ? y : ptr_.y;
    if (drag_.controllerGrab) {
        px = x; py = y;
    } else {
        px = ptr_.x; py = ptr_.y;
    }
    int newPane = -1, newVi = -1, newSide = -1;

    float sideW = sidebarXS_.x;
    if (splitCount_ == 1 && px < sideW && py >= lay::toolbarH) {
        for (int i = 0; i < (int)sideRows_.size(); i++) {
            if (sideRows_[i].rect.contains(px, py)) { newSide = i; break; }
        }
    } else {
        int pi = paneAt(px, py);
        if (pi >= 0) {
            newPane = pi;
            newVi = viewIdxAt(pi, px, py);
        }
    }
    if (newPane != drag_.hoverPane || newVi != drag_.hoverViewIdx || newSide != drag_.hoverSideIdx) {
        drag_.hoverPane = newPane;
        drag_.hoverViewIdx = newVi;
        drag_.hoverSideIdx = newSide;
        drag_.hoverSince = timeSec_;
    }
    (void)x; (void)y;
}

void App::cancelDrag() {
    drag_.active = false;
    drag_.items.clear();
    drag_.controllerGrab = false;
    drag_.hoverPane = drag_.hoverViewIdx = drag_.hoverSideIdx = -1;
}

void App::dropDrag() {
    if (!drag_.active || drag_.items.empty()) { cancelDrag(); return; }
    Loc srcLoc = drag_.items[0].src;
    int srcPane = drag_.sourcePane;
    std::vector<Entry> items;
    for (auto& di : drag_.items) items.push_back(di.entry);

    // sidebar targets
    if (drag_.hoverSideIdx >= 0 && drag_.hoverSideIdx < (int)sideRows_.size()) {
        const SideRow& row = sideRows_[drag_.hoverSideIdx];
        if (row.kind == SideRow::TrashRow) {
            drag_.active = false;
            bool permanent = srcLoc.src != Src::Local;
            requestDelete(srcLoc, items, permanent);
            drag_.items.clear();
            return;
        }
        if (row.kind == SideRow::Nav) {
            Loc dst = row.loc;
            if (dst.src == Src::Trash) {
                drag_.active = false;
                requestDelete(srcLoc, items, srcLoc.src != Src::Local);
                drag_.items.clear();
                return;
            }
            if (!(dst == srcLoc)) {
                enqueueTransfer(srcLoc, dst, items, true);
                if (srcPane >= 0) refreshPane(srcPane);
            }
            cancelDrag();
            return;
        }
        cancelDrag();
        return;
    }

    // pane targets
    if (drag_.hoverPane >= 0) {
        int hp = drag_.hoverPane;
        Loc dstLoc = panes_[hp].loc;
        if (drag_.hoverViewIdx >= 0) {
            const Entry* target = entryAt(hp, drag_.hoverViewIdx);
            if (target && target->dir) {
                dstLoc = childLoc(panes_[hp].loc, *target);
            }
        }
        if (dstLoc == srcLoc) { cancelDrag(); return; }
        if (dstLoc.src == Src::Trash) {
            drag_.active = false;
            requestDelete(srcLoc, items, srcLoc.src != Src::Local);
            drag_.items.clear();
            return;
        }
        enqueueTransfer(srcLoc, dstLoc, items, true);
        if (srcPane >= 0 && srcPane != hp) refreshPane(srcPane);
        refreshPane(hp);
        cancelDrag();
        return;
    }

    cancelDrag();
}

// ---------------- HID mouse (S2 controller mouse, USB/BT mice) ----------------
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

    // A-hold tracking for controller grab
    if (held & HidNpadButton_A) {
        if (aHeldSince_ < 0) aHeldSince_ = timeSec_;
        double heldFor = timeSec_ - aHeldSince_;
        if (zone_ == Zone::Pane && !drag_.active && heldFor >= 0.30) {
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
