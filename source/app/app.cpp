#include "app.h"
#include "connection.h"
#include "ftp_client.h"
#include "audio.h"
#include "formats.h"
#include "i18n.h"
#include <SDL_image.h>
#include "stb_image.h" // declarations only (implementation lives in ui/viewers/viewer_image.cpp)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <sys/stat.h>

namespace fx {

using namespace platform;
using namespace platform::connections;

std::string g_nroPath; // set from argv[0] in main()

static Store* g_store = nullptr;
void jobRegisterStore(Store* s) { g_store = s; }
const FtpConn* jobResolveConn(int id) {
    return g_store ? g_store->findConn(id) : nullptr;
}

bool App::init(SDL_Window* win, SDL_Renderer* r) {
#ifdef __SWITCH__
    padInitializeDefault(&pad_);
    padUpdate(&pad_);
#if defined(FEP_S2)
    padInitializeAny(&pointerPad_);
    bootLog("before padPointerInitialize");
    {
        Result rc = padPointerInitialize(&pointer_, 1920, 1080);
        pointerOpen_ = R_SUCCEEDED(rc);
        char buf[64];
        snprintf(buf, sizeof(buf), "padPointerInitialize result=0x%X", (unsigned)rc);
        bootLog(buf);
    }
#endif
#endif
    win_ = win;
    if (!rend_.init(r)) return false;
    store_.init("sdmc:/switch/FileExplorerPremium/");
    jobRegisterStore(&store_);
    store_.load();
    setLanguage(store_.settings.language);
    ensureNetworkInit(); // init already ran in userAppInit; this traces the results
    cleanupOrphanFiles(store_.trashDir(), store_.cacheDir()); // upgrade sweep (see platform/fs_local.cpp)
    jobs_.init();
    thumbStop_ = false;
    try {
        thumbThread_ = std::thread([this]() { thumbWorkerLoop(); });
    } catch (...) {
        bootLog("thumb worker thread spawn FAILED");
    }

    splitCount_ = std::max(1, std::min(3, store_.settings.splitCount));
    divider1_ = store_.settings.divider1;
    divider2_ = store_.settings.divider2;
    if (divider1_ <= 0.05f || divider1_ >= 0.95f) divider1_ = 0.5f;
    if (divider2_ <= 0.05f || divider2_ >= 0.95f) divider2_ = 0.5f;

    sidebarXS_ = springSmooth(store_.settings.splitCount > 1 ? 0 : lay::sidebarW);
    paneSpringsX_.assign(3, springSmooth(0));
    paneSpringsW_.assign(3, springSmooth(0));

    // panes
    panes_.assign(3, Pane());
    for (int i = 0; i < 3; i++) {
        panes_[i].loc = effectiveHome();
        panes_[i].viewMode = 0;
    }
    restorePanes();
    applyTheme();

    locked_ = store_.hasPin() && !store_.unlocked;
    if (!store_.hasPin()) store_.tryUnlock("");
    zone_ = Zone::Pane;
    activePane_ = 0;

    // initial listings (deferred to first frame's refresh)
    for (int i = 0; i < splitCount_; i++) refreshPane(i);
    store_.save(); // ensure settings.json exists for external tooling
    return true;
}

void App::shutdown() {
#if defined(FEP_S2)
    if (pointerOpen_) { padPointerExit(&pointer_); pointerOpen_ = false; }
#endif
    // Stop all network workers BEFORE socket teardown: quitting mid-check or
    // mid-download with detached/concurrent IO raced socketExit and crashed.
    if (updateJobId_ >= 0)
        for (auto& j : jobs_.snapshot())
            if (j->id == updateJobId_) j->cancel = true;
    updaterShutdown();   // cancel + join the check worker
    jobs_.shutdown();    // joins the job worker (download aborts via cancel)
    thumbStop_ = true;
    if (thumbThread_.joinable()) thumbThread_.join();
    ensureNetworkExit();
    audioShutdown();
    viewer_.openAnim.set(0);
    viewer_.tex.reset();
    viewer_.scaledCache.reset();
    thumbCache_.clear();
    rend_.shutdown();
}

bool App::isDarkNow() const {
    int m = store_.settings.themeMode;
    if (m == 1) return false;
    if (m == 2) return true;
    // Auto falls back to light here; libnx does not expose a console-theme
    // getter in this SDK version. Manual Light/Dark works fully.
    return false;
}

void App::applyTheme() {
    darkNow_ = isDarkNow();
    theme_ = makeTheme(darkNow_, store_.settings.accent);
    static const float kTextScale[] = {0.9f, 1.0f, 1.12f, 1.25f};
    int ts = std::max(0, std::min(3, store_.settings.textScale));
    textFactor_ = kTextScale[ts];
}

Loc App::effectiveHome() const {
    Loc l; l.src = Src::Local; l.path = "sdmc:/"; return l;
}

void App::frame(float dt) {
    {
        static double lastSpikeLog = 0;
        double nowS = SDL_GetTicks() / 1000.0;
        if (dt > 0.25f && nowS - lastSpikeLog > 5.0) {
            lastSpikeLog = nowS;
            char buf[128];
            snprintf(buf, sizeof(buf), "frame spike dt=%.3fs split=%d pend=%zu thumbQ=%zu", dt, splitCount_, pendings_.size(), thumbQueue_.size());
            bootLog(buf);
        }
    }
    lastDt_ = dt;
    timeSec_ = SDL_GetTicks() / 1000.0;
    g_reduceMotion = store_.settings.reduceMotion; // gates every Spring in Spring::update
    // theme auto may change with console settings
    // (cheap check each frame is fine)
    bool rd = isDarkNow();
    if (rd != darkNow_ && store_.settings.themeMode == 0) applyTheme();

#ifdef __SWITCH__
    pollMouse();
#if defined(FEP_S2)
    pollPointer();
#endif
#endif
    pollPad(dt);
    finishPendingLists();

    if (text_.open) {
        if (g_reduceMotion) text_.scroll = text_.scrollT;
        else text_.scroll += (text_.scrollT - text_.scroll) * std::min(1.0f, dt * 14.0f);
        text_.anim.update(dt);
        if ((text_.scrollT < 0 || text_.scrollT > textMaxScroll()) && timeSec_ - text_.lastScrollInput > 0.15)
            text_.scrollT = std::max(0.0f, std::min(textMaxScroll(), text_.scrollT));
        if (text_.closing && (text_.anim.x < 0.02f || text_.anim.settled())) finishCloseText();
    }
    if (json_.open) {
        if (g_reduceMotion) json_.scroll = json_.scrollT;
        else json_.scroll += (json_.scrollT - json_.scroll) * std::min(1.0f, dt * 14.0f);
        json_.anim.update(dt);
        if ((json_.scrollT < 0 || json_.scrollT > jsonMaxScroll()) && timeSec_ - json_.lastScrollInput > 0.15)
            json_.scrollT = std::max(0.0f, std::min(jsonMaxScroll(), json_.scrollT));
        if (json_.closing && (json_.anim.x < 0.02f || json_.anim.settled())) finishCloseJson();
    }

    if (player_.open) updateAudioPlayer(dt);

    // viewer springs
    if (viewer_.open) {
        viewer_.openAnim.update(dt);
        if (viewer_.closing && (viewer_.openAnim.x < 0.02f || viewer_.openAnim.settled())) finishCloseViewer();
        // Keep pan targets inside the zoomed image bounds (stick pan is unclamped).
        if (viewer_.iw > 0 && viewer_.ih > 0) {
            float dW = rend_.designW(), dH = rend_.designH();
            float availW = dW - 32, availH = (dH - 44.0f) - 60.0f - 16.0f;
            float base = std::min(availW / (float)viewer_.iw, availH / (float)viewer_.ih);
            float limX = std::max(0.0f, (viewer_.iw * base * viewer_.zoomT - availW) * 0.5f) + 80;
            float limY = std::max(0.0f, (viewer_.ih * base * viewer_.zoomT - availH) * 0.5f) + 80;
            viewer_.panXT = std::max(-limX, std::min(limX, viewer_.panXT));
            viewer_.panYT = std::max(-limY, std::min(limY, viewer_.panYT));
        }
        if (g_reduceMotion) {
            viewer_.zoom = viewer_.zoomT;
            viewer_.panX = viewer_.panXT;
            viewer_.panY = viewer_.panYT;
        } else {
            viewer_.zoom += (viewer_.zoomT - viewer_.zoom) * std::min(1.0f, dt * 14.0f);
            viewer_.panX += (viewer_.panXT - viewer_.panX) * std::min(1.0f, dt * 14.0f);
            viewer_.panY += (viewer_.panYT - viewer_.panY) * std::min(1.0f, dt * 14.0f);
        }
    }

    computeLayout(dt);
    processThumbQueue();
    updateToasts(dt);

    // drag ghost spring follows pointer (or controller focus item centre)
    if (drag_.active) {
        if (!drag_.controllerGrab) {
            drag_.x.target = ptr_.x - drag_.grabDX;
            drag_.y.target = ptr_.y - drag_.grabDY;
        }
        drag_.x.update(dt);
        drag_.y.update(dt);
        updateDragHover();
    }

    // updater: resolve pending hostnames on the main thread (libnx DNS
    // restriction), auto-check once shortly after startup, apply results.
    // Every failure path is silent unless the user asked manually.
    updaterPollMainThread();
    if (!updaterAutoStarted_ && timeSec_ > 3.0) {
        updaterAutoStarted_ = true;
        updateUiState_ = UpdateUiState::Checking;
        updaterStartCheck();
    }
    {
        UpdateInfo ui;
        if (updaterTakeResult(ui)) {
            updaterCheckedOnce_ = true;
            if (ui.available) {
                lastUpdate_ = ui;
                updateUiState_ = UpdateUiState::Available;
                updateUpToDate_ = false;
            } else if (!ui.failed) {
                updateUpToDate_ = true;
                if (updateUiState_ == UpdateUiState::Checking) updateUiState_ = UpdateUiState::Idle;
            } else {
                if (updateUiState_ == UpdateUiState::Checking) {
                    updateUiState_ = UpdateUiState::Failed;
                    updateFailStage_ = UpdateFailStage::Check;
                }
            }
        }
    }
    if (updateJobId_ >= 0) {
        for (auto& j : jobs_.snapshot()) {
            if (j->id != updateJobId_) continue;
            if (!j->done) {
                updatePct_ = (int)(j->pct * 100.0f);
            } else {
                updateJobId_ = -1;
                if (!j->failed) updateUiState_ = UpdateUiState::Downloaded;
                else if (j->cancel) updateUiState_ = UpdateUiState::Available;
                else {
                    updateUiState_ = UpdateUiState::Failed;
                    updateFailStage_ = UpdateFailStage::Download;
                }
            }
            break;
        }
    }

    // long-press detection for touch pointers
    if (ptr_.down && !ptr_.longPressed && !drag_.active && ptr_.downPane >= 0) {
        double held = timeSec_ - ptr_.t0;
        float movedSq = (ptr_.x - ptr_.sx) * (ptr_.x - ptr_.sx) + (ptr_.y - ptr_.sy) * (ptr_.y - ptr_.sy);
        // Almost-stationary for the WHOLE press: if the finger scrolled at
        // any point (maxMove beyond slop), never arm long-press/rubber-band
        // mid-scroll — it stays blocked until the finger lifts.
        if (ptr_.touch && held >= 0.45 && movedSq < 18 * 18 && ptr_.maxMove < 18) {
            Pane& p = panes_[ptr_.downPane];
            int effIdx = ptr_.downViewIdx >= 0 ? ptr_.downViewIdx : ptr_.tapViewIdx;
            // Not a long-press if this press is the second half of a pending
            // double-tap (first tap selected the item; this press opens it
            // on release): promoting it would flip into multi-select instead.
            bool pendingDouble = store_.settings.openDoubleTap && effIdx >= 0 &&
                                 ptr_.lastClickPane == ptr_.downPane && ptr_.lastClickIdx == effIdx &&
                                 timeSec_ - ptr_.lastClickT < 0.5;
            if (pendingDouble) {
                // stay a plain tap: release handling performs the open
            } else {
            ptr_.longPressed = true;
            const Entry* e = effIdx >= 0 ? entryAt(ptr_.downPane, effIdx) : nullptr;
            if (!e) {
                // Long-press on empty area arms rubber-band selection for the
                // ensuing drag (plain drag scrolls instead).
                toast(tr("Drag to select multiple items"));
            }
            if (e) {
                enterSelecting(ptr_.downPane, true);
                p.selected.insert(e->path);
                p.focusIdx = effIdx;
                if (ptr_.downViewIdx < 0) {
                    // Long-press began on the label: promote to an item drag
                    // so the ensuing drag picks up the selection group.
                    ptr_.downViewIdx = effIdx;
                    ptr_.candidateDrag = true;
                    ptr_.rubberCandidate = false;
                    ptr_.rubber = false;
                }
                toast(tr("Multi-select on — tap more items, drag to move"));
#ifdef __SWITCH__
                // subtle haptic tick if available via SDL haptics is skipped; controller grab ticks instead
#endif
            }
            } // else: not a pending double-tap
        }
    }

    // spring-loaded folder during drag: hover 700ms opens it
    if (drag_.active && drag_.hoverPane >= 0 && drag_.hoverViewIdx >= 0) {
        if (timeSec_ - drag_.hoverSince > 0.7) {
            int hp = drag_.hoverPane, hv = drag_.hoverViewIdx;
            const Entry* e = entryAt(hp, hv);
            if (e && e->dir) {
                Loc target = childLoc(panes_[hp].loc, *e);
                // don't spring into the drag source folder itself
                bool isSource = false;
                for (auto& di : drag_.items) if (di.entry.path == e->path && di.src == panes_[hp].loc) isSource = true;
                if (!isSource && panes_[hp].loc.src != Src::Trash) {
                    navigate(hp, target);
                    drag_.hoverSince = timeSec_;
                }
            }
        }
    }

    {
        uint64_t dt0 = SDL_GetPerformanceCounter();
        draw();
        uint64_t dt1 = SDL_GetPerformanceCounter();
        rend_.noteDrawMs((float)(dt1 - dt0) * 1000.0f / (float)SDL_GetPerformanceFrequency());
    }
    rend_.noteFrame(dt);
    rend_.present();
    if (timeSec_ - lastBootLogT_ > 10.0) {
        lastBootLogT_ = timeSec_;
        char buf[256];
        int activeJobs = 0;
        for (auto& j : jobs_.snapshot()) if (!j->done) activeJobs++;
        snprintf(buf, sizeof(buf), "perf fps=%.1f draw=%.2fms present=%.2fms split=%d textCache=%zu pend=%zu thumbQ=%zu thumbs=%zu jobs=%d",
                 (double)rend_.fps(), (double)rend_.drawMs(), (double)rend_.presentMs(), splitCount_, rend_.textCacheSize(),
                 pendings_.size(), thumbQueue_.size(), thumbCache_.size(), activeJobs);
        bootLog(buf);
    }
}

void App::toast(const std::string& msg, const std::string& actionLabel, int action) {
    Toast t;
    t.msg = msg; t.actionLabel = actionLabel; t.action = action;
    t.until = timeSec_ + 4.0;
    t.anim = 0;
    toasts_.push_back(t);
    if (toasts_.size() > 2) toasts_.erase(toasts_.begin());
}
void App::updateToasts(float dt) {
    for (size_t i = 0; i < toasts_.size();) {
        Toast& t = toasts_[i];
        float target = (timeSec_ < t.until) ? 1.0f : 0.0f;
        if (g_reduceMotion) t.anim = target;
        else t.anim += (target - t.anim) * std::min(1.0f, dt * 10.0f);
        if (target == 0 && t.anim < 0.02f) { toasts_.erase(toasts_.begin() + i); continue; }
        i++;
    }
}

// ---------------- swkbd ----------------
bool App::showSwkbd(const std::string& initial, std::string& out, const std::string& header,
                    bool numeric, bool password, int maxLen, int minLen) {
#ifdef __SWITCH__
    SwkbdConfig cfg;
    Result rc = swkbdCreate(&cfg, 0);
    if (R_FAILED(rc)) return false;
    if (password) swkbdConfigMakePresetPassword(&cfg);
    else swkbdConfigMakePresetDefault(&cfg);
    swkbdConfigSetType(&cfg, numeric ? SwkbdType_NumPad : SwkbdType_All);
    swkbdConfigSetInitialText(&cfg, initial.c_str());
    if (!header.empty()) swkbdConfigSetHeaderText(&cfg, header.c_str());
    swkbdConfigSetStringLenMax(&cfg, maxLen);
    swkbdConfigSetStringLenMin(&cfg, minLen);
    swkbdConfigSetBlurBackground(&cfg, 1);
    char buf[1024];
    memset(buf, 0, sizeof(buf));
    rc = swkbdShow(&cfg, buf, sizeof(buf));
    swkbdClose(&cfg);
    {
        static int dbg = 0;
        if (dbg < 6) {
            dbg++;
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "swkbdShow rc=0x%X numeric=%d pass=%d out=%.32s", (unsigned)rc, numeric ? 1 : 0, password ? 1 : 0, buf);
            bootLog(lbuf);
        }
    }
    if (R_SUCCEEDED(rc)) { out = buf; return true; }
    return false;
#else
    (void)initial; (void)out; (void)header; (void)numeric; (void)password; (void)maxLen; (void)minLen;
    return false;
#endif
}

} // namespace fx
