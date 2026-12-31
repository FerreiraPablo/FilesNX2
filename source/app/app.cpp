#include "app.h"
#include "connection.h"
#include "audio.h"
#include "formats.h"
#include "i18n.h"
#include <SDL_image.h>
#include "stb_image.h" // declarations only (implementation lives in viewer.cpp)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <sys/stat.h>

namespace fx {

static Store* g_store = nullptr;
void jobRegisterStore(Store* s) { g_store = s; }
const FtpConn* jobResolveConn(int id) {
    return g_store ? g_store->findConn(id) : nullptr;
}

static std::string locJoin(const Loc& base, const string& name) {
    return joinPath(base.path, name);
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
    cleanupOrphanFiles(store_.trashDir(), store_.cacheDir()); // upgrade sweep (see fs.cpp)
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
    thumbStop_ = true;
    if (thumbThread_.joinable()) thumbThread_.join();
    ensureNetworkExit();
    audioShutdown();
    jobs_.shutdown();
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

    // long-press detection for touch pointers
    if (ptr_.down && !ptr_.longPressed && !drag_.active && ptr_.downPane >= 0) {
        double held = timeSec_ - ptr_.t0;
        float movedSq = (ptr_.x - ptr_.sx) * (ptr_.x - ptr_.sx) + (ptr_.y - ptr_.sy) * (ptr_.y - ptr_.sy);
        if (ptr_.touch && held >= 0.45 && movedSq < 18 * 18) {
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

// ---------------- navigation / listing ----------------
void App::addRecentFor(const Loc& loc) {
    if (loc.src == Src::Trash) return;
    // only real folders
    store_.addRecent(loc);
    // persist soon (cheap enough on navigate)
    const_cast<Store&>(store_).save();
}

void App::navigate(int paneIdx, const Loc& loc, bool pushHist, bool forwardDir) {
    Pane& p = panes_[paneIdx];
    if (pushHist && p.loc == loc) { refreshPane(paneIdx); return; }
    if (pushHist) {
        p.histBack.push_back(p.loc);
        p.histFwd.clear();
    }
    p.loc = loc;
    p.selected.clear();
    p.selecting = false;
    p.focusIdx = 0;
    p.scrollTarget = p.scroll = 0;
    p.search.clear();
    p.navShift = g_reduceMotion ? 0.0f : (forwardDir ? 36.0f : -36.0f);
    p.navForward = forwardDir;
    addRecentFor(loc);
    persistPanes();
    refreshPane(paneIdx);
}

void App::goBack(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.histBack.empty()) return;
    Loc prev = p.histBack.back(); p.histBack.pop_back();
    p.histFwd.push_back(p.loc);
    navigate(paneIdx, prev, false, false);
}
void App::goForward(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.histFwd.empty()) return;
    Loc nx = p.histFwd.back(); p.histFwd.pop_back();
    p.histBack.push_back(p.loc);
    navigate(paneIdx, nx, false, true);
}

void App::refreshPane(int paneIdx) {
    Pane& p = panes_[paneIdx];
    p.loading = true;
    p.loadErr.clear();
    int gen = ++p.listGen;

    if (p.loc.src == Src::Local) {
        vector<Entry> entries; string err;
        bool ok = localList(p.loc.path, entries, err);
        p.loading = false;
        if (ok) { p.entries = entries; rebuildView(p); }
        else { p.loadErr = err; p.entries.clear(); rebuildView(p); }
        return;
    }
    if (p.loc.src == Src::Trash) {
        vector<Entry> entries; string err;
        bool ok = trashList(store_.trashDir(), entries, err);
        p.loading = false;
        if (ok) { p.entries = entries; rebuildView(p); }
        else { p.loadErr = err; p.entries.clear(); rebuildView(p); }
        return;
    }
    // FTP — async
    const FtpConn* conn = store_.findConn(p.loc.conn);
    if (!conn) {
        p.loading = false;
        p.loadErr = "Connection not found.";
        return;
    }
    if (store_.hasPin() && !store_.unlocked) {
        p.loading = false;
        p.loadErr = "Unlock the app PIN to connect.";
        return;
    }
    startFtpList(paneIdx, p.loc, *conn, store_.decryptPass(*conn));
}

void App::startFtpList(int paneIdx, const Loc& loc, const FtpConn& conn, const std::string& pass) {
    auto pend = std::make_shared<PendingList>();
    pend->pane = paneIdx;
    pend->gen = panes_[paneIdx].listGen;
    pend->loc = loc;
    pendings_.push_back(pend);
    connBusyIds_[conn.id] = true;
    Loc l = loc; FtpConn c = conn; std::string pw = pass;
    if (c.resolvedIp.empty()) c.resolvedIp = providerForConn(c)->resolveAddress(c); // main thread: libnx DNS crashes off-thread
    struct FtpListJob { std::shared_ptr<PendingList> pend; Loc l; FtpConn c; std::string pw; };
    auto* job = new FtpListJob{pend, l, c, pw};
    auto trampoline = +[](void* arg) -> void* {
        auto* j = (FtpListJob*)arg;
        bootLog("ftpList thread: begin");
        vector<Entry> entries; string err;
        bool ok = providerForConn(j->c)->list(j->c, j->pw, j->l.path, entries, err);
        {
            char buf[96];
            snprintf(buf, sizeof(buf), "ftpList thread: done ok=%d n=%zu err=%.40s", ok ? 1 : 0, entries.size(), err.c_str());
            bootLog(buf);
        }
        std::lock_guard<std::mutex> lk(j->pend->m);
        j->pend->ok = ok;
        j->pend->entries = entries;
        j->pend->err = err;
        j->pend->done = true;
        delete j;
        return nullptr;
    };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024 * 1024);
    pthread_t th{};
    if (pthread_create(&th, &attr, trampoline, job) == 0) {
        pthread_detach(th);
    } else {
        bootLog("ftpList thread: pthread_create FAILED");
        delete job;
        std::lock_guard<std::mutex> lk(pend->m);
        pend->ok = false;
        pend->err = "Could not start FTP worker.";
        pend->done = true;
    }
    pthread_attr_destroy(&attr);
}

void App::finishPendingLists() {
    for (size_t i = 0; i < pendings_.size();) {
        auto pend = pendings_[i];
        bool done = false;
        {
            std::lock_guard<std::mutex> lk(pend->m);
            done = pend->done;
        }
        if (done) {
            bootLog("finishPendingLists: applying result");
            Pane& p = panes_[pend->pane];
            if (pend->gen == p.listGen && pend->loc == p.loc) {
                p.loading = false;
                if (pend->ok) {
                    p.entries = pend->entries;
                    p.loadErr.clear();
                } else {
                    p.loadErr = pend->err.empty() ? string("Could not list folder.") : pend->err;
                    p.entries.clear();
                }
                rebuildView(p);
            }
            if (pend->loc.src == Src::Remote) connBusyIds_.erase(pend->loc.conn);
            pendings_.erase(pendings_.begin() + i);
            continue;
        }
        i++;
    }
}

void App::rebuildView(Pane& p) {
    p.view.clear();
    for (int i = 0; i < (int)p.entries.size(); i++) {
        const Entry& e = p.entries[i];
        if (!store_.settings.showHidden && !e.name.empty() && e.name[0] == '.') continue;
        if (!p.search.empty()) {
            if (toLower(e.name).find(toLower(p.search)) == string::npos) continue;
        }
        p.view.push_back(i);
    }
    sortEntries(p);
    if (p.focusIdx >= (int)p.view.size()) p.focusIdx = std::max(0, (int)p.view.size() - 1);
    // prune selection to surviving entries
    std::set<std::string> keep;
    for (int vi : p.view) keep.insert(p.entries[vi].path);
    std::set<std::string> ns;
    for (auto& s : p.selected) if (keep.count(s)) ns.insert(s);
    p.selected = ns;
    computePaneItems(p, paneContentW((int)(&p - &panes_[0])));
}

void App::sortEntries(Pane& p) {
    auto& v = p.view;
    std::sort(v.begin(), v.end(), [&](int a, int b) {
        const Entry& A = p.entries[a];
        const Entry& B = p.entries[b];
        if (A.dir != B.dir) return A.dir; // folders first
        switch (p.sortMode) {
            case 1: return p.sortAsc ? A.mtime < B.mtime : A.mtime > B.mtime;
            case 2: return p.sortAsc ? A.size < B.size : A.size > B.size;
            case 3: {
                int ka = (int)A.kind, kb = (int)B.kind;
                if (ka != kb) return p.sortAsc ? ka < kb : ka > kb;
                return toLower(A.name) < toLower(B.name);
            }
            default: {
                string la = toLower(A.name), lb = toLower(B.name);
                return p.sortAsc ? la < lb : la > lb;
            }
        }
    });
}

const Entry* App::entryAt(int pane, int viewIdx) const {
    const Pane& p = panes_[pane];
    if (viewIdx < 0 || viewIdx >= (int)p.view.size()) return nullptr;
    return &p.entries[p.view[viewIdx]];
}
Entry* App::entryAt(int pane, int viewIdx) {
    Pane& p = panes_[pane];
    if (viewIdx < 0 || viewIdx >= (int)p.view.size()) return nullptr;
    return &p.entries[p.view[viewIdx]];
}

std::vector<Entry> App::selectedEntries(int paneIdx) const {
    std::vector<Entry> out;
    const Pane& p = panes_[paneIdx];
    for (auto& e : p.entries) if (p.selected.count(e.path)) out.push_back(e);
    return out;
}

void App::enterSelecting(int paneIdx, bool on) {
    panes_[paneIdx].selecting = on;
    if (!on) panes_[paneIdx].selected.clear();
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

// ---------------- file operations ----------------
void App::enqueueTransfer(const Loc& src, const Loc& dst, const std::vector<Entry>& items, bool moveMode) {
    if (items.empty()) return;
    if (src.src == Src::Trash) { toast(tr("Trash items can't be moved — restore first")); return; }
    // Invalid transfers never become jobs. Moving an item onto itself (same
    // folder), into itself, or into its own subtree is a no-op the user can
    // land on by regretting a drag halfway — filter those items out; if
    // nothing valid remains, return silently (no job, toast, or save).
    // Copy/duplicate into the same folder (moveMode=false) stays valid.
    if (moveMode && dst == src) return;
    vector<Entry> valid;
    bool sameDomain = src.src == dst.src && (src.src != Src::Remote || src.conn == dst.conn);
    for (auto& it : items) {
        bool bad = false;
        if (sameDomain) {
            if (moveMode && joinPath(dst.path, it.name) == it.path) bad = true;
            if (it.dir && (dst.path == it.path || startsWith(dst.path, it.path + "/"))) bad = true;
        }
        if (!bad) valid.push_back(it);
    }
    if (valid.empty()) return;
    auto job = std::make_shared<Job>();
    job->kind = Job::Transfer;
    job->srcLoc = src;
    job->dstLoc = dst;
    // Transfers out of an FTP server always copy — never delete the remote
    // source. (Same-server FTP->FTP stays a rename in JobRunner, unchanged.)
    if (src.src == Src::Remote && !(dst.src == Src::Remote && src.conn == dst.conn)) moveMode = false;
    job->moveMode = moveMode;
    job->items = valid;
    job->cacheDir = store_.cacheDir();
    job->trashDir = store_.trashDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
    }
    if (dst.src == Src::Remote) {
        const FtpConn* c = store_.findConn(dst.conn);
        job->passDst = c ? store_.decryptPass(*c) : "";
    }
    job->title = (moveMode ? tr("Moving ") : tr("Copying ")) +
        (valid.size() == 1 ? valid[0].name : std::to_string(valid.size()) + " items");
    jobs_.enqueue(job);
    toast(job->title + "…");
    persistPanes();
}

void App::enqueueDelete(const Loc& src, const std::vector<Entry>& items, bool toTrash) {
    auto job = std::make_shared<Job>();
    job->kind = Job::DeleteItems;
    job->srcLoc = src;
    job->items = items;
    job->toTrash = toTrash;
    job->trashDir = store_.trashDir();
    job->cacheDir = store_.cacheDir();
    if (src.src == Src::Remote) {
        const FtpConn* c = store_.findConn(src.conn);
        job->passSrc = c ? store_.decryptPass(*c) : "";
    }
    job->title = std::string(tr("Deleting ")) +
        (items.size() == 1 ? items[0].name : std::to_string(items.size()) + " items");
    jobs_.enqueue(job);
}

void App::requestDelete(const Loc& src, const std::vector<Entry>& items, bool permanent) {
    if (items.empty()) return;
    std::string name = items.size() == 1 ? items[0].name : std::to_string(items.size()) + " items";
    std::string msg;
    if (permanent) msg = trf("Delete %s permanently? This cannot be undone.", name.c_str());
    else if (src.src == Src::Remote) msg = trf("Delete %s from the server? Remote deletes cannot be undone.", name.c_str());
    else msg = trf("Move %s to Trash? You can restore it later.", name.c_str());
    openConfirm(permanent ? tr("Delete Permanently") : tr("Move to Trash"), msg,
                permanent ? "Delete" : tr("Move to Trash"),
                true, 9001, src, items, activePane_);
}

void App::confirmedDelete() {
    Loc src = sheet_.payloadLoc;
    auto items = sheet_.payloadItems;
    bool permanent = sheet_.title == tr("Delete Permanently");
    lastDeletedLoc_ = src;
    lastDeletedItems_ = items;
    if (src.src == Src::Trash) {
        enqueueDelete(src, items, false);
    } else if (permanent) {
        enqueueDelete(src, items, false);
    } else {
        enqueueDelete(src, items, true);
    }
    // optimistic: clear selection + refresh after job completes via toast poll in drawJobsBadge check
    for (auto& p : panes_) p.selected.clear();
    int ap = sheet_.payloadPane >= 0 ? sheet_.payloadPane : activePane_;
    // schedule refreshes repeatedly for a bit via toast action none; immediate refresh may race job.
    // Poll: refresh source pane after short delay handled by pendingJobRefresh list in drawJobsBadge.
    (void)ap;
    toast(src.src == Src::Local && !permanent ? tr("Moved to Trash") : tr("Deleted"),
          src.src == Src::Local && !permanent ? tr("Undo") : "", 9201);
    // refresh now + again soon
    refreshPane(activePane_);
}

void App::requestEmptyTrash() {
    vector<Entry> items;
    string err;
    if (!trashList(store_.trashDir(), items, err) || items.empty()) {
        toast(tr("Trash is already empty"));
        return;
    }
    string msg = items.size() == 1 ? string(tr("Delete 1 item permanently? This cannot be undone."))
                                   : trf("Delete %d items permanently? This cannot be undone.", (int)items.size());
    openConfirm(tr("Empty Trash"), msg, tr("Empty Trash"), true, 9002, Loc{}, {}, activePane_);
}

void App::confirmedEmptyTrash() {
    auto job = std::make_shared<Job>();
    job->kind = Job::EmptyTrash;
    job->trashDir = store_.trashDir();
    job->title = tr("Emptying Trash");
    jobs_.enqueue(job);
    toast(tr("Emptying Trash…"));
    for (int i = 0; i < (int)panes_.size(); i++)
        if (panes_[i].loc.src == Src::Trash) refreshPane(i);
}

void App::pasteClipboard(int dstPaneIdx) {
    if (!clip_.valid || clip_.items.empty()) { toast(tr("Nothing to copy")); return; }
    Loc dst = panes_[dstPaneIdx].loc;
    if (dst.src == Src::Trash) { toast(tr("Can't paste into Trash")); return; }
    enqueueTransfer(clip_.src, dst, clip_.items, clip_.cut);
    if (clip_.cut) { clip_.valid = false; clip_.items.clear(); clip_.cut = false; }
    refreshPane(dstPaneIdx);
}

void App::duplicateSelected(int paneIdx) {
    auto sel = selectedEntries(paneIdx);
    if (sel.empty()) return;
    Loc src = panes_[paneIdx].loc;
    enqueueTransfer(src, src, sel, false);
}

void App::newFolderIn(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.loc.src == Src::Trash) { toast(tr("Can't create folders in Trash")); return; }
    std::string name;
    bool ok = showSwkbd(tr("New Folder"), name, tr("New Folder Name"), false, false, 128, 1);
    if (!ok || name.empty()) return;
    string err;
    bool good = false;
    if (p.loc.src == Src::Local) {
        good = localMkdir(joinPath(p.loc.path, name), err);
    } else if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) good = providerForConn(*c)->mkdir(*c, store_.decryptPass(*c), joinPath(p.loc.path, name), err);
        else err = "Connection not found.";
    }
    if (good) { refreshPane(paneIdx); toast(tr("Folder created")); }
    else toast(err.empty() ? tr("Could not create folder") : err);
}

