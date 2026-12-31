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
        // Async like FTP listings: with a lot of trashed items the scan
        // (sidecar reads + stats) would otherwise freeze the UI thread.
        startTrashList(paneIdx, p.loc, store_.trashDir());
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

void App::startTrashList(int paneIdx, const Loc& loc, const std::string& trashDir) {
    auto pend = std::make_shared<PendingList>();
    pend->pane = paneIdx;
    pend->gen = panes_[paneIdx].listGen;
    pend->loc = loc;
    pendings_.push_back(pend);
    struct TrashListJob { std::shared_ptr<PendingList> pend; std::string trashDir; };
    auto* job = new TrashListJob{pend, trashDir};
    auto trampoline = +[](void* arg) -> void* {
        auto* j = (TrashListJob*)arg;
        vector<Entry> entries; string err;
        bool ok = trashList(j->trashDir, entries, err);
        {
            std::lock_guard<std::mutex> lk(j->pend->m);
            j->pend->ok = ok;
            j->pend->entries = entries;
            j->pend->err = err;
            j->pend->done = true;
        }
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
        delete job;
        std::lock_guard<std::mutex> lk(pend->m);
        pend->ok = false;
        pend->err = "Could not start trash worker.";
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

} // namespace fx