void App::newTextIn(int paneIdx) {
    Pane& p = panes_[paneIdx];
    if (p.loc.src != Src::Local) { toast(tr("New text files are local only")); return; }
    std::string name;
    bool ok = showSwkbd("Untitled.txt", name, tr("New Text File"), false, false, 128, 1);
    if (!ok || name.empty()) return;
    string path = uniquePath(joinPath(p.loc.path, name));
    if (writeTextFile(path, "")) { refreshPane(paneIdx); toast(tr("File created")); }
    else toast(tr("Could not create file"));
}

void App::renameEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    std::string name;
    bool ok = showSwkbd(cur.name, name, tr("Rename"), false, false, 255, 1);
    if (!ok || name.empty() || name == cur.name) return;
    string err; bool good = false;
    if (p.loc.src == Src::Local) {
        good = localRename(cur.path, joinPath(dirNameOf(cur.path), name), err);
    } else if (p.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(p.loc.conn);
        if (c) good = providerForConn(*c)->rename(*c, store_.decryptPass(*c), cur.path, joinPath(dirNameOf(cur.path), name), err);
        else err = "Connection not found.";
    } else if (p.loc.src == Src::Trash) {
        // rename restored name is meaningless in trash; rename the trash item + sidecar name
        good = false; err = "Restore the item first, then rename it.";
    }
    if (good) { refreshPane(paneIdx); toast(tr("Renamed")); }
    else toast(err.empty() ? tr("Could not rename") : err);
}

void App::toggleFavoriteFor(int paneIdx, int viewIdx) {
    Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Loc l = childLoc(panes_[paneIdx].loc, *e);
    if (isFavorite(l)) { store_.removeFavorite(l); toast(tr("Removed from Favorites")); }
    else { store_.addFavorite(l); toast(tr("Added to Favorites")); }
    store_.save();
}
void App::toggleFavoriteHere(int paneIdx) {
    const Loc& l = panes_[paneIdx].loc;
    if (l.src == Src::Trash) { toast(tr("Trash can't be favorited")); return; }
    if (isFavorite(l)) { store_.removeFavorite(l); toast(tr("Removed from Favorites")); }
    else { store_.addFavorite(l); toast(tr("Added to Favorites")); }
    store_.save();
    rebuildSideRows();
}
bool App::isFavorite(const Loc& l) const {
    std::string enc = locEncode(l);
    return std::find(store_.settings.favorites.begin(), store_.settings.favorites.end(), enc) != store_.settings.favorites.end();
}

void App::persistPanes() {
    auto& sp = store_.settings.panes;
    sp.clear();
    for (int i = 0; i < splitCount_ && i < (int)panes_.size(); i++) {
        Settings::PaneState ps;
        // FTP locations are never persisted: restoring one would auto-connect
        // on launch (and, while the connect path is fragile, crash on startup
        // in a self-perpetuating loop). FTP panes restart at local home;
        // connections themselves live in settings.conns for manual opening.
        ps.loc = panes_[i].loc.src == Src::Remote ? locEncode(effectiveHome())
                                                : locEncode(panes_[i].loc);
        ps.view = panes_[i].viewMode;
        ps.sort = panes_[i].sortMode;
        sp.push_back(ps);
    }
    store_.settings.splitCount = splitCount_;
    store_.settings.divider1 = divider1_;
    store_.settings.divider2 = divider2_;
    store_.save();
}

void App::restorePanes() {
    auto& sp = store_.settings.panes;
    for (int i = 0; i < splitCount_ && i < (int)sp.size() && i < (int)panes_.size(); i++) {
        Loc l;
        // Ignore saved FTP locations (see persistPanes): never auto-connect
        // on launch. The pane keeps its local-home default from init.
        if (locDecode(sp[i].loc, l) && l.src != Src::Remote) panes_[i].loc = l;
        panes_[i].viewMode = sp[i].view == 1 ? 1 : 0;
        panes_[i].sortMode = std::max(0, std::min(3, sp[i].sort));
    }
}

// ---------------- thumbnails ----------------
TexPtr App::thumbFor(const Entry& e, const Loc& loc) {
    (void)loc;
    bool wantImg = e.kind == EntryKind::Image;
    bool wantNro = e.kind == EntryKind::App && extOf(e.name) == "nro";
    if (e.dir || !(wantImg || wantNro)) return nullptr;
    std::string key = e.path + "@" + std::to_string(e.size) + "@" + std::to_string(e.mtime);
    auto it = thumbCache_.find(key);
    if (it != thumbCache_.end()) return it->second;
    if (thumbBad_.count(key) || thumbQueued_.count(key)) return nullptr;
    {
        std::lock_guard<std::mutex> lk(thumbMutex_);
        if (thumbWorkQ_.size() < 220) {
            thumbQueued_.insert(key);
            thumbWorkQ_.push_back(e);
            thumbQueue_ = thumbWorkQ_; // keep size reflection for perf log (approx)
        }
    }
    return nullptr;
}

void App::thumbWorkerLoop() {
    while (!thumbStop_) {
        Entry e;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(thumbMutex_);
            if (!thumbWorkQ_.empty()) {
                e = thumbWorkQ_.front();
                thumbWorkQ_.erase(thumbWorkQ_.begin());
                have = true;
            }
        }
        if (!have) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }
        std::string key = e.path + "@" + std::to_string(e.size) + "@" + std::to_string(e.mtime);
        TexPtr tex;
        try {
            int tw = 0, th = 0, tc = 0;
            if (e.kind == EntryKind::App && extOf(e.name) == "nro") {
                // Embedded .nro icon (raw JPEG/PNG in the asset section).
                NroMeta meta;
                vector<unsigned char> icon;
                if (nroParseMeta(e.path, meta) && nroReadIcon(e.path, meta, icon) &&
                    stbi_info_from_memory(icon.data(), (int)icon.size(), &tw, &th, &tc) && (long long)tw * th <= 16000000LL) {
                    unsigned char* data = stbi_load_from_memory(icon.data(), (int)icon.size(), &tw, &th, &tc, 4);
                    if (data) {
                        tex = rend_.scaleToFit(rend_.makeTexture(tw, th, data), 320);
                        free(data);
                    }
                }
            } else if (stbi_info(e.path.c_str(), &tw, &th, &tc) && (long long)tw * th <= 16000000LL) {
                unsigned char* data = stbi_load(e.path.c_str(), &tw, &th, &tc, 4);
                if (data) {
                    tex = rend_.scaleToFit(rend_.makeTexture(tw, th, data), 320);
                    free(data);
                }
            }
        } catch (...) {
            tex.reset();
        }
        {
            std::lock_guard<std::mutex> lk(thumbMutex_);
            thumbResults_.push_back({key, tex});
        }
    }
}

void App::processThumbQueue() {
    // Harvest results from the single thumbnail worker thread.
    std::vector<ThumbResult> results;
    {
        std::lock_guard<std::mutex> lk(thumbMutex_);
        results.swap(thumbResults_);
        thumbQueue_ = thumbWorkQ_;
    }
    for (auto& res : results) {
        thumbQueued_.erase(res.key);
        if (res.tex) {
            thumbCache_[res.key] = res.tex;
            thumbOrder_.push_back(res.key);
            if (thumbCache_.size() > 160 && !thumbOrder_.empty()) {
                std::string victim = thumbOrder_.front();
                thumbOrder_.erase(thumbOrder_.begin());
                thumbCache_.erase(victim);
            }
        } else {
            thumbBad_.insert(res.key);
        }
    }
}

void App::launchNroEntry(const string& path) {
    NroMeta meta;
    if (!nroParseMeta(path, meta)) { toast(tr("Not a valid .nro file")); return; }
    if (meta.is32bit) { toast(tr("32-bit apps are not supported on S2")); return; }
    persistPanes();
    store_.save();
    string err;
    if (!nroLaunch(path, err)) { toast(err.empty() ? string(tr("Could not launch app")) : err); return; }
    // Exit cleanly: the resident hbloader loads the target app in our
    // place, and reloads Files (the default load) when it exits.
    quit_ = true;
}

// ---------------- open / menus ----------------
// Format openers registered in formats.cpp (priority order there). These
// wrappers hold the per-format preconditions/toasts for registry entries.
void App::openAppEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (extOf(cur.name) != "nro") { toast(tr("Only .nro apps can be launched")); return; }
    if (p.loc.src != Src::Local) { toast(tr("Only local apps can be launched")); return; }
    launchNroEntry(cur.path);
}

void App::openArchiveEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (extOf(cur.name) == "zip") enqueueExtract(p.loc, cur);
    else toast(tr("Only ZIP archives can be extracted here"));
}

void App::openTextEntry(int paneIdx, int viewIdx) {
    openTextViewer(paneIdx, viewIdx);
}

void App::openEntry(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    Entry cur = *e;
    if (cur.dir) {
        if (p.loc.src == Src::Trash) { toast(tr("Restore this item to open it")); return; }
        Loc target = childLoc(p.loc, cur);
        activePane_ = paneIdx;
        navigate(paneIdx, target);
        return;
    }
    if (tryOpenWithFormats(paneIdx, viewIdx, cur)) return;
    // generic fallback: properties
    openProperties(paneIdx, viewIdx);
}

void App::openContextMenu(int paneIdx, int viewIdx, float x, float y) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    activePane_ = paneIdx;
    std::vector<MenuItem> items;
    if (e) {
        p.selected.insert(e->path);
        p.focusIdx = viewIdx;
        Loc el = childLoc(p.loc, *e);
        items.push_back({e->dir ? tr("Open") : tr("Open"), e->dir ? Icon::Folder : Icon::Eye, ActOpen, false, false});
        items.push_back({isFavorite(el) ? "Remove from Favorites" : "Add to Favorites", Icon::Star, ActAddFavorite, false, false});
        items.push_back({tr("Copy"), Icon::File, ActCopy, false, false});
        items.push_back({tr("Cut"), Icon::File, ActCut, false, false});
        items.push_back({tr("Duplicate"), Icon::File, ActDuplicate, false, p.loc.src == Src::Trash});
        if (p.loc.src != Src::Trash)
            items.push_back({tr("Rename"), Icon::File, ActRename, false, false});
        if (p.loc.src == Src::Trash) {
            items.push_back({tr("Restore"), Icon::Up, ActRestore, false, false});
            items.push_back({tr("Delete Permanently"), Icon::Trash, ActDeleteForever, true, false});
        } else {
            items.push_back({tr("Move to Trash"), Icon::Trash, ActTrash, true, false});
        }
        if (e->kind == EntryKind::Archive) {
            bool isZip = extOf(e->name) == "zip";
            items.push_back({isZip ? tr("Extract") : tr("Extract (ZIP only)"), Icon::Archive, ActExtract, false, !isZip});
        }
        items.push_back({tr("Get Info"), Icon::Info, ActProperties, false, false});
    } else {
        items.push_back({tr("New Folder"), Icon::FolderPlus, ActNewFolder, false, p.loc.src == Src::Trash});
        items.push_back({tr("New Text File"), Icon::File, ActNewText, false, p.loc.src != Src::Local});
        items.push_back({tr("Paste"), Icon::File, ActPaste, false, !clip_.valid});
        items.push_back({tr("Select All"), Icon::Check, ActSelectAll, false, false});
        if (p.loc.src == Src::Trash)
            items.push_back({tr("Empty Trash"), Icon::Trash, ActEmptyTrash, true, p.entries.empty()});
    }
    openMenu(x, y, items);
    // remember context target in payload (pane + view index encoded into payloadPane/view via title? use fields)
    sheet_.payloadPane = paneIdx;
    sheet_.confirmAction = viewIdx; // reuse: menu target view idx
}

void App::doMenuAction(int action, int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    switch (action) {
        case ActOpen: openEntry(paneIdx, viewIdx); break;
        case ActAddFavorite: toggleFavoriteFor(paneIdx, viewIdx); break;
        case ActCopy: {
            clip_.src = p.loc; clip_.items = selectedEntries(paneIdx); clip_.cut = false; clip_.valid = !clip_.items.empty();
            if (clip_.valid) toast(clip_.items.size() == 1 ? string(tr("Copied")) : trf("%d items copied", (int)clip_.items.size()));
            break;
        }
        case ActCut: {
            clip_.src = p.loc; clip_.items = selectedEntries(paneIdx); clip_.cut = true; clip_.valid = !clip_.items.empty();
            if (clip_.valid) toast(clip_.items.size() == 1 ? string(tr("Cut")) : trf("%d items cut", (int)clip_.items.size()));
            break;
        }
        case ActPaste: pasteClipboard(paneIdx); break;
        case ActDuplicate: duplicateSelected(paneIdx); break;
        case ActRename: renameEntry(paneIdx, viewIdx); break;
        case ActTrash: requestDelete(p.loc, selectedEntries(paneIdx), false); break;
        case ActDeleteForever: requestDelete(p.loc, selectedEntries(paneIdx), true); break;
        case ActRestore: {
            auto sel = selectedEntries(paneIdx);
            int okN = 0;
            string firstErr;
            for (auto& it : sel) {
                string err;
                if (trashRestore(store_.trashDir(), it.path, err)) okN++;
                else if (firstErr.empty()) firstErr = err;
            }
            refreshPane(paneIdx);
            toast(okN == (int)sel.size() ? tr("Restored") : (firstErr.empty() ? string(tr("Restore failed")) : firstErr));
            break;
        }
        case ActProperties: openProperties(paneIdx, viewIdx); break;
        case ActExtract: {
            const Entry* en = entryAt(paneIdx, viewIdx);
            if (en) enqueueExtract(p.loc, *en);
            break;
        }
        case ActNewFolder: newFolderIn(paneIdx); break;
        case ActNewText: newTextIn(paneIdx); break;
        case ActSelectAll: {
            for (int vi = 0; vi < (int)p.view.size(); vi++) {
                const Entry* e = entryAt(paneIdx, vi); if (e) p.selected.insert(e->path);
            }
            enterSelecting(paneIdx, true);
            break;
        }
        case ActEmptyTrash: requestEmptyTrash(); break;
        case ActEditConnection: openFtpForm(sheet_.payloadLoc.conn); break;
        case ActDeleteConnection: {
            int id = sheet_.payloadLoc.conn;
            auto& v = store_.settings.conns;
            v.erase(std::remove_if(v.begin(), v.end(), [&](const FtpConn& c) { return c.id == id; }), v.end());
            store_.save(); rebuildSideRows(); toast(tr("Connection deleted"));
            break;
        }
        default: break;
    }
}

} // namespace fx
